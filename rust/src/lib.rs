//! ReaMesh core: yrs CRDT document + libp2p LAN swarm behind a C ABI.
//!
//! v2 model: **owner-authoritative sessions**. One peer (the Owner) hosts a
//! session for its open project; other peers (Clients) discover it on a
//! LAN-wide lobby topic, join, download the full project directory over a
//! request-response transfer protocol, then collaborate live.
//!
//! Authority: the owner's yrs document is the single source of truth and the
//! sole lock arbiter. The owner is not necessarily the active editor.
//! Owner-local edits apply to the doc directly and are broadcast as
//! authoritative updates (`'A'` + yrs update bytes) on the session topic.
//! Client-local edits are *proposals* (`'P'` + changeset JSON): only the Owner
//! consumes them, applies the admitted fields to the doc and re-broadcasts the
//! result. Admission uses a **soft editing lock** (`LOCK_HOLD`): whoever first
//! edits a field holds it exclusively until `LOCK_HOLD` after their last touch;
//! anyone else's edit to that field, including the owner's, is rejected
//! and snapped back. The owner republishes the live lock table (`'L'`) so peers
//! snap rejected edits back at once and can name the holder. Clients keep their
//! optimistic local value while a proposal is in flight and revert to the
//! authoritative value when the lock table shows someone else holds the field
//! (or, as a fallback, after `PROPOSAL_TIMEOUT`).
//!
//! Threading model (unchanged from v1): the host (the REAPER extension) calls
//! every FFI function from REAPER's main thread; all networking runs on a
//! private Tokio runtime owned by `Reamesh`. The two sides meet only at
//! thread-safe queues/flags and a mutex around the yrs document.
//!
//! Document model: root `Map`s named "tracks" and "items" (the *sections*),
//! keyed by REAPER GUID; each value is a nested `Map` of scalar fields.
//! Deleted entities are tombstoned with `present: false`, never removed.
//! Authority, proposals and reconciliation are per (section, id, field).

mod ctl;
mod limits;
mod links;
mod relay;
mod relay_list;
mod talk;
mod talk_desk;

pub use relay::set_relays;
pub use relay_list::{set_listing as set_relay_listing, watch as relay_watch};

/// The relays' session lists as the `relay` control message carries them.
pub fn relay_lists_json() -> String {
    relay_list::lists_json().to_string()
}

/// The hosting run's relays as `[{peer,label,host,state,reason}]` (`state`:
/// connecting | reserved | retrying | refused), `[]` when not hosting.
pub fn relay_ctl_message() -> String {
    relay::ctl_message().1
}

/// The hosting run's relay status, as JSON.
pub fn relay_status_json() -> String {
    relay::status().to_string()
}

/// Run the Settings relay test for `code` to completion: `(outcome, label)`
/// (see `relay::run_test` for the outcomes). Blocks; for tests.
#[doc(hidden)]
pub fn relay_test_blocking(code: &str) -> (String, String) {
    let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().expect("runtime");
    rt.block_on(async {
        match relay::parse_relay_code(code) {
            None => ("invalid".to_string(), String::new()),
            Some(c) => match tokio::time::timeout(Duration::from_secs(10), relay::test_relay(&c)).await {
                Ok((o, l)) => (o.to_string(), l),
                Err(_) => ("timeout".to_string(), String::new()),
            },
        }
    })
}

use std::collections::{HashMap, HashSet, VecDeque};
use std::ffi::{CStr, CString, c_char};
use std::fs;
use std::io::{Read as _, Seek as _, SeekFrom, Write as _};
use std::net::IpAddr;
use std::path::{Component, Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicUsize, Ordering, AtomicU64};
use std::sync::{Arc, Mutex, mpsc as std_mpsc};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use libp2p::futures::StreamExt;
use libp2p::multiaddr::Protocol;
use libp2p::request_response::{self, ProtocolSupport};
use libp2p::swarm::NetworkBehaviour;
use libp2p::swarm::SwarmEvent;
use libp2p::swarm::behaviour::toggle::Toggle;
use libp2p::swarm::dial_opts::DialOpts;
use libp2p::{Multiaddr, PeerId, StreamProtocol, Swarm, gossipsub, mdns, noise, ping, tcp, yamux};
use serde::{Deserialize, Serialize};
use serde_json::{Map as JsonMap, Value as JsonValue, json};
use yrs::updates::decoder::Decode;
use yrs::{Any, Doc, Map, MapRef, Out, ReadTxn, StateVector, Transact, Update};

const TRACKS_ROOT: &str = "tracks";
const ITEMS_ROOT: &str = "items";
/// Project-wide state that is neither a track nor an item: tempo map and
/// markers/regions, synced as a single entity under a well-known id.
const PROJECT_ROOT: &str = "project";
/// Root maps of the shared doc; every changeset is shaped
/// `{ "<section>": { "<id>": { fields... } } }` with any subset of sections.
const SECTIONS: [&str; 3] = [TRACKS_ROOT, ITEMS_ROOT, PROJECT_ROOT];
const LOBBY_TOPIC: &str = "reamesh/v2/lobby";
/// Compatibility number shared by everything a ReaMesh build talks to: the
/// session wire format (gossip, transfer, changeset JSON) and the control
/// server the ReaMesh app drives. Bump it on *any* change one side could
/// misread. Peers only join sessions announcing the same number, and the app
/// only drives an extension reporting it, so mismatched builds are refused
/// instead of tested. Mirrored in the app (`app/src/lib/version.ts`,
/// `app/src-tauri/src/lib.rs`); app/src/lib/version.test.ts checks the copies
/// agree.
pub const PROTO: u32 = 8;
/// This build's version, the same number across the core, the extension and
/// the ReaMesh app (they release together).
pub const VERSION: &str = env!("CARGO_PKG_VERSION");
const XFER_PROTOCOL: &str = "/reamesh/xfer/1";
/// Max payload per file chunk over the transfer protocol. Each chunk is one
/// request-response round trip on its own substream, so bigger chunks mean
/// fewer per-request stalls (stream setup, CBOR framing, scheduling); the
/// libp2p CBOR codec caps responses at 10 MiB, so 4 MiB + framing fits.
const CHUNK_SIZE: u64 = 4 * 1024 * 1024;
/// How many chunk requests a downloader keeps in flight at once. Pipelining:
/// the link stays full instead of idling one round-trip per chunk. With 4 MiB
/// chunks this bounds in-flight buffers at 64 MiB.
const DOWNLOAD_WINDOW: usize = 16;
/// How long a peer counts as a source of the download after its last piece.
const DOWNLOAD_SOURCE_FRESH: Duration = Duration::from_secs(3);
/// Where the window starts (and its floor after a timeout). In-flight responses
/// share one connection and complete together, so a window sized for the LAN
/// would make every piece time out on a slower link; it grows toward
/// DOWNLOAD_WINDOW as pieces prove to come back quickly.
const DOWNLOAD_WINDOW_MIN: usize = 4;
/// Progressive join: once the project file and every non-media file have
/// landed, and at least this much media is still outstanding, the download
/// reports `ready` early (status `background: true`) so the extension can open
/// the project with placeholder items while the media keeps streaming in
/// behind it. Below this the whole download finishes first, as before: a
/// sub-second flash of grey placeholders would only look like a glitch.
const PROGRESSIVE_MIN_BYTES: u64 = 16 * 1024 * 1024;
/// Minimum gap between two full-state broadcasts. A subscription to the
/// (publicly announced) session topic needs no passphrase, so a peer flapping
/// its subscription must not be able to make the owner rebroadcast the whole
/// doc every tick.
const FULL_SYNC_MIN_GAP: Duration = Duration::from_secs(3);
/// How long what the owner sends may wait for a slow or paused connection.
/// Gossipsub drops it after 5s by default, and as every update builds on the one
/// before, a guest that misses one takes none of the later ones either. A
/// guest's own proposals keep the default: REAPER has long gone back by then.
const OWNER_SEND_PATIENCE: Duration = Duration::from_secs(600);
/// Soft editing lock (Word/Docs style): whoever edits a field holds it
/// exclusively for this long after their LAST touch. While a field is held,
/// edits to it from anyone else are rejected and snap back with a "X is editing
/// this" notice. The hold refreshes on each touch by the holder and
/// lapses this long after they stop, freeing the field for the next editor. It
/// is symmetric: a client locks the owner out of a field it is editing exactly
/// as the owner locks out a client (the owner is the arbiter, not a privileged
/// editor). The owner is the single serialization point, so a genuine
/// dead-simultaneous first touch resolves to whoever the owner processes first
/// (its own local edits beat an inbound proposal by the network delay).
const LOCK_HOLD: Duration = Duration::from_millis(2000);
/// Fallback for a client's optimistic value when a proposal is never confirmed
/// and no lock broadcast arrives to explain it (lost in transit). The owner's
/// lock broadcast normally snaps a rejected edit back within a tick, well
/// inside this; it only bounds the worst case.
const PROPOSAL_TIMEOUT: Duration = Duration::from_millis(2500);
/// Lobby announcements older than this are considered gone.
const SESSION_STALE: Duration = Duration::from_secs(10);
/// Cap on authoritative updates queued for the host to drain. Far above any
/// legitimate burst (a full-state sync is one message); a flood past this is
/// dropped rather than allowed to exhaust memory.
const MAX_PENDING_UPDATES: usize = 4096;
/// Largest gossip message (gossipsub `max_transmit_size`). Tied to the
/// per-field cap: a proposal or update must fit one maximum-size field
/// (`limits::MAX_CHUNK_FIELD`) with room to spare, and the owner's full-state
/// anti-entropy update of a big project travels as a single message too, so
/// this can't shrink below what real projects need. It bounds the *on-wire*
/// bytes, i.e. after compression and sealing; `MAX_INFLATED_GOSSIP` bounds the
/// tagged message itself.
const MAX_GOSSIP_MESSAGE: usize = 2 * limits::MAX_CHUNK_FIELD;
/// A second byte cap on the same queue. The per-message `max_transmit_size` is
/// 64 MB, so bounding only the *count* would still let ~256 GB accumulate;
/// bounding total bytes keeps the worst case to a fixed, modest ceiling.
const MAX_PENDING_BYTES: usize = 256 * 1024 * 1024;

// Session-topic message tags.
const TAG_AUTHORITATIVE: u8 = b'A';
const TAG_PROPOSAL: u8 = b'P';
/// Lock table: `'L'` + JSON `{"locks":[[section,id,field,holder]...]}`, owner
/// -> all. The owner is the sole lock arbiter; it republishes the live set
/// whenever it changes so every peer knows who is editing what (to snap a
/// rejected edit back at once, name the holder, and (later) show it).
const TAG_LOCKS: u8 = b'L';
/// Presence beacon: `'N'` + JSON `{"name","color"}`, published by every
/// session participant every `PRESENCE_INTERVAL` so peers can show who is in
/// the session (every `PRESENCE_FAST_INTERVAL` while someone follows us).
const TAG_PRESENCE: u8 = b'N';
/// Presence entries not refreshed within this window are dropped.
const PRESENCE_STALE: Duration = Duration::from_secs(8);
/// Beacon cadence when nobody is following this peer: rosters and
/// click-to-follow only need a coarse "where are they".
const PRESENCE_INTERVAL: Duration = Duration::from_secs(1);
/// Beacon cadence while at least one peer's beacon says it *follows us*
/// (`LivePresence::follow` == our peer id). Follow mode mirrors our transport
/// from these beacons, so a play start/stop or a cursor move reaches the
/// follower within ~100ms instead of up to a second. Only the followed peer
/// speeds up: the follower's own beacon is nobody's transport source, and the
/// rest of the session keeps the 1s cadence. Ten ~300-byte messages a second
/// on a mesh of a few peers is negligible even over a VPN.
const PRESENCE_FAST_INTERVAL: Duration = Duration::from_millis(100);
/// Ping (wire name: shared marker): `'M'` + JSON `{"name","pos","by","color","mac"}`,
/// published once when a user pings a timeline spot from the roster bar. Every
/// receiver shows it as a short notice and writes nothing into its project
/// (builds before pings dropped a local, non-synced "⚑" marker instead).
/// Authenticated exactly like a presence beacon (token-keyed MAC over the
/// sender's peer id), so open-topic bystanders can't inject markers.
const TAG_MARKER: u8 = b'M';
/// Live mouse cursor over the arrange: `'C'` + JSON
/// `{"t","g","fy","in","click","down","drag","trim","razor","k","mac"}` (project seconds,
/// track GUID, 0..1 within the track, false once the mouse left the arrange, a
/// press at this spot, the button held, an item drag: see
/// `sanitize_cursor_drag`, an item handle drag: see `sanitize_cursor_trim`, a
/// razor edit: see `sanitize_cursor_razor`, the glyph REAPER's cursor stands for: see
/// `sanitize_cursor_tool`). Sent at most ~30
/// times a second and only while it changes (plus a keep-alive every few
/// seconds); receivers queue them for the in-REAPER cursor layer. MAC'd like a
/// beacon. Additive: builds without it drop the unknown tag unread (the
/// receive match's catch-all), so it needs no `PROTO` bump.
const TAG_CURSOR: u8 = b'C';
/// Live values while someone is in the middle of a gesture (dragging a fader,
/// turning a plug-in knob): `'V'` + JSON `{"tracks":{guid:{"vol","pan",
/// "width"}|{"end":true}},"fx":{"g","fx","p","v"},"mac"}`. A preview only:
/// receivers show it and keep it out of their own capture; the real value
/// arrives as a normal edit when the gesture ends. Sent at most ~30 times a
/// second while values change. MAC'd like a beacon; additive like 'C'.
const TAG_LIVE: u8 = b'V';
/// Chat and notes: `'T'` + JSON, a guest's changes on their way to the host or
/// the host's log for everyone (see `talk.rs`). Only the network task publishes
/// it. Additive like 'C', and so are the beacon's `talk` and `notes` that say
/// who understands it, and the `note` id in a ping that carries a new note to
/// older builds.
const TAG_TALK: u8 = b'T';
/// If the extension's main-thread presence feed (`set_presence`, called every
/// timer tick) has been silent this long while the network thread still runs,
/// REAPER's main thread is stuck (modal dialog, plugin hang): the beacon
/// carries that as `frozen` so peers' rosters can say so.
const MAIN_THREAD_STALE: Duration = Duration::from_secs(4);

/// How often each connected peer is pinged for a round-trip time. The
/// app turns a sustained high RTT into a "slow connection" notice;
/// ping cost is one tiny stream per interval, so a short interval is cheap.
const PING_INTERVAL: Duration = Duration::from_secs(5);
/// A ping that takes this long counts as a (very) slow link, not a dead one:
/// liveness is the topic subscription's business, so a timeout records a
/// pessimistic sample instead of dropping the peer.
const PING_TIMEOUT: Duration = Duration::from_secs(10);
/// Smoothed round-trip samples older than this are forgotten (the peer's
/// connection went quiet or away).
const RTT_STALE: Duration = Duration::from_secs(60);
/// Session farewell: published by the owner right before it stops hosting so
/// clients end cleanly instead of waiting out a silence.
const TAG_SESSION_END: u8 = b'E';
/// Moderation: `'K'` + JSON `{"peer","ban"}`, owner -> all. The named peer
/// ends its session (`end_reason` "kicked" or "banned"); everyone else drops
/// it from their roster at once. A kick is a polite "leave now": the peer may
/// rejoin immediately. A ban also puts the peer id on the ban table below.
const TAG_KICK: u8 = b'K';
/// Ban table: `'B'` + JSON `{"bans":[peer id...]}`, owner -> all, republished
/// whenever the live set changes (a ban, a revoke, an expiry) and to every
/// (re)joining peer. Every session member refuses file requests from, drops
/// gossip of, and blacklists the listed peers, so a banned peer that ignores
/// its 'K' still gets nothing: not the project (every peer serves files), not
/// a roster entry, not an admitted edit.
const TAG_BANS: u8 = b'B';
/// How long a ban keeps a peer id (the lasting per-install identity, i.e.
/// "this device") out. Process-global on the host, so it survives a re-host
/// within the window; not persisted across a REAPER restart.
pub const BAN_DURATION: Duration = Duration::from_secs(30 * 60);
/// Sealed envelope: `'X'` + 24-byte nonce + XChaCha20-Poly1305 ciphertext of a
/// whole tagged message (tag byte included, so even message *types* are
/// hidden). In a passphrase-protected session every session-topic message is
/// sealed with a key derived from the session token, and unsealed messages are
/// dropped: a LAN peer without the passphrase can subscribe to the (publicly
/// announced) topic but can neither read the gossip nor lift the session token
/// out of a proposal envelope. Open sessions stay plaintext (no secret to
/// derive a key from). The sender's peer id is bound as AAD, so a captured
/// ciphertext replayed from a different (transport-authenticated) peer id
/// fails to open.
const TAG_SEALED: u8 = b'X';
/// XChaCha20 nonce length: 24 bytes, safe to draw at random per message.
const SEAL_NONCE_LEN: usize = 24;
/// Compressed envelope: `'Z'` + one zstd frame (content size recorded) of a
/// whole tagged session-topic message, tag byte included. Applied centrally in
/// `publish_session` *before* sealing (ciphertext doesn't compress), so on a
/// protected session the wire carries `'X'`(`'Z'`(msg)) and the tag stays
/// hidden. Any tag may be wrapped; in practice only messages carrying chunk
/// text get past `COMPRESS_MIN_BYTES` (`'A'` updates, `'P'` proposals with FX
/// chains / envelopes / item chunks, a large `'L'` lock table), while beacons,
/// cursors and live values stay far below it and cost no CPU. Receivers unwrap
/// right after the confidentiality gate and dispatch the inner message as if
/// it had arrived bare; a `'Z'` (or `'X'`) inside a `'Z'` is refused.
const TAG_COMPRESSED: u8 = b'Z';
/// Tagged session messages shorter than this go out uncompressed: a few KB is
/// a single packet or two either way, and small edits (a fader, a rename, one
/// item chunk) are the common case, so they cost zero CPU. Larger ones are
/// compressed and sent wrapped only if that actually saves bytes.
const COMPRESS_MIN_BYTES: usize = 4 * 1024;
/// zstd level for session gossip. The network thread compresses inline, so it
/// must be cheap: 3 is zstd's default (~300+ MB/s), and on base64 plug-in
/// state, which is what makes these messages big, higher levels buy almost
/// nothing (entropy coding of the 64-symbol alphabet does most of the work).
const COMPRESS_LEVEL: i32 = 3;
/// Largest message a `'Z'` envelope may inflate to, and so the largest tagged
/// message `publish_session` will send at all. `MAX_GOSSIP_MESSAGE` bounds the
/// *on-wire* (compressed, sealed) size; compression lets a bigger full-state
/// `'A'` of a large project fit through it, so the inflated cap sits above it,
/// but it stays a hard ceiling: a decompression bomb gets at most this much
/// memory (allocated exactly to the frame's declared size, never grown), and
/// one message can't swamp `MAX_PENDING_BYTES`.
const MAX_INFLATED_GOSSIP: usize = 2 * MAX_GOSSIP_MESSAGE;
/// Client fallback: if the owner has been gone from the session topic this
/// long (crash, network drop: no farewell seen), treat the session as ended.
const OWNER_GONE_TIMEOUT: Duration = Duration::from_secs(12);
/// The same fallback when no connection to the owner is left at all (its
/// REAPER crashed or quit, so the OS closed the sockets): redials get this
/// long to bring it back before the session counts as lost, instead of the
/// full OWNER_GONE_TIMEOUT kept for a connection that only looks alive. Not
/// used for OWNER_GONE_TIMEOUT after our own network changed or the machine
/// slept: then the sockets died on our side and the host is likely still up.
const OWNER_UNREACHABLE_TIMEOUT: Duration = Duration::from_secs(5);
/// A host whose machine slept or lost its network never closes its connection, and
/// gossipsub lists it for as long as that stands: nothing heard from it for this
/// long (it beacons every second) and the connection is dropped, which starts the
/// redials and the fallbacks above.
const OWNER_SILENT_TIMEOUT: Duration = Duration::from_secs(10);
/// How often a client redials an owner it has no connection to.
const OWNER_REDIAL: Duration = Duration::from_secs(1);
/// How long a beacon from a peer that just left the session is ignored: gossipsub
/// sends the farewell ahead of what was queued before it.
const LEFT_QUIET: Duration = Duration::from_secs(2);
/// A tick this late (they come every 500ms) means the machine slept.
const TICK_GAP_SLEPT: Duration = Duration::from_secs(3);
/// How long a joining client waits for the owner to answer the manifest
/// request before the join fails (covers an owner that died between the
/// announcement and the join: the lobby entry stays cached for a while).
const MANIFEST_TIMEOUT: Duration = Duration::from_secs(20);
/// Post-manifest safety net: a download that has not written a single new
/// byte for this long is declared dead instead of requeueing pieces forever.
/// The owner-gone fallback usually fires first; this covers an owner that is
/// still on the topic but no longer serving.
const DOWNLOAD_STALL_TIMEOUT: Duration = Duration::from_secs(60);
/// How often the owner re-walks the served project to keep the manifest
/// honest. A joiner plans its whole download from the manifest, including piece
/// offsets, chunk lengths, and the blake3 hash. A file the host
/// changes mid-session (a Ctrl+S rewriting the .rpp, above all) has to be
/// picked up, or every later join stalls on chunk lengths that no longer match.
const MANIFEST_REFRESH: Duration = Duration::from_secs(5);
/// How long a joiner's request for the manifest waits for a look at the folder
/// (see `ManifestDesk`) before it gets the list as it is.
const MANIFEST_HOLD: Duration = Duration::from_secs(4);
/// A look that takes longer than this (a big file to hash) is cut short: the
/// project file alone is checked, and the rest catches up later.
const MANIFEST_LOOK_PATIENCE: Duration = Duration::from_secs(3);
/// At least this long between two looks, however many joiners ask.
const MANIFEST_LOOK_GAP: Duration = Duration::from_millis(250);
/// A download whose file isn't the one the manifest describes asks the host for
/// the list again this often, and for this long: a host before 1.5 notices a
/// saved project only after `MANIFEST_REFRESH`.
const RELIST_EVERY: Duration = Duration::from_secs(1);
const RELIST_TIMEOUT: Duration = Duration::from_secs(30);
/// How often one file may be listed anew within a download before it is given up.
const RELIST_MAX: u32 = 10;
/// Age after which an unused staging copy of a downloaded project is deleted.
/// Every join downloads a full copy into its own directory and nothing else
/// ever removes them, so without this a week of sessions leaves tens of
/// gigabytes behind that no UI can clear.
const STAGING_MAX_AGE: Duration = Duration::from_secs(7 * 24 * 60 * 60);

type Fields = JsonMap<String, JsonValue>;
type SectionState = HashMap<String, Fields>;
/// section -> id -> fields
type StateMap = HashMap<String, SectionState>;
/// (section, id, field)
type FieldKey = (String, String, String);

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Role {
    Owner,
    Client,
}

// ---------- file transfer protocol types ----------

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
struct FileMeta {
    /// Path relative to the project directory, '/'-separated.
    path: String,
    size: u64,
    /// blake3 of the file's (uncompressed) contents, hex. Lets a downloader
    /// skip files it already has byte-for-byte (resume/dedup) and verify each
    /// completed file.
    #[serde(default)]
    hash: String,
}

#[derive(Debug, Serialize, Deserialize)]
enum XferRequest {
    /// Initial project manifest. `auth` is the requester's `xfer_proof` for
    /// this (requester, server) pair, never the session token itself; the
    /// owner refuses to serve without the right one.
    Manifest { auth: String },
    /// Fetch of a single project-relative file at `offset`. Served by every
    /// session peer (not just the owner) from its project copy: this is what
    /// both the windowed initial download and mid-session media fetch ride.
    File { path: String, offset: u64, auth: String },
    /// The host's lobby announce, asked for by a ticket joiner once it is
    /// connected to the pinned host. The lobby runs over LAN connections only
    /// (`relay::LanOnly`), so a guest that came in through a relay, a VPN or a
    /// hole punch learns the session this way. Needs no proof: it says what
    /// the LAN lobby says, minus an open session's link secret.
    Announce,
}

#[derive(Debug, Serialize, Deserialize)]
enum XferResponse {
    Manifest {
        session_id: String,
        session_name: String,
        project_file: String,
        files: Vec<FileMeta>,
        /// Host-reported session meta JSON ("" when the host never set one):
        /// track count + the plugin list parsed from the served .rpp. Shown in
        /// the joiner's trust dialog and checked against the actually-received
        /// project before it opens. `default` keeps older peers decodable.
        #[serde(default)]
        meta: String,
        /// The host's `xfer_proof` for (host, requester): proves the host
        /// knows the session passphrase, so a look-alike session can't pose
        /// as the real one. The requester checks it before trusting anything
        /// else in the manifest.
        #[serde(default)]
        host_proof: String,
    },
    /// Response to `File`: `size` is the file's full *uncompressed* length so
    /// the requester knows when it is done; `data` is one chunk, zstd-deflated
    /// when `compressed` (project text files only: audio is left raw).
    FileChunk {
        size: u64,
        compressed: bool,
        #[serde(with = "serde_bytes")]
        data: Vec<u8>,
        /// blake3 of the whole file when the server knows it (the owner, from
        /// its hashed manifest, while the file still has the listed size); ""
        /// otherwise. A mid-session fetch from the owner verifies against it.
        #[serde(default)]
        hash: String,
        /// The server's `xfer_proof(token, PROOF_SERVE, server, requester)`.
        #[serde(default)]
        proof: String,
    },
    /// Response to `Announce`: the announce JSON, as on the lobby.
    Announce { announce: String },
    Error {
        message: String,
    },
}

// ---------- shared state between FFI thread and network task ----------

#[derive(Clone, Debug)]
struct SessionInfo {
    session_id: String,
    session_name: String,
    project_file: String,
    owner: String, // peer id string
    /// The host's *self-reported* display name and color, carried on the public
    /// lobby announce so the lobby can say who is hosting before a join (there
    /// is no presence beacon until after the manifest is accepted). Bound to
    /// the authenticated signer like everything else in the announce, but the
    /// values themselves are chosen by the host: the UI must present them as a
    /// claimed label, never as a verified identity.
    owner_name: String,
    owner_color: String,
    /// Whether the session is passphrase-protected, and the per-session salt a
    /// client mixes with the passphrase to reproduce the access token.
    auth: bool,
    salt: String,
    /// Project size as announced (shareable file count + total bytes), so the
    /// lobby can show what a join would download before anyone commits.
    files: u64,
    bytes: u64,
    last_seen: Instant,
    /// Set when a *different* peer announced this same session id while the
    /// first-seen owner's entry was still live. The first-seen owner keeps the
    /// entry (see the announce handler), and the lobby greys the session out:
    /// a session id is public, so an impostor can otherwise re-point a card at
    /// itself simply by announcing faster than the real host.
    contested: bool,
    /// The host build's `PROTO` and version, from its announce (0 / "" from a
    /// build that predates them). A different `proto` can't be joined.
    proto: u32,
    version: String,
    /// An open session's link secret, from its LAN announce ("" for none). An
    /// open session hosted with a relay derives its token from this instead
    /// of the empty passphrase, so a stranger who reaches the host through the
    /// relay needs the link, while LAN peers still join without typing.
    open_secret: String,
    /// Known only from the host's direct answer to a ticket or relay join, never
    /// heard on the LAN lobby: not a session of this network.
    direct: bool,
}

#[derive(Clone, Debug, Default)]
struct StatusState {
    /// "hosting" | "browsing" | "connecting" | "downloading" | "ready" |
    /// "failed" | "ended" (the owner stopped the session)
    state: String,
    progress: f64,
    /// Byte counters behind `progress` while downloading (0 otherwise): the
    /// app shows "412 MB / 1.3 GB" and a transfer rate from these.
    done_bytes: u64,
    total_bytes: u64,
    /// File counters for the same download ("busy with file 3 of 41").
    files_done: u64,
    files_total: u64,
    /// Peer ids that delivered a piece of the download in the last few
    /// seconds: who the project is coming from right now (swarming).
    sources: Vec<String>,
    /// Relative path of the file whose chunk arrived most recently ("" outside
    /// a download): the ReaMesh app's download screen shows its name.
    current_file: String,
    /// True while a progressive join is `ready` with media still downloading
    /// in the background (see PROGRESSIVE_MIN_BYTES). The byte/file counters
    /// keep moving meanwhile; it drops to false when the last file lands.
    background: bool,
    project_path: Option<String>,
    /// A finished join into a linked folder waits for `Reamesh::commit_join`:
    /// `ready`, but the folder is still as it was.
    commit_pending: bool,
    /// While `commit_pending`: the downloaded project file, which until then
    /// sits under its temp name unless it was unchanged.
    verify_path: Option<String>,
    /// The folder a join downloads into (set when it starts), so the app
    /// can tell that copy is in use before the project is open.
    dir: Option<String>,
    /// Where in that folder this join put the project file the user had there, when
    /// it held changes the session doesn't have.
    kept_copy: Option<String>,
    session_id: Option<String>,
    session_name: Option<String>,
    message: Option<String>,
    /// Why state is "ended": "host_ended" (deliberate farewell) or
    /// "host_lost" (owner vanished: a reconnect attempt is worthwhile).
    end_reason: Option<String>,
}

impl StatusState {
    fn to_json(
        &self,
        reverts: usize,
        reverted: Vec<JsonValue>,
        probe: JsonValue,
        fetch: (u64, u64),
        sending: usize,
    ) -> String {
        json!({
            "state": self.state,
            "progress": self.progress,
            "done_bytes": self.done_bytes,
            "total_bytes": self.total_bytes,
            "files_done": self.files_done,
            "files_total": self.files_total,
            "sources": self.sources,
            "current_file": self.current_file,
            "background": self.background,
            // Mid-session fetches, which the counters above don't cover (see
            // FetchProgress): bytes so far and bytes expected, 0 when idle.
            "fetch_done": fetch.0,
            "fetch_total": fetch.1,
            // Files of this guest's that the host doesn't have yet.
            "sending": sending,
            "project_path": self.project_path,
            "commit_pending": self.commit_pending,
            "verify_path": self.verify_path,
            "dir": self.dir,
            "kept_copy": self.kept_copy,
            "session_id": self.session_id,
            "session_name": self.session_name,
            "message": self.message,
            "end_reason": self.end_reason,
            "reverts": reverts,
            // Tail of recent (section,id,by) snap-backs, most recent last. The
            // cumulative `reverts` counter tells the consumer how many are new,
            // so it can name *what* snapped back and *who* holds it.
            "reverted": reverted,
            // Passphrase pre-check outcome: {session_id, ok|null} or null.
            "probe": probe,
        })
        .to_string()
    }
}

struct DocState {
    doc: Doc,
    /// Snapshot of the doc as of the last moment the host was in sync with it
    /// (after the previous push_local or drain_remote on the owner; after the
    /// previous drain_remote on a client). drain_remote diffs the doc against
    /// this, which is what keeps already-seen changes from echoing back out.
    last_state: StateMap,
    /// Owner only: (section, id, field) -> who holds the soft editing lock and
    /// when they last touched it. A lock is "live" for `LOCK_HOLD` after its
    /// last touch; see `lock_holder`. The holder is a peer id string (the
    /// owner's own id for owner-held fields).
    locks: HashMap<FieldKey, Lock>,
    /// Client only: (section, id, field) -> (proposed value, when proposed).
    /// Proposed value, when it was sent, and how often it has been re-sent.
    pending: HashMap<FieldKey, (JsonValue, Instant, u8)>,
    /// Client only: an edit of this session never reached the owner, so only this
    /// copy of the project has it.
    unsent: bool,
}

/// A file this guest brought into the session and the host doesn't have yet.
struct Outgoing {
    /// When it was last proposed or asked for: a host that has the file already, or
    /// refused the item, never asks.
    touched: Instant,
    /// Pieces of it on their way to the host right now.
    sending: usize,
}
const OUTGOING_GRACE: Duration = Duration::from_secs(20);

#[derive(Clone, Debug)]
struct Lock {
    holder: String,
    touched: Instant,
}

/// The current holder of a field's lock, or None if unlocked / lapsed. Prunes
/// the entry when it has lapsed so the map stays bounded and so a later edit by
/// the same peer is treated as a fresh acquisition (not a refresh of a dead
/// lock).
fn lock_holder(locks: &mut HashMap<FieldKey, Lock>, key: &FieldKey, now: Instant) -> Option<String> {
    match locks.get(key) {
        Some(l) if now.duration_since(l.touched) < LOCK_HOLD => Some(l.holder.clone()),
        Some(_) => {
            locks.remove(key);
            None
        }
        None => None,
    }
}

/// The live lock table as `[[section, id, field, holder] ...]`, pruning lapsed
/// entries. Used by the owner to broadcast who is editing what.
fn live_locks(locks: &mut HashMap<FieldKey, Lock>, now: Instant) -> Vec<(FieldKey, String)> {
    locks.retain(|_, l| now.duration_since(l.touched) < LOCK_HOLD);
    let mut out: Vec<(FieldKey, String)> = locks
        .iter()
        .map(|(k, l)| (k.clone(), l.holder.clone()))
        .collect();
    out.sort();
    out
}

/// Serialize a live-lock list to the `{"locks":[[section,id,field,holder]...],
/// "seq"}` wire shape (TAG_LOCKS payload); `seq` is the owner's control
/// sequence (see `limits::ctl_fresh`).
fn lock_table_json(locks: &[(FieldKey, String)], seq: u64) -> Vec<u8> {
    let arr: Vec<JsonValue> = locks
        .iter()
        .map(|((s, id, f), h)| json!([s, id, f, h]))
        .collect();
    json!({ "locks": arr, "seq": seq }).to_string().into_bytes()
}

/// The owner's next control-message sequence ('K', 'B', 'L').
fn next_ctl_seq(shared: &Shared) -> u64 {
    limits::next_anchored_seq(&shared.ctl_seq)
}

/// Whether an owner control message of `kind` carrying `v["seq"]` is newer
/// than every one accepted on that stream before (see `limits::ctl_fresh`).
fn ctl_msg_fresh(
    me: &str,
    topic: &gossipsub::IdentTopic,
    owner: &str,
    kind: &str,
    v: &JsonValue,
) -> bool {
    let seq = v.get("seq").and_then(|x| x.as_u64()).unwrap_or(0);
    let stream = limits::ctl_stream(me, &topic.hash().to_string(), owner, kind);
    let fresh = limits::ctl_fresh(stream, seq);
    if !fresh {
        eprintln!("[reamesh] dropped a stale or replayed '{kind}' control message (seq {seq})");
    }
    fresh
}

/// Parse a TAG_LOCKS payload back into a `(section,id,field) -> holder` map.
fn parse_lock_table(v: &JsonValue) -> HashMap<FieldKey, String> {
    let mut map = HashMap::new();
    if let Some(arr) = v.get("locks").and_then(|x| x.as_array()) {
        for e in arr {
            if let Some(t) = e.as_array()
                && t.len() == 4
                && let (Some(s), Some(id), Some(f), Some(h)) =
                    (t[0].as_str(), t[1].as_str(), t[2].as_str(), t[3].as_str())
            {
                map.insert((s.to_string(), id.to_string(), f.to_string()), h.to_string());
            }
        }
    }
    map
}

struct Shared {
    doc: Mutex<DocState>,
    /// Authoritative yrs updates received from the owner, queued for drain.
    inbound: Mutex<Vec<Vec<u8>>>,
    /// Set when the network task changed the doc directly (owner admitting a
    /// proposal), so drain_remote knows to diff even with an empty queue.
    dirty: AtomicBool,
    listen_addrs: Mutex<Vec<Multiaddr>>,
    /// Sessions currently announced on the lobby (client side).
    sessions: Mutex<HashMap<String, SessionInfo>>,
    status: Mutex<StatusState>,
    /// Directory this peer serves (and fetches) session files from: the
    /// project dir on the owner, the downloaded copy on clients (set once the
    /// initial transfer completes).
    serve_dir: Mutex<Option<PathBuf>>,
    /// The folder the next join goes into instead of the staging folder, if
    /// any: a linked copy of the project. `start_join` takes it, once.
    join_dest: Mutex<Option<JoinDest>>,
    /// A finished download whose linked folder hasn't changed yet (see
    /// `Reamesh::commit_join`).
    held_commit: Mutex<Option<Download>>,
    /// This session's copy is a folder of the user's (see `JoinDest`): it may
    /// hold other things of theirs, so it serves less (see `may_serve`).
    dest_join: AtomicBool,
    /// Media this user put on the timeline themselves during a join into a
    /// linked folder, as `path_key`s: all that folder serves beyond the session's
    /// own files.
    own_media: Mutex<HashSet<String>>,
    /// Client only: by `path_key`, what leaving now would take from the host.
    outgoing: Mutex<HashMap<String, Outgoing>>,
    /// What the mid-session fetches add up to, for the status.
    fetch_progress: Mutex<FetchProgress>,
    /// Peer ids currently subscribed to the session topic (fetch candidates;
    /// its length is the peer count).
    session_peers: Mutex<Vec<PeerId>>,
    /// Access token every peer in this session shares (empty = open session).
    /// Requests carry it; serving peers refuse mismatches. Set on the owner at
    /// host time and on a client when it joins (derived from the salt in the
    /// announcement + the passphrase the user supplied).
    auth_token: Mutex<String>,
    /// Latest *authenticated* presence beacon per peer id string (display
    /// name + color). Beacons whose MAC doesn't verify never land here.
    peers_info: Mutex<HashMap<String, PeerPresence>>,
    /// Smoothed round-trip time (ms) per connected peer id string, from the
    /// libp2p ping behaviour, plus when the last sample landed. Surfaced per
    /// roster entry as `rtt` so the app can say "slow connection to X".
    peer_rtt: Mutex<HashMap<String, (f64, Instant)>>,
    /// Peer id string of the session owner (self when hosting).
    owner_peer: Mutex<String>,
    /// Client only: how many of this peer's edits were snapped back because
    /// someone else held the field's lock (cumulative). Surfaced via status so
    /// the UI can tell the user their edit didn't stick rather than letting it
    /// silently revert.
    reverts: AtomicUsize,
    /// Client only: (section, id, holder) of recently snapped-back fields, most
    /// recent last, bounded. Pairs with `reverts` so the UI can name *what* was
    /// reverted (e.g. the track) and *who* was editing it.
    reverts_detail: Mutex<VecDeque<(String, String, String)>>,
    /// The live editing-lock table as last seen: the owner stores what it last
    /// broadcast (to detect changes worth resending); a client stores what the
    /// owner last sent. Keyed (section, id, field) -> holder peer id. Lets a
    /// client snap a rejected edit back at once and name who holds the field.
    peer_locks: Mutex<HashMap<FieldKey, String>>,
    /// When `peer_locks` was last replaced by an owner broadcast (client side).
    ///
    /// A lock table that arrived *before* we made an edit says nothing about
    /// that edit's fate: the holder it names may well have lapsed in the
    /// meantime, which is precisely the moment a new editor takes the field.
    /// Snapping back on such a table produces a visible glitch (the edit
    /// reverts, then the owner admits it and it re-applies) and made the
    /// lock-lapse handover test flaky under load. Only a table received after
    /// the proposal is evidence; otherwise the `PROPOSAL_TIMEOUT` fallback
    /// decides.
    peer_locks_at: Mutex<Option<Instant>>,
    /// Owner only: fields whose owner-local edit was rejected because a client
    /// holds the lock. drain_remote re-emits the authoritative (holder's) value
    /// for these so the owner's own REAPER snaps back: the lock binds the owner
    /// too. Carries the holder id for the "X is editing this" notice.
    force_revert: Mutex<Vec<(FieldKey, String)>>,
    /// Result of the latest passphrase pre-check (`check_passphrase`):
    /// `(session_id, Some(ok), preview)` once it resolves, `(session_id, None,
    /// Null)` while in flight, `None` when no probe is active. Lets the app
    /// validate a passphrase against the owner *before* it shows the trust
    /// dialog or starts the download, so a wrong passphrase shows an inline
    /// error in the input instead of flashing the whole join animation. On
    /// success `preview` carries what a join would mean, straight from the
    /// owner's manifest: file count, total bytes, project file name, and the
    /// host-reported session meta (track count + plugin list): everything the
    /// trust dialog shows. All of it is *host-reported*: the UI labels it as a
    /// claim, and the post-download verify checks the plugin part for real.
    probe_result: Mutex<Option<(String, Option<bool>, JsonValue, &'static str)>>,
    /// Client: sequence of the last proposal sent (see next_proposal_seq).
    proposal_seq: AtomicU64,
    /// Owner: the last admitted sequence per proposer: anything not newer is
    /// a replay. Kept for the whole hosting run, across a guest's re-subscribe
    /// (its sequence is wall-clock anchored, so a rejoining guest's new
    /// proposals are newer anyway).
    proposal_seqs: Mutex<HashMap<String, u64>>,
    /// Owner: sequence of the last control message ('K', 'B', 'L') sent; see
    /// `limits::ctl_fresh` for how receivers use it.
    ctl_seq: AtomicU64,
    /// The session meta blob for the current session: what this owner set via
    /// `set_session_meta`, or (on a client) what the owner's manifest claimed.
    /// The extension reads it back after the download to verify the received
    /// project against the claim before opening it.
    session_meta: Mutex<String>,
    /// Shared markers received from peers ('M' messages), queued for the
    /// extension to drain on its main-thread tick and drop into the project as
    /// local, non-synced markers.
    marker_inbox: Mutex<Vec<JsonValue>>,
    /// Cursor updates received from peers ('C' messages), oldest first,
    /// drained by the extension's cursor layer.
    cursor_inbox: Mutex<Vec<JsonValue>>,
    /// Live gesture values received (`TAG_LIVE`), oldest first, capped.
    live_inbox: Mutex<Vec<JsonValue>>,
    /// Peer ids currently banned from this session: on the owner a mirror of
    /// the process-global ban table (refreshed every tick; the tick's diff
    /// against it is what triggers the blacklist + 'B' broadcast), on a
    /// client what the owner last broadcast ('B'). Consulted by gossip
    /// dispatch, the roster, and (on clients) file serving; the owner serves
    /// against the live table itself.
    banned: Mutex<HashSet<String>>,
    /// Client only: `path_key`s of the files this copy may serve to other
    /// peers besides what the live doc references: every path of the
    /// manifest it downloaded, plus what it fetched mid-session. Anything
    /// else in the folder (the user's own renders, a project they saved in
    /// there) stays private.
    servable: Mutex<HashSet<String>>,
    /// Owner: what the invite link says besides the addresses (see
    /// `TicketExtra`); default on clients.
    ticket_extra: Mutex<TicketExtra>,
    /// How each connected peer is reached right now, for the roster's
    /// "via relay" / "direct" line.
    links: Mutex<HashMap<PeerId, LinkState>>,
    /// Relayed connections established so far (tests read it through
    /// `Reamesh::relayed_connections`).
    relayed_conns: AtomicU64,
    /// Chat and notes of the session this handle is in.
    talk: Mutex<Option<Arc<talk_desk::Session>>>,
    /// Test hooks: `TALK_LOSE`, `TALK_NONE`.
    talk_test: AtomicU8,
}

/// Lose every chat and notes message that arrives.
const TALK_LOSE: u8 = 1;
/// Be a build from before chat and notes.
const TALK_NONE: u8 = 2;

/// The parts of the owner's invite link that aren't its addresses.
#[derive(Clone, Debug, Default)]
struct TicketExtra {
    /// The session needs a passphrase (`s=1`).
    auth: bool,
    /// An open session's link secret (`x=`), "" when there is none.
    secret: String,
    /// The relays the host reserves on (`r=`).
    relays: Vec<relay::RelayAddr>,
}

/// Open connections to one peer, by kind. A peer reached only through a
/// relay circuit shows as "via relay"; one that was relayed and now has a
/// direct connection (DCUtR) as "direct"; a peer that was never relayed says
/// nothing (the LAN/VPN case, nothing worth pointing out).
#[derive(Clone, Copy, Debug, Default)]
struct LinkState {
    direct: usize,
    relayed: usize,
    was_relayed: bool,
    /// The last hole punch to this peer failed: its router doesn't let a direct
    /// connection through, or ours doesn't.
    punch_failed: bool,
}

impl LinkState {
    fn label(&self) -> &'static str {
        if self.direct > 0 && self.was_relayed {
            "direct"
        } else if self.direct == 0 && self.relayed > 0 {
            "relay"
        } else {
            ""
        }
    }
}

#[derive(Clone, Debug)]
struct PeerPresence {
    name: String,
    color: String,
    /// GUID of the track this peer is currently focused on ("" if none).
    focus: String,
    /// Where this peer is in the timeline (project seconds): play cursor while
    /// rolling, else edit cursor. Used by the roster's click-to-follow to centre
    /// the view on them; not drawn as a live playhead.
    play: f64,
    /// This peer's arrange-view span (project seconds); click-to-follow adopts
    /// it so the follower lands with the same zoom + scroll. 0/0 = unknown.
    v0: f64,
    v1: f64,
    /// Whether this peer's transport is rolling (drives follow mode).
    playing: bool,
    /// Peer id this peer is following ("" = nobody): the followed person's
    /// roster shows "someone is following you" from this.
    follow: String,
    /// GUIDs of the media items this peer has selected (capped, see
    /// `PRESENCE_SEL_MAX`); a follower mirrors the selection.
    sel: Vec<String>,
    /// The FX window this peer is editing in (see `LivePresence::fx`), Null
    /// when none is open; a follower opens the same one.
    fx: JsonValue,
    /// This peer's REAPER main thread has stopped feeding presence while its
    /// network thread still beacons: i.e. their REAPER isn't responding.
    frozen: bool,
    /// This peer joined without effects: it watches and never proposes an
    /// edit. Rosters say so; nothing else depends on it.
    view: bool,
    /// What this peer is recording right now (see `sanitize_rec`), Null when
    /// not recording: the arrange layer grows a box for it.
    rec: JsonValue,
    /// How far this peer's chat and notes are; None = a build without them.
    talk: Option<u64>,
    /// Its build takes notes.
    notes: bool,
    last_seen: Instant,
    /// Verified beacons received from this peer so far (tests read the rate
    /// through `Reamesh::beacon_count`; nothing on the wire depends on it).
    beacons: u64,
}

/// Process-wide display profile (name, color hex), set by the ReaMesh app
/// through the control server (or `reamesh_set_profile`). Global rather than
/// per-session: it describes the user, not the session, and must survive
/// host/join/leave cycles. Kept on disk too (`profile_path`): a note can be
/// written in REAPER before the app is opened.
static PROFILE: Mutex<(String, String)> = Mutex::new((String::new(), String::new()));

/// One banned peer: the display name it had when banned (for the host's ban
/// list; "" if it never beaconed one) and when the ban lapses, both as a
/// monotonic deadline (for pruning) and as wall-clock unix ms (for the UI: an
/// absolute stamp keeps the composed app state from churning every tick).
#[derive(Clone, Debug)]
struct Ban {
    name: String,
    /// Identity color at ban time (the roster's, so the host recognises the
    /// avatar in the ban list; the id-derived default if it never sent one).
    color: String,
    until: Instant,
    until_unix_ms: u64,
}

/// Process-wide ban table, peer id -> ban. Global like PROFILE: a ban is about
/// the *device* (its lasting peer id), not the session, and it must outlive a
/// stop-hosting / re-host cycle inside its window. Expired entries are pruned
/// on every read.
static BANS: std::sync::LazyLock<Mutex<HashMap<String, Ban>>> =
    std::sync::LazyLock::new(|| Mutex::new(HashMap::new()));

/// The live ban table (expired entries pruned), as `(peer id, ban)` pairs.
fn live_bans() -> Vec<(String, Ban)> {
    let mut bans = BANS.lock().unwrap();
    let now = Instant::now();
    bans.retain(|_, b| b.until > now);
    let mut out: Vec<(String, Ban)> = bans.iter().map(|(k, v)| (k.clone(), v.clone())).collect();
    out.sort_by(|a, b| a.1.until.cmp(&b.1.until));
    out
}

/// Peer ids currently banned (see `live_bans`).
fn banned_ids() -> HashSet<String> {
    live_bans().into_iter().map(|(id, _)| id).collect()
}

/// The live ban list for the ReaMesh app, as a JSON array of
/// `{"id","name","color","expires_at"}` (`expires_at` = unix ms), soonest to lapse
/// first. Independent of any session handle: the table is process-global.
pub fn bans_json() -> String {
    let arr: Vec<JsonValue> = live_bans()
        .into_iter()
        .map(|(id, b)| {
            json!({ "id": id, "name": b.name, "color": b.color, "expires_at": b.until_unix_ms })
        })
        .collect();
    json!(arr).to_string()
}

/// Revoke a ban early. Returns whether the peer was banned. The hosting
/// network task notices the table change on its next tick and republishes it
/// (so every session member un-blacklists the peer); nothing to do when not
/// hosting: the entry is simply gone.
pub fn unban(peer_id: &str) -> bool {
    BANS.lock().unwrap().remove(peer_id).is_some()
}

fn unix_ms_now() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

pub fn set_profile(name: &str, color: &str) {
    let new = clamp_profile(name, color);
    // Held while writing, so the file ends up with the newest one.
    let mut p = PROFILE.lock().unwrap();
    if *p == new {
        return;
    }
    *p = new;
    if !p.0.is_empty()
        && let Some(path) = profile_path()
        && let Err(e) = store_profile_at(&path, &p.0, &p.1)
    {
        eprintln!("[reamesh] could not store the profile in {}: {e}", path.display());
    }
}

fn clamp_profile(name: &str, color: &str) -> (String, String) {
    (name.chars().take(64).collect(), color.chars().take(16).collect())
}

/// Next to the identity file, one for all REAPER instances sharing the folder:
/// they are the same user. None without a registered identity path.
fn profile_path() -> Option<PathBuf> {
    identity_dir().map(|dir| dir.join("reamesh-profile.json"))
}

/// Written beside and renamed, so another instance never reads half a file.
fn store_profile_at(path: &Path, name: &str, color: &str) -> std::io::Result<()> {
    let part = path.with_extension(format!("{}.part", std::process::id()));
    fs::write(&part, json!({ "name": name, "color": color }).to_string())?;
    fs::rename(&part, path).inspect_err(|_| {
        let _ = fs::remove_file(&part);
    })
}

fn load_profile_at(path: &Path) -> Option<(String, String)> {
    let v: JsonValue = serde_json::from_slice(&fs::read(path).ok()?).ok()?;
    let get = |k: &str| v.get(k).and_then(|x| x.as_str()).unwrap_or("");
    let profile = clamp_profile(get("name"), get("color"));
    (!profile.0.is_empty()).then_some(profile)
}

/// The local user's live "where am I" state, set by the extension each tick and
/// gossiped on the presence beacon so peers can show where each person is: which
/// track they're focused on (the roster track number) and where they sit in the
/// timeline (so click-to-follow can centre the view on them). Like PROFILE it's
/// process-global: it describes the user, not the session. GUIDs (never
/// indices) are the shared identity; peers resolve them against their own
/// project.
#[derive(Clone)]
struct LivePresence {
    focus: String,
    /// Timeline position (project seconds): play cursor while rolling, else edit
    /// cursor. Drives the roster's click-to-follow, not a live playhead.
    play: f64,
    /// Arrange-view span (project seconds, start/end) so click-to-follow can
    /// reproduce this peer's zoom + scroll, not just centre on their cursor.
    v0: f64,
    v1: f64,
    /// Whether the transport is rolling: follow mode mirrors the followed
    /// peer's transport, so "playing" has to ride the beacon, not be inferred.
    playing: bool,
    /// Peer id this user is currently *following* ("" = nobody). Broadcast so
    /// the followed person's roster can show "someone is following you".
    follow: String,
    /// GUIDs of the selected media items, so a follower sees the same items
    /// selected as the person they follow (what they are about to edit).
    sel: Vec<String>,
    /// The FX window this user is editing in: `{"track": <track guid>,
    /// "fx": <index>, "float": bool}` for a track FX, plus `"item": <item
    /// guid>, "take": <index>` for a take FX; Null when no FX window is open.
    /// A follower opens (and switches) the same window. The extension composes
    /// it from REAPER's focused-FX state; `sanitize_fx` bounds what is kept.
    fx: JsonValue,
    /// This user joined without effects, i.e. view-only.
    view: bool,
    /// What this user is recording right now (see `sanitize_rec`), Null when
    /// not recording.
    rec: JsonValue,
}

static LIVE: Mutex<LivePresence> = Mutex::new(LivePresence {
    focus: String::new(),
    play: 0.0,
    v0: 0.0,
    v1: 0.0,
    playing: false,
    follow: String::new(),
    sel: Vec::new(),
    fx: JsonValue::Null,
    view: false,
    rec: JsonValue::Null,
});

/// Most selected-item GUIDs a presence beacon carries. A followed peer beacons
/// ten times a second, so the list is bounded; a bigger selection mirrors as
/// its first entries. Applied both to what the extension feeds us and to what
/// arrives from a peer (untrusted).
const PRESENCE_SEL_MAX: usize = 256;

/// Bound a beacon's `sel` field: at most `PRESENCE_SEL_MAX` GUID-sized strings.
fn sanitize_sel(v: Option<&JsonValue>) -> Vec<String> {
    v.and_then(|x| x.as_array())
        .map(|a| {
            a.iter()
                .filter_map(|g| g.as_str())
                .filter(|g| !g.is_empty())
                .take(PRESENCE_SEL_MAX)
                .map(|g| g.chars().take(64).collect())
                .collect()
        })
        .unwrap_or_default()
}

/// Most tracks a beacon's `rec` names.
const PRESENCE_REC_MAX: usize = 64;

/// Bound a beacon's `rec` field: `{"t0": project seconds the recording
/// started at, "tracks": [GUIDs of the tracks recording]}`. Anything else, or
/// no track, is Null (= not recording).
fn sanitize_rec(v: Option<&JsonValue>) -> JsonValue {
    let Some(o) = v.and_then(|x| x.as_object()) else {
        return JsonValue::Null;
    };
    let tracks: Vec<String> = o
        .get("tracks")
        .and_then(|x| x.as_array())
        .map(|a| {
            a.iter()
                .filter_map(|x| x.as_str())
                .filter(|x| !x.is_empty())
                .take(PRESENCE_REC_MAX)
                .map(|x| x.chars().take(64).collect())
                .collect()
        })
        .unwrap_or_default();
    let Some(t0) = o.get("t0").and_then(|x| x.as_f64()).filter(|x| x.is_finite()) else {
        return JsonValue::Null;
    };
    if tracks.is_empty() {
        return JsonValue::Null;
    }
    json!({ "t0": t0.clamp(-1e7, 1e7), "tracks": tracks })
}

/// Bound a beacon's `fx` field to the known keys with their expected types
/// (`track`/`item` GUID strings, `take`/`fx` integers, `float` bool). Anything
/// else, or a missing track, collapses to Null (= no FX window).
/// Largest cursor message accepted (a drag preview lists up to
/// `CURSOR_DRAG_MAX` item GUIDs).
const CURSOR_MAX_BYTES: usize = 4096;
const CURSOR_DRAG_MAX: usize = 16;

/// The glyph a cursor shows (`"k"`: "trim_l", "razor", ...; "" the plain
/// pointer): a short lowercase key, anything else is dropped. Receivers show
/// keys they don't know as the pointer.
fn sanitize_cursor_tool(v: Option<&JsonValue>) -> JsonValue {
    let k = v.and_then(|x| x.as_str()).unwrap_or("");
    let ok = k.len() <= 16 && k.bytes().all(|b| b.is_ascii_lowercase() || b == b'_');
    json!(if ok { k } else { "" })
}

/// An item drag in progress: `{"dt": seconds moved, "dtr": tracks moved,
/// "items": [item GUIDs], "copy": the drag copies them}` (null when not
/// dragging).
fn sanitize_cursor_drag(v: Option<&JsonValue>) -> JsonValue {
    let Some(o) = v.and_then(|x| x.as_object()) else {
        return JsonValue::Null;
    };
    let items: Vec<String> = o
        .get("items")
        .and_then(|x| x.as_array())
        .map(|a| {
            a.iter()
                .filter_map(|x| x.as_str())
                .filter(|x| !x.is_empty())
                .take(CURSOR_DRAG_MAX)
                .map(|x| x.chars().take(64).collect())
                .collect()
        })
        .unwrap_or_default();
    if items.is_empty() {
        return JsonValue::Null;
    }
    let dt = o.get("dt").and_then(|x| x.as_f64()).filter(|x| x.is_finite()).unwrap_or(0.0);
    let dtr = o.get("dtr").and_then(|x| x.as_i64()).unwrap_or(0).clamp(-1000, 1000);
    let copy = o.get("copy").and_then(|x| x.as_bool()).unwrap_or(false);
    json!({ "dt": dt, "dtr": dtr, "items": items, "copy": copy })
}

/// Most items one edge/fade/volume preview carries, and most razor areas.
const CURSOR_TRIM_MAX: usize = 8;
const CURSOR_RAZOR_MAX: usize = 16;

/// An item handle being dragged (an edge, a fade, a crossfade, the volume
/// line): `{"kind": the glyph it started on, "items": [{"g": item GUID, then
/// whatever of "p" position, "l" length, "fi"/"fo" fade lengths, "ci"/"co"
/// fade curvatures, "v" volume, "r" playrate differs from before the drag}]}`
/// (null when not dragging one). Values are where the item would end up.
fn sanitize_cursor_trim(v: Option<&JsonValue>) -> JsonValue {
    let Some(o) = v.and_then(|x| x.as_object()) else {
        return JsonValue::Null;
    };
    let items: Vec<JsonValue> = o
        .get("items")
        .and_then(|x| x.as_array())
        .map(|a| {
            a.iter()
                .filter_map(|x| x.as_object())
                .filter_map(|it| {
                    let g = it.get("g").and_then(|x| x.as_str()).filter(|x| !x.is_empty())?;
                    let mut out = serde_json::Map::new();
                    out.insert("g".into(), json!(g.chars().take(64).collect::<String>()));
                    for (k, lo, hi) in [
                        ("p", -1e7, 1e7),
                        ("l", 0.0, 1e7),
                        ("fi", 0.0, 1e7),
                        ("fo", 0.0, 1e7),
                        ("ci", -1.0, 1.0),
                        ("co", -1.0, 1.0),
                        ("v", 0.0, 1e3),
                        ("r", 1e-3, 1e3),
                    ] {
                        if let Some(n) = it.get(k).and_then(|x| x.as_f64()).filter(|x| x.is_finite()) {
                            out.insert(k.into(), json!(n.clamp(lo, hi)));
                        }
                    }
                    Some(JsonValue::Object(out))
                })
                .take(CURSOR_TRIM_MAX)
                .collect()
        })
        .unwrap_or_default();
    if items.is_empty() {
        return JsonValue::Null;
    }
    json!({ "kind": sanitize_cursor_tool(o.get("kind")), "items": items })
}

/// A razor edit being drawn or dragged: `{"kind": "razor"|"razor_move"|
/// "razor_copy", "areas": [[start, end, track GUID]]}` (null when not
/// dragging one).
fn sanitize_cursor_razor(v: Option<&JsonValue>) -> JsonValue {
    let Some(o) = v.and_then(|x| x.as_object()) else {
        return JsonValue::Null;
    };
    let areas: Vec<JsonValue> = o
        .get("areas")
        .and_then(|x| x.as_array())
        .map(|a| {
            a.iter()
                .filter_map(|x| x.as_array())
                .filter_map(|r| {
                    let t0 = r.first()?.as_f64().filter(|x| x.is_finite())?;
                    let t1 = r.get(1)?.as_f64().filter(|x| x.is_finite())?;
                    let g = r.get(2)?.as_str().filter(|x| !x.is_empty())?;
                    (t1 > t0).then(|| json!([t0.clamp(-1e7, 1e7), t1.clamp(-1e7, 1e7), g.chars().take(64).collect::<String>()]))
                })
                .take(CURSOR_RAZOR_MAX)
                .collect()
        })
        .unwrap_or_default();
    if areas.is_empty() {
        return JsonValue::Null;
    }
    json!({ "kind": sanitize_cursor_tool(o.get("kind")), "areas": areas })
}

/// Largest live-values message accepted, and how many tracks one may carry.
const LIVE_MAX_BYTES: usize = 8192;
const LIVE_TRACKS_MAX: usize = 64;

/// Keep only well-formed live values: per track any of `vol` (0..1e6), `pan`
/// and `width` (-1..1), or `end`; one FX parameter `{"g","fx","p","v"}` with
/// `v` in 0..1. Returns `{}` when nothing is left.
fn sanitize_live(v: &JsonValue) -> JsonValue {
    let num = |o: &serde_json::Map<String, JsonValue>, k: &str, lo: f64, hi: f64| {
        o.get(k).and_then(|x| x.as_f64()).filter(|x| x.is_finite()).map(|x| x.clamp(lo, hi))
    };
    let mut out = serde_json::Map::new();
    if let Some(tracks) = v.get("tracks").and_then(|x| x.as_object()) {
        let mut t = serde_json::Map::new();
        for (guid, vals) in tracks.iter().take(LIVE_TRACKS_MAX) {
            let Some(o) = vals.as_object() else { continue };
            if guid.is_empty() || guid.len() > 64 {
                continue;
            }
            let mut e = serde_json::Map::new();
            if o.get("end").and_then(|x| x.as_bool()) == Some(true) {
                e.insert("end".into(), json!(true));
            } else {
                if let Some(x) = num(o, "vol", 0.0, 1e6) {
                    e.insert("vol".into(), json!(x));
                }
                if let Some(x) = num(o, "pan", -1.0, 1.0) {
                    e.insert("pan".into(), json!(x));
                }
                if let Some(x) = num(o, "width", -1.0, 1.0) {
                    e.insert("width".into(), json!(x));
                }
            }
            if !e.is_empty() {
                t.insert(guid.clone(), JsonValue::Object(e));
            }
        }
        if !t.is_empty() {
            out.insert("tracks".into(), JsonValue::Object(t));
        }
    }
    if let Some(o) = v.get("fx").and_then(|x| x.as_object()) {
        let g = o.get("g").and_then(|x| x.as_str()).unwrap_or("");
        let idx = |k: &str| o.get(k).and_then(|x| x.as_i64()).filter(|x| (0..1_000_000).contains(x));
        if let (false, true, Some(fx), Some(p), Some(val)) =
            (g.is_empty(), g.len() <= 64, idx("fx"), idx("p"), num(o, "v", 0.0, 1.0))
        {
            out.insert("fx".into(), json!({ "g": g, "fx": fx, "p": p, "v": val }));
        }
    }
    JsonValue::Object(out)
}

fn sanitize_fx(v: Option<&JsonValue>) -> JsonValue {
    let Some(o) = v.and_then(|x| x.as_object()) else {
        return JsonValue::Null;
    };
    let s = |k: &str| -> Option<String> {
        o.get(k)
            .and_then(|x| x.as_str())
            .filter(|x| !x.is_empty())
            .map(|x| x.chars().take(64).collect())
    };
    let Some(track) = s("track") else {
        return JsonValue::Null;
    };
    let n = |k: &str| o.get(k).and_then(|x| x.as_i64()).unwrap_or(0).clamp(0, i32::MAX as i64);
    let mut out = json!({
        "track": track,
        "fx": n("fx"),
        "float": o.get("float").and_then(|x| x.as_bool()).unwrap_or(false),
    });
    if let Some(item) = s("item") {
        out["item"] = json!(item);
        out["take"] = json!(n("take"));
    }
    out
}

/// Last time the extension's main-thread tick fed us presence. The network
/// thread keeps beaconing while REAPER's main thread is stuck, so the gap
/// between "beacons still flowing" and "presence feed silent" is exactly the
/// "REAPER isn't responding" signal peers show in their rosters.
static PRESENCE_TOUCH: Mutex<Option<Instant>> = Mutex::new(None);

/// The main thread waits for an answer to a question of our own.
static ASKING: AtomicBool = AtomicBool::new(false);

/// See [`reamesh_set_asking`]. The silence so far is over as well: the next
/// presence comes with the next tick, and a beacon may go out before it.
pub fn set_asking(asking: bool) {
    if !asking && let Some(touch) = &mut *PRESENCE_TOUCH.lock().unwrap() {
        *touch = Instant::now();
    }
    ASKING.store(asking, Ordering::Relaxed);
}

/// Whether the extension's main-thread presence feed has gone quiet (see
/// `MAIN_THREAD_STALE`). `false` until the first tick ever lands: an extension
/// that hasn't started feeding presence isn't frozen, just early.
fn main_thread_stale() -> bool {
    !ASKING.load(Ordering::Relaxed)
        && PRESENCE_TOUCH
            .lock()
            .unwrap()
            .is_some_and(|t| t.elapsed() > MAIN_THREAD_STALE)
}

pub fn set_focus(guid: &str) {
    LIVE.lock().unwrap().focus = guid.chars().take(64).collect();
}

/// Replace the live presence from a JSON blob the extension composes each tick:
/// `{"focus","play"}`. Any missing field resets to its empty/zero default.
pub fn set_presence(json: &str) {
    // Touch even on unparseable input: any call proves the main thread ticks.
    *PRESENCE_TOUCH.lock().unwrap() = Some(Instant::now());
    let Ok(v) = serde_json::from_str::<JsonValue>(json) else {
        return;
    };
    let mut p = LIVE.lock().unwrap();
    p.focus = v
        .get("focus")
        .and_then(|x| x.as_str())
        .unwrap_or("")
        .chars()
        .take(64)
        .collect();
    p.play = v.get("play").and_then(|x| x.as_f64()).unwrap_or(0.0);
    p.v0 = v.get("v0").and_then(|x| x.as_f64()).unwrap_or(0.0);
    p.v1 = v.get("v1").and_then(|x| x.as_f64()).unwrap_or(0.0);
    p.playing = v.get("playing").and_then(|x| x.as_bool()).unwrap_or(false);
    p.follow = v
        .get("follow")
        .and_then(|x| x.as_str())
        .unwrap_or("")
        .chars()
        .take(128)
        .collect();
    p.sel = sanitize_sel(v.get("sel"));
    p.fx = sanitize_fx(v.get("fx"));
    p.view = v.get("view").and_then(|x| x.as_bool()).unwrap_or(false);
    p.rec = sanitize_rec(v.get("rec"));
}

// ---------- persistent network identity ----------
//
// The extension registers a keypair path under the REAPER resource directory.
// Swarm starts reuse that identity so hosts can be recognized across sessions.
// Registration is optional: in-process tests need independent ephemeral peers.
// Settings can delete the stored key; the next session creates a new identity.

static IDENTITY_PATH: Mutex<Option<PathBuf>> = Mutex::new(None);
/// The path that was registered, which is the first slot's.
static IDENTITY_BASE: Mutex<Option<PathBuf>> = Mutex::new(None);
/// Held for the life of the process: the advisory lock marking our identity
/// slot as in use (see `claim_identity_slot`).
static IDENTITY_LOCK: Mutex<Option<fs::File>> = Mutex::new(None);
/// How many concurrent instances sharing one resource dir get distinct
/// identities before the last one falls back to the base path unlocked.
const IDENTITY_SLOTS: usize = 8;

/// REAPER's resource folder, as the registered identity path tells it (None
/// before registration and in the in-process tests).
pub(crate) fn identity_dir() -> Option<PathBuf> {
    IDENTITY_PATH.lock().unwrap().as_ref()?.parent().map(Path::to_path_buf)
}

pub fn set_identity_path(path: &str) {
    if path.is_empty() {
        return;
    }
    let (slot, lock) = claim_identity_slot(Path::new(path));
    *IDENTITY_LOCK.lock().unwrap() = lock;
    *IDENTITY_PATH.lock().unwrap() = Some(slot);
    *IDENTITY_BASE.lock().unwrap() = Some(path.into());
    let mut profile = PROFILE.lock().unwrap();
    if profile.0.is_empty()
        && let Some(stored) = profile_path().and_then(|p| load_profile_at(&p))
    {
        *profile = stored;
    }
}

/// The identity file the n-th concurrent instance uses: `base` itself for the
/// first, `<stem>.2<ext>`, `<stem>.3<ext>`, … for the others.
fn identity_slot_path(base: &Path, n: usize) -> PathBuf {
    if n <= 1 {
        return base.to_path_buf();
    }
    let stem = base
        .file_stem()
        .and_then(|s| s.to_str())
        .unwrap_or("reamesh-identity");
    let ext = base
        .extension()
        .and_then(|s| s.to_str())
        .map(|e| format!(".{e}"))
        .unwrap_or_default();
    base.with_file_name(format!("{stem}.{n}{ext}"))
}

/// Claim an identity slot for this process. REAPER instances sharing a
/// resource directory need distinct keypairs because libp2p cannot connect
/// a peer to itself. Each slot has a separate .lock file held for the process
/// lifetime; keeping the key file unlocked permits Windows reads.
/// The first instance uses the base path, then .2, .3, and so on. If locking
/// is unsupported or all slots are busy, fall back to the unlocked base path.
fn claim_identity_slot(base: &Path) -> (PathBuf, Option<fs::File>) {
    if let Some(parent) = base.parent() {
        let _ = fs::create_dir_all(parent);
    }
    for n in 1..=IDENTITY_SLOTS {
        let slot = identity_slot_path(base, n);
        let mut lock_name = slot
            .file_name()
            .map(|s| s.to_os_string())
            .unwrap_or_default();
        lock_name.push(".lock");
        let lock_path = slot.with_file_name(lock_name);
        let file = match fs::OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .open(&lock_path)
        {
            Ok(f) => f,
            Err(e) => {
                eprintln!(
                    "[reamesh] could not open identity lock {}: {e}; using {} unlocked",
                    lock_path.display(),
                    base.display()
                );
                return (base.to_path_buf(), None);
            }
        };
        match file.try_lock() {
            Ok(()) => {
                if n > 1 {
                    eprintln!(
                        "[reamesh] identity slot {n}: another instance holds the primary identity, using {}",
                        slot.display()
                    );
                }
                return (slot, Some(file));
            }
            Err(std::fs::TryLockError::WouldBlock) => continue,
            Err(std::fs::TryLockError::Error(e)) => {
                eprintln!(
                    "[reamesh] identity lock unsupported at {}: {e}; using {} unlocked",
                    lock_path.display(),
                    base.display()
                );
                return (base.to_path_buf(), None);
            }
        }
    }
    eprintln!(
        "[reamesh] all {IDENTITY_SLOTS} identity slots are in use; using {} unlocked",
        base.display()
    );
    (base.to_path_buf(), None)
}

/// Test-only: swarms listen on loopback and run without mDNS, so a test
/// executable never opens a LAN-facing socket. On Windows every freshly built
/// test binary (new hash, new path) would otherwise raise its own firewall
/// prompt. Loopback addresses also count as dialable for tickets while this is
/// on. The extension never sets it.
static LOOPBACK_ONLY: AtomicBool = AtomicBool::new(false);

#[doc(hidden)]
pub fn set_loopback_only(on: bool) {
    LOOPBACK_ONLY.store(on, Ordering::Relaxed);
}

fn loopback_only() -> bool {
    LOOPBACK_ONLY.load(Ordering::Relaxed)
}

/// The keypair every swarm starts with: the persisted per-install identity
/// when a path is registered (created on first use), else a fresh ephemeral
/// one (tests, or an extension that never registered a path).
fn identity_keypair() -> libp2p::identity::Keypair {
    let path = IDENTITY_PATH.lock().unwrap().clone();
    match path {
        Some(p) => load_or_create_identity_at(&p),
        None => libp2p::identity::Keypair::generate_ed25519(),
    }
}

/// This install's peer id without a session: the one its next session will have.
pub(crate) fn install_id() -> String {
    static EPHEMERAL: std::sync::LazyLock<String> =
        std::sync::LazyLock::new(|| identity_keypair().public().to_peer_id().to_string());
    if IDENTITY_PATH.lock().unwrap().is_none() {
        return EPHEMERAL.clone();
    }
    identity_keypair().public().to_peer_id().to_string()
}

/// The peer ids of all slots used on this install so far: whichever REAPER was
/// started first, they are the same user.
pub(crate) fn install_ids() -> Vec<String> {
    let base = IDENTITY_BASE.lock().unwrap().clone();
    base.map_or_else(Vec::new, |base| identities_at(&base))
}

fn identities_at(base: &Path) -> Vec<String> {
    (1..=IDENTITY_SLOTS)
        .filter_map(|n| fs::read(identity_slot_path(base, n)).ok())
        .filter_map(|bytes| libp2p::identity::Keypair::from_protobuf_encoding(&bytes).ok())
        .map(|key| key.public().to_peer_id().to_string())
        .collect()
}

/// Resolver config for `/dns/` relay addresses. hickory's system reader
/// refuses the whole config over one entry it can't parse (macOS lists an
/// iPhone hotspot's link-local server as `fe80::…%en0`), and DNS is only
/// needed for relay codes that name a host, so that must never fail a swarm
/// start. Fallback: the parsable `nameserver` lines of `/etc/resolv.conf`
/// (absent on Windows), else a public resolver. Logged once per process.
pub(crate) fn dns_config() -> (libp2p::dns::ResolverConfig, libp2p::dns::ResolverOpts) {
    use hickory_resolver::config::{NameServerConfig, ResolverConfig, ResolverOpts, QUAD9};
    static LOGGED: std::sync::Once = std::sync::Once::new();

    let err = match hickory_resolver::system_conf::read_system_conf() {
        Ok(conf) => return conf,
        Err(e) => e.to_string(),
    };
    let servers: Vec<NameServerConfig> = std::fs::read_to_string("/etc/resolv.conf")
        .unwrap_or_default()
        .lines()
        .filter_map(|l| l.trim().strip_prefix("nameserver"))
        .filter_map(|ip| ip.trim().parse::<IpAddr>().ok())
        .map(NameServerConfig::udp_and_tcp)
        .collect();
    let (cfg, via) = if servers.is_empty() {
        (ResolverConfig::udp_and_tcp(&QUAD9), "a public resolver")
    } else {
        (ResolverConfig::from_parts(None, vec![], servers), "the parsable resolv.conf servers")
    };
    LOGGED.call_once(|| {
        eprintln!("[reamesh] system DNS config unreadable ({err}); using {via}");
    });
    (cfg, ResolverOpts::default())
}

/// Load the keypair stored at `path`, or mint + persist a fresh one there.
/// Kept free of the `IDENTITY_PATH` global so it is unit-testable without
/// contaminating the in-process network tests (which must each get their own
/// ephemeral identity).
fn load_or_create_identity_at(path: &Path) -> libp2p::identity::Keypair {
    if let Ok(bytes) = fs::read(path)
        && let Ok(kp) = libp2p::identity::Keypair::from_protobuf_encoding(&bytes)
    {
        return kp;
    }
    let kp = libp2p::identity::Keypair::generate_ed25519();
    let persist = || -> std::io::Result<()> {
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent)?;
        }
        let bytes = kp
            .to_protobuf_encoding()
            .map_err(|e| std::io::Error::other(e.to_string()))?;
        fs::write(path, bytes)?;
        // The file is this install's network identity; keep it out of other
        // users' reach where the OS supports it.
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let _ = fs::set_permissions(path, fs::Permissions::from_mode(0o600));
        }
        Ok(())
    };
    if let Err(e) = persist() {
        eprintln!("[reamesh] could not persist identity to {}: {e}", path.display());
    } else {
        eprintln!("[reamesh] new persistent identity at {}", path.display());
    }
    kp
}

/// Stable fallback identity color for a peer that never told us one: a
/// saturated hue picked from the peer id, so every UI derives the same color
/// for the same person without coordination.
fn default_color(peer_id: &str) -> String {
    let h = blake3::hash(peer_id.as_bytes());
    let hue = (u16::from_le_bytes([h.as_bytes()[0], h.as_bytes()[1]]) % 360) as f64;
    hsl_to_hex(hue, 0.62, 0.58)
}

fn hsl_to_hex(h: f64, s: f64, l: f64) -> String {
    let c = (1.0 - (2.0 * l - 1.0).abs()) * s;
    let x = c * (1.0 - ((h / 60.0) % 2.0 - 1.0).abs());
    let m = l - c / 2.0;
    let (r, g, b) = match h as u32 {
        0..=59 => (c, x, 0.0),
        60..=119 => (x, c, 0.0),
        120..=179 => (0.0, c, x),
        180..=239 => (0.0, x, c),
        240..=299 => (x, 0.0, c),
        _ => (c, 0.0, x),
    };
    format!(
        "#{:02x}{:02x}{:02x}",
        ((r + m) * 255.0).round() as u8,
        ((g + m) * 255.0).round() as u8,
        ((b + m) * 255.0).round() as u8
    )
}

/// Token a peer must present to download from / propose to a session.
/// Derived from the public per-session salt and the secret passphrase, so only
/// holders of the passphrase can produce it. Empty passphrase = open session.
///
/// Uses Argon2id (memory-hard) rather than a plain hash: the salt is broadcast
/// in the clear on the lobby, so a fast hash would let a LAN eavesdropper
/// brute-force a weak passphrase offline. Both peers derive the same token from
/// the same (salt, passphrase), so the KDF must be deterministic: hence the
/// low-level `hash_password_into` with the public salt rather than a random
/// PHC salt.
fn auth_token(salt: &str, passphrase: &str) -> String {
    if passphrase.is_empty() {
        return String::new();
    }
    // Domain-separate and guarantee the salt meets Argon2's 8-byte minimum.
    let salted = format!("reamesh/v3/auth\0{salt}");
    let argon = argon2::Argon2::default();
    let mut out = [0u8; 32];
    match argon.hash_password_into(passphrase.as_bytes(), salted.as_bytes(), &mut out) {
        Ok(()) => hex_encode(&out),
        Err(e) => {
            eprintln!("[reamesh] auth_token derivation failed: {e}");
            String::new()
        }
    }
}

/// MAC carried by every presence beacon, binding it to the session token and
/// the sending peer id. Peers only list roster entries with a verifying MAC,
/// so a LAN peer that merely subscribes to the (publicly-announced) session
/// topic can neither appear in anyone's roster nor spoof another member's
/// name/color: producing a valid MAC requires the token, and using someone
/// else's MAC would require publishing as their (transport-authenticated)
/// peer id. Open sessions have an empty token: every participant derives the
/// same key, so the check degrades to "knows the ReaMesh presence protocol".
fn presence_mac(auth_token: &str, peer_id: &str) -> String {
    let key = blake3::derive_key("reamesh/v3/presence", auth_token.as_bytes());
    blake3::keyed_hash(&key, peer_id.as_bytes()).to_hex().to_string()
}

/// Proof of the session passphrase for one transfer exchange, bound to the
/// two transport-authenticated peer ids and the direction. A requester sends
/// `xfer_proof(token, PROOF_REQUEST, me, server)` instead of the token, and
/// the owner answers a manifest with `xfer_proof(token, PROOF_HOST, owner,
/// requester)`. Whoever receives a proof learns nothing usable elsewhere: it
/// only verifies between exactly those two peers in that direction, so a
/// look-alike host (or any topic member a download asks for a piece) can't
/// lift the session token out of a request, and a host that doesn't know the
/// passphrase can't produce the answer a joiner checks. Open sessions derive
/// from the empty token: the check degrades to "speaks ReaMesh".
fn xfer_proof(auth_token: &str, direction: &str, from: &PeerId, to: &PeerId) -> String {
    let key = blake3::derive_key("reamesh/v4/xfer-proof", auth_token.as_bytes());
    let mut h = blake3::Hasher::new_keyed(&key);
    h.update(direction.as_bytes());
    h.update(b"\0");
    h.update(&from.to_bytes());
    h.update(b"\0");
    h.update(&to.to_bytes());
    h.finalize().to_hex().to_string()
}

const PROOF_REQUEST: &str = "request";
const PROOF_HOST: &str = "host";
/// A file piece's answer: the serving peer knows the passphrase too, so a
/// topic member without it can't feed a download or fetch its own bytes.
const PROOF_SERVE: &str = "serve";

/// Whether a file piece from `server` carries a valid serve proof.
fn serve_proof_ok(response: &XferResponse, auth_token: &str, server: &PeerId, me: &PeerId) -> bool {
    match response {
        XferResponse::FileChunk { proof, .. } => {
            ct_eq(proof.as_bytes(), xfer_proof(auth_token, PROOF_SERVE, server, me).as_bytes())
        }
        _ => false,
    }
}

/// `req` with its `auth` set to the requester's proof for `to`.
fn prove_request(mut req: XferRequest, auth_token: &str, me: &PeerId, to: &PeerId) -> XferRequest {
    let proof = xfer_proof(auth_token, PROOF_REQUEST, me, to);
    match &mut req {
        XferRequest::Manifest { auth } | XferRequest::File { auth, .. } => *auth = proof,
        XferRequest::Announce => {}
    }
    req
}

/// Whether a manifest answer from `owner` carries a valid host proof.
fn host_proof_ok(response: &XferResponse, auth_token: &str, owner: &PeerId, me: &PeerId) -> bool {
    match response {
        XferResponse::Manifest { host_proof, .. } => {
            ct_eq(host_proof.as_bytes(), xfer_proof(auth_token, PROOF_HOST, owner, me).as_bytes())
        }
        _ => true,
    }
}

/// The status message a join fails with when the host couldn't prove the
/// passphrase; the extension maps it to a stable code.
const HOST_UNVERIFIED_MESSAGE: &str = "the host could not prove the session passphrase";

/// Symmetric key sealing this session's gossip, derived from the session
/// token. `None` for open sessions (empty token: nothing secret to derive
/// from), whose gossip stays plaintext. Deriving per message is a single
/// blake3 hash: cheap enough to skip caching and its invalidation questions.
fn gossip_key(auth_token: &str) -> Option<chacha20poly1305::Key> {
    if auth_token.is_empty() {
        return None;
    }
    Some(chacha20poly1305::Key::from(blake3::derive_key(
        "reamesh/v3/gossip",
        auth_token.as_bytes(),
    )))
}

/// Seal one tagged session-topic message (see `TAG_SEALED`). `sender` is the
/// publishing peer's id, bound as AAD: receivers open against the gossipsub
/// message's authenticated source, so a replay under any other identity fails.
/// Returns `None` only if the OS RNG fails (the message is then not sent).
fn seal_session_msg(key: &chacha20poly1305::Key, tagged: &[u8], sender: &str) -> Option<Vec<u8>> {
    use chacha20poly1305::aead::{Aead, Payload};
    use chacha20poly1305::{KeyInit, XChaCha20Poly1305, XNonce};
    let mut nonce = [0u8; SEAL_NONCE_LEN];
    if let Err(e) = getrandom::fill(&mut nonce) {
        eprintln!("[reamesh] seal: getrandom failed ({e}); message not sent");
        return None;
    }
    let ct = XChaCha20Poly1305::new(key)
        .encrypt(&XNonce::from(nonce), Payload { msg: tagged, aad: sender.as_bytes() })
        .ok()?;
    let mut out = Vec::with_capacity(1 + SEAL_NONCE_LEN + ct.len());
    out.push(TAG_SEALED);
    out.extend_from_slice(&nonce);
    out.extend_from_slice(&ct);
    Some(out)
}

/// Open a sealed session-topic message against the sender's authenticated peer
/// id. `None` on anything that doesn't verify: wrong key (no/other passphrase),
/// tampering, truncation, or a ciphertext replayed from a different peer id.
fn open_session_msg(key: &chacha20poly1305::Key, data: &[u8], sender: &str) -> Option<Vec<u8>> {
    use chacha20poly1305::aead::{Aead, Payload};
    use chacha20poly1305::{KeyInit, XChaCha20Poly1305, XNonce};
    if data.first() != Some(&TAG_SEALED) || data.len() < 1 + SEAL_NONCE_LEN + 16 {
        return None;
    }
    let nonce = XNonce::try_from(&data[1..1 + SEAL_NONCE_LEN]).ok()?;
    XChaCha20Poly1305::new(key)
        .decrypt(
            &nonce,
            Payload { msg: &data[1 + SEAL_NONCE_LEN..], aad: sender.as_bytes() },
        )
        .ok()
}

/// Wrap a tagged session message as `'Z'` + zstd (see `TAG_COMPRESSED`) when
/// it is at least `COMPRESS_MIN_BYTES` long and the wrapped form is smaller;
/// otherwise hand it back untouched (no copy, no CPU).
fn compress_session_msg(tagged: &[u8]) -> std::borrow::Cow<'_, [u8]> {
    use std::borrow::Cow;
    if tagged.len() < COMPRESS_MIN_BYTES {
        return Cow::Borrowed(tagged);
    }
    match zstd::bulk::compress(tagged, COMPRESS_LEVEL) {
        Ok(z) if z.len() + 1 < tagged.len() => {
            let mut out = Vec::with_capacity(1 + z.len());
            out.push(TAG_COMPRESSED);
            out.extend_from_slice(&z);
            Cow::Owned(out)
        }
        _ => Cow::Borrowed(tagged),
    }
}

/// Undo `compress_session_msg` on a received (already unsealed) message: a
/// non-`'Z'` message passes through as is; a `'Z'` inflates to the inner
/// tagged message, at most `limit` bytes. `None` = refuse the message: a
/// frame that doesn't declare its size (ours always do) or declares more than
/// `limit`, a corrupt or over-long stream, an empty inner message, or an inner
/// `'Z'` / `'X'` (never produced: compression happens once, before sealing).
/// The output buffer is allocated to the declared size up front and decoding
/// past it fails, so a bomb can't make it grow.
fn inflate_session_msg(data: Vec<u8>, limit: usize) -> Option<Vec<u8>> {
    if data.first() != Some(&TAG_COMPRESSED) {
        return Some(data);
    }
    let frame = &data[1..];
    let size = zstd::decompressed_size(frame)?;
    if size == 0 || size > limit as u64 {
        return None;
    }
    let inner = zstd::bulk::decompress(frame, size as usize).ok()?;
    match inner.first() {
        None | Some(&TAG_COMPRESSED) | Some(&TAG_SEALED) => None,
        Some(_) => Some(inner),
    }
}

/// Lower-case hex of a byte slice (no external dep for this one use).
fn hex_encode(bytes: &[u8]) -> String {
    let mut s = String::with_capacity(bytes.len() * 2);
    for b in bytes {
        s.push(char::from_digit((b >> 4) as u32, 16).unwrap());
        s.push(char::from_digit((b & 0xf) as u32, 16).unwrap());
    }
    s
}

/// Validate a peer-supplied session id before using it in paths or lobby entries.
/// Accept only a bounded ASCII identifier.
fn valid_session_id(id: &str) -> bool {
    !id.is_empty() && id.len() <= 64 && id.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
}

fn random_hex(n_bytes: usize) -> String {
    let mut buf = vec![0u8; n_bytes];
    if let Err(e) = getrandom::fill(&mut buf) {
        // getrandom only fails if the OS RNG is unavailable; fall back to a
        // time/address probe rather than panicking. (Salt secrecy is not the
        // security property (the passphrase is) but uniqueness still matters.)
        eprintln!("[reamesh] getrandom failed ({e}); using weak salt fallback");
        return new_session_id();
    }
    hex_encode(&buf)
}

/// Constant-time byte-slice equality. The length difference is allowed to leak
/// (token length is fixed and not secret); the contents are not compared with
/// an early-exit, so a timing side-channel can't recover the token byte by
/// byte.
fn ct_eq(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut diff = 0u8;
    for (x, y) in a.iter().zip(b.iter()) {
        diff |= x ^ y;
    }
    diff == 0
}

// ---------- join-by-ticket ----------
//
// Discovery is normally mDNS + the lobby topic, which never leaves the local
// subnet. An invite *ticket* is a `reamesh://` link that carries everything a
// client needs to reach the host directly instead: the host's peer id and
// where it listens, plus the session id/name and whether it takes a
// passphrase. Over a VPN (Tailscale etc.) or a multicast-blocking LAN, the
// link stands in for the announcement being overheard: the client dials the
// addresses, the (signed) lobby announce then arrives over that direct
// connection, and the join proceeds exactly like a discovered one: same
// manifest auth, same download, same session topic. The link is only valid
// while that hosting run lives (id and ports change on re-host), like a
// meeting link.

/// Ticket wire format, a deep link the ReaMesh app registers as its own:
///
/// `reamesh://join/<sid>?n=<name>&s=1&p=<peer>&a=<ip>,<ip>&t=<tcp>&q=<quic>`
///
/// - `n` session name, percent-encoded (absent when empty)
/// - `s` `1` when the session takes a passphrase (absent otherwise); read by
///   the ReaMesh app to ask for one before joining, not by this side
/// - `p` the host's peer id (base58)
/// - `a` the host's dialable IPs, comma-separated
/// - `t` the host's TCP port, `q` its QUIC (UDP) port; at least one
///
/// The swarm listens on `0.0.0.0` once per transport, so every interface
/// shares the same two ports: naming the IPs and the ports separately is what
/// keeps the link short (the previous base64-JSON form spelled out every
/// `/ip4/../tcp/..` multiaddr and ran to several hundred characters). It stays
/// a plain readable URL, not binary, so the ReaMesh app can parse it in the
/// webview to show the session name and passphrase flag before anything
/// touches the network.
const TICKET_PREFIX: &str = "reamesh://join/";
/// Hard cap on pasted-ticket length before any parsing.
const TICKET_MAX_LEN: usize = 8 * 1024;
/// Cap on the IPs a ticket may carry (a host has a handful of interfaces;
/// hundreds would be a dial-storm request, not an invite). Each IP expands to
/// at most two dial addresses (TCP + QUIC).
const TICKET_MAX_IPS: usize = 8;
/// How long a ticket join keeps dialing + waiting for the host's announce
/// before it fails. Longer than MANIFEST_TIMEOUT: this leg spans WAN/VPN
/// connection setup, not just one request round-trip.
const TICKET_JOIN_TIMEOUT: Duration = Duration::from_secs(30);
/// Fast-fail for a ticket whose host is unreachable: if we never even
/// established a connection to the pinned peer within this window, the host is
/// gone (stopped hosting, wrong network): fail now instead of making the user
/// stare at "contacting the host" for the full TICKET_JOIN_TIMEOUT. A reachable
/// host completes the transport handshake in well under this even over a VPN,
/// so a slow-but-alive host still gets the full window to send its announce.
const TICKET_CONNECT_TIMEOUT: Duration = Duration::from_secs(12);

/// Percent-encode everything but the RFC 3986 unreserved characters, so a
/// session name survives inside a URL query (and never contains whitespace,
/// which chat clients would wrap on).
fn percent_encode(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for &b in s.as_bytes() {
        match b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'.' | b'_' | b'~' => {
                out.push(b as char)
            }
            _ => out.push_str(&format!("%{b:02X}")),
        }
    }
    out
}

/// Percent-decode; `None` on a malformed escape or invalid UTF-8. A `+` is
/// left alone (this is a URI, not a form body), matching the app's
/// `decodeURIComponent`.
fn percent_decode(s: &str) -> Option<String> {
    let bytes = s.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'%' {
            let hex = std::str::from_utf8(bytes.get(i + 1..i + 3)?).ok()?;
            out.push(u8::from_str_radix(hex, 16).ok()?);
            i += 3;
        } else {
            out.push(bytes[i]);
            i += 1;
        }
    }
    String::from_utf8(out).ok()
}

/// Everything a "join by ticket" needs, decoded from the pasted link.
#[derive(Clone, Debug)]
struct TicketInfo {
    session_id: String,
    session_name: String,
    /// The host's peer id. The join is *pinned* to it: only an announce whose
    /// authenticated signer is this peer is accepted, so a LAN peer announcing
    /// the same session id can't hijack a ticket join.
    peer: PeerId,
    /// The host's direct addresses (may be empty when it named only relays).
    addrs: Vec<Multiaddr>,
    /// Relays the host reserves on, dialed once the direct addresses haven't
    /// answered within `RELAY_FALLBACK_AFTER`.
    relays: Vec<relay::RelayAddr>,
    /// An open session's link secret (`x=`), "" when the link has none. Used
    /// as the passphrase when the user typed none.
    secret: String,
}

impl TicketInfo {
    /// Every circuit address that reaches the host through one of its relays.
    fn circuit_addrs(&self) -> Vec<Multiaddr> {
        self.relays.iter().flat_map(|r| r.circuit_addrs()).collect()
    }
}

/// An address worth putting in a ticket: loopback and unspecified are
/// meaningless off-machine (a same-host client re-derives loopback itself, see
/// `dial_ticket`), and link-local (169.254/16, fe80::/10) can't be dialed
/// without a scope the link doesn't carry. Multicast and broadcast are never a
/// host. `parse_ticket` applies the same rule to what a ticket names, so a
/// link can't point the joiner at its own machine or a local-only service.
fn dialable_ip(ip: &IpAddr) -> bool {
    if loopback_only() && ip.is_loopback() {
        return true;
    }
    match ip {
        IpAddr::V4(v4) => {
            !v4.is_loopback()
                && !v4.is_unspecified()
                && !v4.is_link_local()
                && !v4.is_multicast()
                && !v4.is_broadcast()
        }
        IpAddr::V6(v6) => {
            if let Some(v4) = v6.to_ipv4_mapped() {
                return dialable_ip(&IpAddr::V4(v4));
            }
            !v6.is_loopback()
                && !v6.is_unspecified()
                && !v6.is_multicast()
                && (v6.segments()[0] & 0xffc0) != 0xfe80
        }
    }
}

/// What a ticket says about where the host listens, from the swarm's listen
/// addresses: the dialable IPs plus the TCP and QUIC ports (0 = that transport
/// isn't listening). Both transports listen on `0.0.0.0`, so every interface
/// reports the same port per transport; the first seen is taken.
fn ticket_endpoints(listen: &[Multiaddr]) -> (Vec<IpAddr>, u16, u16) {
    let mut ips: Vec<IpAddr> = Vec::new();
    let (mut tcp, mut quic) = (0u16, 0u16);
    for addr in listen {
        let Some(ip) = addr_ip(addr) else { continue };
        if !dialable_ip(&ip) {
            continue;
        }
        let is_quic = addr.iter().any(|p| matches!(p, Protocol::QuicV1));
        for p in addr.iter() {
            match p {
                Protocol::Tcp(port) if tcp == 0 => tcp = port,
                Protocol::Udp(port) if quic == 0 && is_quic => quic = port,
                _ => {}
            }
        }
        if !ips.contains(&ip) && ips.len() < TICKET_MAX_IPS {
            ips.push(ip);
        }
    }
    (ips, tcp, quic)
}

/// Build a ticket from its parts (see `TICKET_PREFIX` for the format).
/// `peer` is the host's peer id in its base58 display form.
fn encode_ticket(
    sid: &str,
    name: &str,
    peer: &str,
    ips: &[IpAddr],
    tcp: u16,
    quic: u16,
    extra: &TicketExtra,
) -> String {
    let mut params: Vec<String> = Vec::with_capacity(8);
    if !name.is_empty() {
        params.push(format!("n={}", percent_encode(name)));
    }
    if extra.auth {
        params.push("s=1".into());
    }
    params.push(format!("p={peer}"));
    let ips: Vec<String> = ips.iter().map(|ip| ip.to_string()).collect();
    params.push(format!("a={}", ips.join(",")));
    if tcp != 0 {
        params.push(format!("t={tcp}"));
    }
    if quic != 0 {
        params.push(format!("q={quic}"));
    }
    if !extra.secret.is_empty() {
        params.push(format!("x={}", extra.secret));
    }
    for r in extra.relays.iter().take(relay::MAX_RELAYS) {
        params.push(format!("r={}", relay::ticket_param(r)));
    }
    format!("{TICKET_PREFIX}{sid}?{}", params.join("&"))
}

/// The invite link for a checked list entry: the session's name and secret
/// from the entry, and our own record of where the relay is. No other way to
/// reach the host ends up in it.
fn relay_only_ticket(entry: &reamesh_relay_proto::sessions::SessionEntry, addr: &relay::RelayAddr) -> Option<String> {
    let info = parse_ticket(&entry.ticket)?;
    if !valid_session_id(&entry.session_id) || info.peer.to_string() != entry.owner {
        return None;
    }
    let extra = TicketExtra { auth: entry.auth, secret: info.secret, relays: vec![addr.clone()] };
    let name = limits::clip(&entry.session_name, 128);
    Some(encode_ticket(&entry.session_id, &name, &entry.owner, &[], 0, 0, &extra))
}

/// A link secret as the host mints it: 32 lowercase hex characters.
fn valid_link_secret(v: &str) -> bool {
    v.len() == 32 && v.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

fn parse_ticket(ticket: &str) -> Option<TicketInfo> {
    let t = ticket.trim();
    if t.len() > TICKET_MAX_LEN {
        return None;
    }
    // The scheme may come back capitalised from a chat client or the OS; the
    // rest is case-sensitive (peer ids are base58).
    if !t.get(..TICKET_PREFIX.len())?.eq_ignore_ascii_case(TICKET_PREFIX) {
        return None;
    }
    let rest = t.get(TICKET_PREFIX.len()..)?;
    let (sid, query) = rest.split_once('?').unwrap_or((rest, ""));
    let sid = sid.trim_end_matches('/');
    if !valid_session_id(sid) {
        return None;
    }
    let mut name = String::new();
    let mut peer: Option<PeerId> = None;
    let mut ips: Vec<IpAddr> = Vec::new();
    let (mut tcp, mut quic) = (0u16, 0u16);
    let mut relays: Vec<relay::RelayAddr> = Vec::new();
    let mut secret = String::new();
    for pair in query.split('&').filter(|p| !p.is_empty()) {
        let (k, v) = pair.split_once('=').unwrap_or((pair, ""));
        match k {
            // A garbled name is cosmetic: show nothing rather than refuse.
            "n" => name = percent_decode(v).unwrap_or_default(),
            "p" => peer = Some(v.parse().ok()?),
            "a" => {
                ips = v
                    .split(',')
                    .filter_map(|ip| ip.parse().ok())
                    .filter(dialable_ip)
                    .take(TICKET_MAX_IPS)
                    .collect()
            }
            "t" => tcp = v.parse().ok().filter(|p| *p != 0)?,
            "q" => quic = v.parse().ok().filter(|p| *p != 0)?,
            "x" => {
                if !valid_link_secret(v) {
                    return None;
                }
                secret = v.to_string();
            }
            // A relay entry that doesn't parse is skipped: the others (and
            // the direct addresses) may still reach the host.
            "r" if relays.len() < relay::MAX_RELAYS => {
                if let Some(r) = relay::from_ticket_param(v)
                    && !relays.iter().any(|o| o.peer == r.peer)
                {
                    relays.push(r);
                }
            }
            // `s` (the auth flag) is the ReaMesh app's business; anything a
            // later version adds is ignored rather than refused.
            _ => {}
        }
    }
    let peer = peer?;
    let direct = !ips.is_empty() && (tcp != 0 || quic != 0);
    if !direct && relays.is_empty() {
        return None;
    }
    if !direct {
        ips.clear();
    }
    let mut addrs = Vec::with_capacity(ips.len() * 2);
    for ip in ips {
        let base = Multiaddr::from(ip);
        if tcp != 0 {
            addrs.push(base.clone().with(Protocol::Tcp(tcp)));
        }
        if quic != 0 {
            addrs.push(base.clone().with(Protocol::Udp(quic)).with(Protocol::QuicV1));
        }
    }
    Some(TicketInfo { session_id: sid.to_string(), session_name: name, peer, addrs, relays, secret })
}

/// The first IP protocol component of a multiaddr, if any.
fn addr_ip(addr: &Multiaddr) -> Option<std::net::IpAddr> {
    addr.iter().find_map(|p| match p {
        Protocol::Ip4(ip) => Some(std::net::IpAddr::from(ip)),
        Protocol::Ip6(ip) => Some(std::net::IpAddr::from(ip)),
        _ => None,
    })
}

enum Command {
    PublishAuthoritative(Vec<u8>),
    PublishProposal(Vec<u8>),
    /// `owner`: the peer id that has to be hosting it, "" for whoever announced it.
    JoinSession { session_id: String, owner: String, passphrase: String },
    /// Join (or, with `probe_only`, just passphrase-check) a session reached
    /// through a pasted ticket instead of LAN discovery: dial the ticket's
    /// addresses, wait for the pinned owner's announce, then proceed exactly
    /// like a discovered session.
    JoinTicket { info: TicketInfo, passphrase: String, probe_only: bool },
    /// Pre-check a passphrase against the owner without joining (a lone manifest
    /// request whose accept/reject answers "is this passphrase right?").
    ProbeAuth { session_id: String, passphrase: String },
    FetchFile(String),
    Dial(Multiaddr),
    /// Dial addresses a nearby host advertised (Bluetooth, through the app)
    /// without knowing its peer id. Already filtered to our own subnets by
    /// `hint_addrs`; the task rate-limits per address. Nothing is trusted from
    /// the hint itself: a session only shows up once its signed lobby
    /// announce arrives over the resulting connection.
    Hint(Vec<Multiaddr>),
    /// Owner-side: the background hashing pass over the project finished;
    /// replace the served manifest with this hash-complete one. Hosting starts
    /// with an unhashed manifest so `host()` returns instantly (hashing a
    /// multi-GB project would otherwise freeze REAPER's main thread).
    ManifestReady(Vec<FileMeta>),
    /// Owner-side: the manifest was checked against the folder for every request
    /// up to number `look`; `saved` is when the project file was last written.
    ManifestLooked { look: u64, saved: Option<SystemTime> },
    /// Test hook: answer for the manifest at once, as hosts before 1.5 do.
    AnswerAtOnce,
    /// Owner-side: replace the manifest's session-meta blob (track count +
    /// plugin list). Computed by the extension when hosting starts and again
    /// when the served project file changes on disk.
    SetMeta(String),
    /// Share a flag marker with every session peer (one 'M' publish). The
    /// sharer's display name and color are stamped on from the live profile.
    ShareMarker { name: String, pos: f64 },
    /// Publish this peer's arrange cursor (one 'C' publish, the JSON body
    /// without the MAC, which the task stamps on).
    Cursor(JsonValue),
    Live(JsonValue),
    /// Owner-side moderation: tell `peer` to leave (one 'K' publish), and with
    /// `ban` also keep it out for BAN_DURATION (the table itself is updated
    /// synchronously by `Reamesh::moderate`; the task publishes the change).
    Moderate { peer: String, ban: bool },
    /// Test hook: stop listening to the LAN lobby (a peer that isn't on the
    /// host's network, even when the in-process test runs it on loopback).
    LeaveLobby,
    /// Test hook: publish this as a chat and notes message.
    RawTalk(String),
    Shutdown,
}

/// Owner-side session description handed to the network task.
struct Hosting {
    session_id: String,
    session_name: String,
    project_file: String,
    files: Vec<FileMeta>,
    /// Public per-session salt announced to clients, and whether a passphrase
    /// is required at all. The secret token itself lives in `Shared::auth_token`.
    salt: String,
    auth: bool,
    /// An open session's link secret when the host has a relay configured
    /// (see `SessionInfo::open_secret`), "" otherwise.
    open_secret: String,
    /// The relays this hosting run reserves on: the configured list as it
    /// was when hosting started.
    relays: Vec<relay::RelayCode>,
    /// Host-computed session meta JSON (track count + plugin list, parsed from
    /// the served .rpp by the extension) carried on the manifest so a joiner's
    /// trust dialog can say what a join loads *before* any download. "" until
    /// the extension supplies it.
    meta: String,
    /// Every path any manifest of this session has listed (`path_key`s).
    /// Only these (and media the live doc references) are served: a file in
    /// the project folder the project never used stays private, and a joiner
    /// that planned its download against an older manifest can still finish
    /// it.
    ever_listed: HashSet<String>,
    /// Asks `manifest_worker` for a look at the folder, by number.
    looks: std_mpsc::Sender<u64>,
    /// Paths served because the live doc referenced them (`path_key`s), so
    /// their further pieces skip the doc scan. Kept apart from `ever_listed`:
    /// these were named by a peer, not found by our own folder walk, and are
    /// only ever served from inside the project folder.
    doc_admitted: HashSet<String>,
}

struct NetConfig {
    role: Role,
    hosting: Option<Hosting>,
    staging_dir: Option<PathBuf>,
}

pub struct Reamesh {
    shared: Arc<Shared>,
    cmd_tx: tokio::sync::mpsc::UnboundedSender<Command>,
    runtime: Option<tokio::runtime::Runtime>,
    /// Signalled by the network task right before it exits. Drop waits on it
    /// (bounded) so the owner's session-end farewell is flushed to the wire
    /// before the runtime tear-down cancels the task mid-send.
    net_done: std_mpsc::Receiver<()>,
    local_peer_id: String,
    role: Role,
}

impl Reamesh {
    /// Start hosting a session for the project at `project_dir/project_file`.
    /// The project file and the files under `project_dir` the project uses
    /// (see `referenced_files`) are offered to joining clients; anything else
    /// in the folder stays private.
    pub fn host(
        session_name: &str,
        project_dir: &str,
        project_file: &str,
        passphrase: &str,
    ) -> anyhow::Result<Box<Self>> {
        let dir = PathBuf::from(project_dir);
        if !dir.is_dir() {
            anyhow::bail!("project directory not found: {project_dir}");
        }
        // Walk only: no hashes yet. This runs on REAPER's main thread (the
        // user just clicked "Host"), and blake3 over a multi-GB project takes
        // long enough to look like a hang. Hashes are filled in by a background
        // thread below; a client that requests the manifest before that
        // finishes simply downloads without resume-dedup/verify (empty hashes
        // are legal throughout the transfer path).
        let mut files = referenced_files(build_manifest(&dir)?, &dir, project_file, "");
        // The one hash a joiner's first look needs (does its linked copy match?)
        // shouldn't have to wait for the media: it's a small file, just saved.
        if let Some(f) = files.iter_mut().find(|f| f.path == project_file) {
            f.hash = blake3_file(&dir.join(project_file)).unwrap_or_default();
        }
        let files_for_hash = files.clone();
        let (looks, looks_rx) = std_mpsc::channel();
        let session_id = new_session_id();
        let salt = random_hex(16); // fresh CSPRNG public salt, distinct from the id
        // A session a relay can reach must have a secret: an open one gets a
        // random link secret, used exactly like a passphrase from here on.
        let relays = relay::configured_relays();
        let open_secret =
            if passphrase.is_empty() && !relays.is_empty() { random_hex(16) } else { String::new() };
        let token =
            auth_token(&salt, if open_secret.is_empty() { passphrase } else { &open_secret });
        let ticket_extra = TicketExtra {
            auth: !passphrase.is_empty(),
            secret: open_secret.clone(),
            relays: relays.iter().map(|r| r.addr.clone()).collect(),
        };
        let hosting = Hosting {
            session_id: session_id.clone(),
            session_name: session_name.to_string(),
            project_file: project_file.to_string(),
            ever_listed: files.iter().map(|f| path_key(&f.path)).collect(),
            looks,
            doc_admitted: HashSet::new(),
            files,
            salt,
            auth: !passphrase.is_empty(),
            open_secret,
            relays,
            meta: String::new(),
        };
        let status = StatusState {
            state: "hosting".into(),
            progress: 1.0,
            done_bytes: 0,
            total_bytes: 0,
            files_done: 0,
            files_total: 0,
            sources: Vec::new(),
            current_file: String::new(),
            background: false,
            commit_pending: false,
            verify_path: None,
            project_path: None,
            dir: None,
            kept_copy: None,
            session_id: Some(session_id.clone()),
            session_name: Some(session_name.to_string()),
            message: None,
            end_reason: None,
        };
        let r = Self::start(
            NetConfig {
                role: Role::Owner,
                hosting: Some(hosting),
                staging_dir: None,
            },
            status,
        )?;
        *r.shared.serve_dir.lock().unwrap() = Some(dir.clone());
        *r.shared.auth_token.lock().unwrap() = token;
        *r.shared.ticket_extra.lock().unwrap() = ticket_extra;
        *r.shared.owner_peer.lock().unwrap() = r.local_peer_id.clone();
        *r.shared.talk.lock().unwrap() =
            Some(talk_desk::host(&session_id, session_name, &r.local_peer_id));
        {
            let files = files_for_hash;
            let cmd_tx = r.cmd_tx.clone();
            let shared = Arc::downgrade(&r.shared);
            let project_file = project_file.to_string();
            std::thread::Builder::new()
                .name("reamesh-hash".into())
                .spawn(move || manifest_worker(dir, project_file, shared, files, cmd_tx, looks_rx))
                .ok();
        }
        Ok(r)
    }

    /// Start in browsing mode: listen for session announcements on the lobby.
    /// Joined sessions are downloaded into a fresh subdirectory of
    /// `staging_dir`.
    pub fn join(staging_dir: &str) -> anyhow::Result<Box<Self>> {
        Self::join_keeping(staging_dir, &[])
    }

    /// `join`, telling the staging sweep which project files are open in this
    /// REAPER: a downloaded copy that is still open is never swept, however
    /// long it has sat untouched.
    pub fn join_keeping(staging_dir: &str, open_projects: &[PathBuf]) -> anyhow::Result<Box<Self>> {
        // Sweep stale project copies off disk before another one lands. This
        // runs on REAPER's main thread, and removing gigabytes of media is not
        // something to block it on, so it goes to its own thread.
        {
            let root = PathBuf::from(staging_dir);
            let keep = open_projects.to_vec();
            std::thread::Builder::new()
                .name("reamesh-prune".into())
                .spawn(move || prune_staging(&root, &keep))
                .ok();
        }
        let status = StatusState {
            state: "browsing".into(),
            progress: 0.0,
            done_bytes: 0,
            total_bytes: 0,
            files_done: 0,
            files_total: 0,
            sources: Vec::new(),
            current_file: String::new(),
            background: false,
            commit_pending: false,
            verify_path: None,
            project_path: None,
            dir: None,
            kept_copy: None,
            session_id: None,
            session_name: None,
            message: None,
            end_reason: None,
        };
        Self::start(
            NetConfig {
                role: Role::Client,
                hosting: None,
                staging_dir: Some(PathBuf::from(staging_dir)),
            },
            status,
        )
    }

    fn start(cfg: NetConfig, status: StatusState) -> anyhow::Result<Box<Self>> {
        let role = cfg.role;
        let runtime = tokio::runtime::Builder::new_multi_thread()
            .worker_threads(2)
            .thread_name("reamesh-net")
            .enable_all()
            .build()?;

        let doc = Doc::new();
        // Root types must be registered before remote updates referencing
        // them are applied.
        for section in SECTIONS {
            doc.get_or_insert_map(section);
        }

        let shared = Arc::new(Shared {
            doc: Mutex::new(DocState {
                doc,
                last_state: StateMap::new(),
                locks: HashMap::new(),
                pending: HashMap::new(),
                unsent: false,
            }),
            inbound: Mutex::new(Vec::new()),
            dirty: AtomicBool::new(false),
            listen_addrs: Mutex::new(Vec::new()),
            sessions: Mutex::new(HashMap::new()),
            status: Mutex::new(status),
            serve_dir: Mutex::new(None),
            join_dest: Mutex::new(None),
            held_commit: Mutex::new(None),
            dest_join: AtomicBool::new(false),
            own_media: Mutex::new(HashSet::new()),
            outgoing: Mutex::new(HashMap::new()),
            fetch_progress: Mutex::new(FetchProgress::default()),
            session_peers: Mutex::new(Vec::new()),
            auth_token: Mutex::new(String::new()),
            peers_info: Mutex::new(HashMap::new()),
            peer_rtt: Mutex::new(HashMap::new()),
            owner_peer: Mutex::new(String::new()),
            reverts: AtomicUsize::new(0),
            reverts_detail: Mutex::new(VecDeque::new()),
            peer_locks: Mutex::new(HashMap::new()),
            peer_locks_at: Mutex::new(None),
            banned: Mutex::new(HashSet::new()),
            servable: Mutex::new(HashSet::new()),
            ticket_extra: Mutex::new(TicketExtra::default()),
            links: Mutex::new(HashMap::new()),
            relayed_conns: AtomicU64::new(0),
            talk: Mutex::new(None),
            talk_test: AtomicU8::new(0),
            force_revert: Mutex::new(Vec::new()),
            probe_result: Mutex::new(None),
            proposal_seq: AtomicU64::new(0),
            proposal_seqs: Mutex::new(HashMap::new()),
            ctl_seq: AtomicU64::new(0),
            session_meta: Mutex::new(String::new()),
            marker_inbox: Mutex::new(Vec::new()),
            cursor_inbox: Mutex::new(Vec::new()),
            live_inbox: Mutex::new(Vec::new()),
        });
        let (cmd_tx, cmd_rx) = tokio::sync::mpsc::unbounded_channel();
        let (init_tx, init_rx) = std_mpsc::channel();
        let (done_tx, done_rx) = std_mpsc::channel();

        {
            let shared = shared.clone();
            runtime.spawn(async move {
                let (swarm, identity) = match build_swarm(cfg.role) {
                    Ok(v) => v,
                    Err(e) => {
                        let _ = init_tx.send(Err(e.to_string()));
                        return;
                    }
                };
                let _ = init_tx.send(Ok(swarm.local_peer_id().to_string()));
                run_network(swarm, identity, cfg, shared, cmd_rx).await;
                let _ = done_tx.send(());
            });
        }

        let local_peer_id = init_rx
            .recv_timeout(Duration::from_secs(10))
            .map_err(|_| anyhow::anyhow!("network task did not start"))?
            .map_err(|e| anyhow::anyhow!("swarm init failed: {e}"))?;

        eprintln!("[reamesh] started as {role:?}, peer id {local_peer_id}");
        Ok(Box::new(Reamesh {
            shared,
            cmd_tx,
            runtime: Some(runtime),
            net_done: done_rx,
            local_peer_id,
            role,
        }))
    }

    /// Apply a locally-observed changeset. Owner: apply to the authoritative
    /// doc and broadcast. Client: record as pending and send a proposal to
    /// the owner (the doc is only ever written by authoritative updates).
    /// Non-blocking.
    pub fn push_local(&self, changeset_json: &str) {
        let parsed: JsonValue = match serde_json::from_str(changeset_json) {
            Ok(v) => v,
            Err(e) => {
                eprintln!("[reamesh] push_local: bad changeset JSON: {e}");
                return;
            }
        };
        if !SECTIONS
            .iter()
            .any(|s| parsed.get(s).and_then(|v| v.as_object()).is_some())
        {
            return;
        }

        match self.role {
            Role::Owner => {
                // The host's own item can still name a path outside the
                // project (a source the extension couldn't copy in). Every
                // guest refuses such a chunk, so it never enters the doc.
                let mut parsed = parsed;
                reject_unsafe_media_paths(&mut parsed, "local");
                let owner_id = self.local_peer_id.to_string();
                let mut ds = self.shared.doc.lock().unwrap();
                let now = Instant::now();
                // Split by the soft editing lock. The owner keeps a field only
                // if it's unlocked or already owner-held: acquiring/refreshing
                // the lock; a field a *client* holds is rejected and queued for
                // a snap-back (the lock binds the owner too, so the active
                // editor wins even against the host).
                let mut kept = JsonMap::new();
                let mut rejected: Vec<((String, String, String), String)> = Vec::new();
                for section in SECTIONS {
                    let Some(entities) = parsed.get(section).and_then(|t| t.as_object()) else {
                        continue;
                    };
                    let mut sec_out = JsonMap::new();
                    for (id, fields) in entities {
                        let Some(fields) = fields.as_object() else { continue };
                        let mut keep = Fields::new();
                        for (key, value) in fields {
                            let fk = (section.to_string(), id.clone(), key.clone());
                            match lock_holder(&mut ds.locks, &fk, now) {
                                Some(h) if h != owner_id => rejected.push((fk, h)),
                                _ => {
                                    ds.locks.insert(
                                        fk,
                                        Lock { holder: owner_id.clone(), touched: now },
                                    );
                                    keep.insert(key.clone(), value.clone());
                                }
                            }
                        }
                        if !keep.is_empty() {
                            sec_out.insert(id.clone(), JsonValue::Object(keep));
                        }
                    }
                    if !sec_out.is_empty() {
                        kept.insert(section.to_string(), JsonValue::Object(sec_out));
                    }
                }
                if !rejected.is_empty() {
                    let mut fr = self.shared.force_revert.lock().unwrap();
                    fr.extend(rejected);
                    // The owner's REAPER already moved; make drain_remote run so
                    // it snaps back even if nothing else changed.
                    self.shared.dirty.store(true, Ordering::SeqCst);
                }
                if !kept.is_empty() {
                    let kept = JsonValue::Object(kept);
                    if let Some(update) = apply_changeset_to_doc(&mut ds, &kept) {
                        // Re-baseline ONLY the fields this push wrote, so they
                        // never re-surface from drain_remote, and nothing else.
                        // The doc may also hold client proposals the network
                        // task admitted since the last drain (the extension
                        // captures before it drains on every tick); a full
                        // snapshot here folded those into last_state too, so
                        // the owner's own REAPER never applied an edit every
                        // other peer (and the doc) already had.
                        let after = snapshot(&ds.doc);
                        rebaseline_fields(&mut ds.last_state, &after, &kept);
                        drop(ds);
                        let _ = self.cmd_tx.send(Command::PublishAuthoritative(update));
                    }
                }
            }
            Role::Client => {
                let mut ds = self.shared.doc.lock().unwrap();
                let now = Instant::now();
                // Never propose an item chunk that would blank a file-backed
                // source (a progressive-join placeholder leaking out). The
                // extension already keeps placeholders out of its diff; this
                // is the second line, judged against our view of the doc.
                let mut parsed = parsed;
                {
                    let last = &ds.last_state;
                    reject_media_blanking(&mut parsed, |id| {
                        last.get(ITEMS_ROOT).and_then(|s| s.get(id)).and_then(|f| f.get("chunk")).cloned()
                    }, "local");
                }
                // A source the extension couldn't bring into the project
                // folder still names its absolute path: the owner would refuse
                // it, so it never leaves here.
                reject_unsafe_media_paths(&mut parsed, "local");
                if !SECTIONS.iter().any(|s| parsed.get(s).is_some()) {
                    return;
                }
                note_own_media(&self.shared, &ds.doc, &parsed);
                for section in SECTIONS {
                    let Some(entities) = parsed.get(section).and_then(|t| t.as_object()) else {
                        continue;
                    };
                    for (id, fields) in entities {
                        if let Some(fields) = fields.as_object() {
                            for (key, value) in fields {
                                // Normalize through the same Any round-trip the
                                // doc snapshot uses so confirmation compares hold.
                                let norm = any_to_json(&json_to_any(value));
                                ds.pending.insert(
                                    (section.into(), id.clone(), key.clone()),
                                    (norm, now, 0),
                                );
                            }
                        }
                    }
                }
                drop(ds);
                self.publish_proposal(&parsed);
            }
        }
    }

    /// Send a changeset to the owner as a proposal, wrapped in an authenticated
    /// envelope: the owner only admits proposals carrying the session token, so
    /// topic membership alone can't write to the doc.
    fn publish_proposal(&self, cs: &JsonValue) {
        let envelope = json!({
            "auth": self.shared.auth_token.lock().unwrap().clone(),
            "cs": cs,
            "seq": self.next_proposal_seq(),
        });
        let _ = self
            .cmd_tx
            .send(Command::PublishProposal(envelope.to_string().into_bytes()));
    }

    /// Per-proposal sequence number: strictly increasing within this process
    /// and anchored to wall-clock microseconds so it keeps increasing across a
    /// rejoin. The owner refuses anything not newer than the last it admitted
    /// from us, which is what stops a topic member from replaying a captured
    /// proposal once gossipsub's duplicate cache has forgotten it (the
    /// envelope, sealed or not, is otherwise byte-for-byte replayable).
    fn next_proposal_seq(&self) -> u64 {
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_micros() as u64)
            .unwrap_or(0);
        let prev = self.shared.proposal_seq.load(Ordering::Relaxed);
        let next = now.max(prev + 1);
        self.shared.proposal_seq.store(next, Ordering::Relaxed);
        next
    }

    /// Merge authoritative updates received since the last call into the doc
    /// and return the net effect as a JSON array of changesets ("[]" when
    /// nothing changed). On clients this also reconciles in-flight proposals:
    /// confirmed ones are dropped silently, rejected ones come back as a
    /// revert to the owner's value.
    pub fn drain_remote(&self) -> String {
        let updates: Vec<Vec<u8>> = std::mem::take(&mut *self.shared.inbound.lock().unwrap());
        let dirty = self.shared.dirty.swap(false, Ordering::SeqCst);
        let mut ds = self.shared.doc.lock().unwrap();
        if updates.is_empty() && !dirty && ds.pending.is_empty() {
            return "[]".to_string();
        }
        {
            let mut txn = ds.doc.transact_mut();
            for bytes in &updates {
                match Update::decode_v1(bytes) {
                    Ok(u) => {
                        if let Err(e) = txn.apply_update(u) {
                            eprintln!("[reamesh] drain_remote: apply_update failed: {e}");
                        }
                    }
                    Err(e) => eprintln!("[reamesh] drain_remote: undecodable update: {e}"),
                }
            }
        }
        let new_state = snapshot(&ds.doc);
        let mut diff = diff_states(&ds.last_state, &new_state);
        let now = Instant::now();
        let own_id = self.local_peer_id.to_string();

        // Helpers: add/remove one field from the diff being returned to REAPER.
        // `diff` is the changeset object {section -> {id -> {field -> value}}}.
        type Diff = JsonMap<String, JsonValue>;
        let put = |diff: &mut Diff, section: &str, id: &str, field: &str, v: JsonValue| {
            diff.entry(section.to_string())
                .or_insert_with(|| JsonValue::Object(JsonMap::new()))
                .as_object_mut()
                .unwrap()
                .entry(id.to_string())
                .or_insert_with(|| JsonValue::Object(JsonMap::new()))
                .as_object_mut()
                .unwrap()
                .insert(field.to_string(), v);
        };
        let drop_field = |diff: &mut Diff, section: &str, id: &str, field: &str| {
            if let Some(m) = diff
                .get_mut(section)
                .and_then(|s| s.get_mut(id))
                .and_then(|v| v.as_object_mut())
            {
                m.remove(field);
            }
        };
        let count_revert = |section: &str, id: &str, holder: &str| {
            self.shared.reverts.fetch_add(1, Ordering::Relaxed);
            let mut d = self.shared.reverts_detail.lock().unwrap();
            d.push_back((section.to_string(), id.to_string(), holder.to_string()));
            while d.len() > 32 {
                d.pop_front();
            }
        };

        // Owner: snap back the owner's own edits that a client's lock rejected
        // (push_local queued them in force_revert). Re-emit the authoritative
        // (holder's) value so the owner's REAPER reverts, and surface it like a
        // client revert so the owner is told who is editing that field: the
        // lock binds the host too.
        if self.role == Role::Owner {
            let queued =
                std::mem::take(&mut *self.shared.force_revert.lock().unwrap());
            for ((section, id, field), holder) in queued {
                if let Some(dv) = new_state
                    .get(&section)
                    .and_then(|s| s.get(&id))
                    .and_then(|f| f.get(&field))
                    .cloned()
                {
                    count_revert(&section, &id, &holder);
                    put(&mut diff, &section, &id, &field, dv);
                }
            }
        }

        // Client-side proposal reconciliation (pending is always empty on the
        // owner). A field someone else now holds is snapped back at once (the
        // owner's lock broadcast names the holder); an unexplained miss falls
        // back to the proposal timeout.
        let locks = self.shared.peer_locks.lock().unwrap();
        let locks_at = *self.shared.peer_locks_at.lock().unwrap();
        let pending = &mut ds.pending;
        let mut resend = JsonMap::new();
        let mut lost = false;
        pending.retain(|(section, id, field), (proposed, when, retries)| {
            let doc_val = new_state
                .get(section)
                .and_then(|s| s.get(id))
                .and_then(|f| f.get(field));
            if doc_val == Some(proposed) {
                // Confirmed by the owner; suppress the no-op echo.
                drop_field(&mut diff, section, id, field);
                return false;
            }
            let holder = locks.get(&(section.clone(), id.clone(), field.clone()));
            // Only a lock table that arrived AFTER this edit can say the edit
            // lost the field. An older table is about a world before the edit
            // existed, and the holder it names may have lapsed since, which is
            // exactly when someone else legitimately takes over. Judging by it
            // snaps the edit back and then re-applies it a moment later when
            // the owner admits it. The owner re-broadcasts the table every tick
            // while any lock is live, so a genuine rejection still arrives fast.
            let fresh = locks_at.is_some_and(|t| t > *when);
            let held_by_other = fresh && holder.is_some_and(|h| *h != own_id);
            if held_by_other || now.duration_since(*when) > PROPOSAL_TIMEOUT {
                // Lost the field: snap REAPER back to the authoritative value
                // and record who holds it (when known) so the UI can name them.
                if let Some(dv) = doc_val {
                    let who = holder.filter(|h| **h != own_id).cloned().unwrap_or_default();
                    count_revert(section, id, &who);
                    put(&mut diff, section, id, field, dv.clone());
                } else if !held_by_other && *retries < 2 {
                    // Nothing in the doc to snap back to: the proposal itself
                    // was lost on the way (a gossip drop, a mesh the owner had
                    // not joined yet), not refused. Re-send it rather than
                    // quietly keeping an entity no other peer will ever see.
                    *retries += 1;
                    *when = now;
                    put(&mut resend, section, id, field, proposed.clone());
                    return true;
                } else {
                    lost = true;
                }
                false
            } else {
                // Still in flight (held by us, or no word yet): keep optimistic.
                drop_field(&mut diff, section, id, field);
                true
            }
        });
        drop(locks);
        ds.unsent |= lost;
        if !resend.is_empty() {
            self.publish_proposal(&JsonValue::Object(resend));
        }
        // Whoever is behind a deletion taken back or refused, the entity is gone
        // in REAPER. The doc still has its fields, so they aren't in the
        // difference, and without them nothing could bring it back.
        for (section, entities) in diff.iter_mut() {
            let Some(entities) = entities.as_object_mut() else { continue };
            for (id, fields) in entities.iter_mut() {
                let Some(fields) = fields.as_object_mut() else { continue };
                if fields.get("present") != Some(&JsonValue::Bool(true)) {
                    continue;
                }
                for (key, value) in new_state.get(section).and_then(|s| s.get(id)).into_iter().flatten() {
                    let own = (section.clone(), id.clone(), key.clone());
                    if !fields.contains_key(key) && !ds.pending.contains_key(&own) {
                        fields.insert(key.clone(), value.clone());
                    }
                }
            }
        }
        // Drop empty entities, then empty sections.
        for (_, section) in diff.iter_mut() {
            if let Some(s) = section.as_object_mut() {
                s.retain(|_, v| v.as_object().is_none_or(|m| !m.is_empty()));
            }
        }
        diff.retain(|_, s| s.as_object().is_none_or(|m| !m.is_empty()));

        ds.last_state = new_state;
        if diff.is_empty() {
            "[]".to_string()
        } else {
            json!([diff]).to_string()
        }
    }

    /// Sessions currently announced on the LAN lobby, as a JSON array.
    pub fn sessions_json(&self) -> String {
        let mut sessions = self.shared.sessions.lock().unwrap();
        let now = Instant::now();
        sessions.retain(|_, s| now.duration_since(s.last_seen) < SESSION_STALE);
        let mut list: Vec<&SessionInfo> = sessions.values().collect();
        list.sort_by(|a, b| a.session_id.cmp(&b.session_id));
        let arr: Vec<JsonValue> = list
            .iter()
            .map(|s| {
                json!({
                    "session_id": s.session_id,
                    "session_name": s.session_name,
                    "project_file": s.project_file,
                    "owner": s.owner,
                    // Self-reported by the host: a label, not an identity.
                    "owner_name": s.owner_name,
                    "owner_color": s.owner_color,
                    "auth": s.auth,
                    "files": s.files,
                    "bytes": s.bytes,
                    "contested": s.contested,
                    "proto": s.proto,
                    "version": s.version,
                    "direct": s.direct,
                })
            })
            .collect();
        json!(arr).to_string()
    }

    /// Have the next join go into `dest`, a linked copy of the project, instead
    /// of a staging folder (empty = staging, as usual). See `check_dest` for what
    /// the core asks of that folder and `commit_dest` for how it changes.
    pub fn set_join_dest(&self, dest: &str, overwrite: bool) {
        *self.shared.join_dest.lock().unwrap() =
            (!dest.is_empty()).then(|| JoinDest { dir: PathBuf::from(dest), overwrite });
    }

    /// Put a finished download into its linked folder, which until now is
    /// untouched: the caller has checked the project's plugins and that REAPER
    /// holds no unsaved edits to it, and opens the project right after. Runs on
    /// the caller's thread so that nothing can come between those steps. False
    /// when there is nothing to commit or it was refused, which the status reports
    /// as `failed`.
    pub fn commit_join(&self) -> bool {
        commit_held(&self.shared)
    }

    /// The session is over and the copy on disk holds what it ended with: the
    /// folder's link now names that state as the one it last agreed on, so a
    /// later change in the file can be told from the session's.
    pub fn note_local_project(&self) {
        if self.role != Role::Client {
            return;
        }
        {
            // Edits only this copy has: the link keeps the older state, and the next
            // join sees that the file isn't the session's.
            let ds = self.shared.doc.lock().unwrap();
            if ds.unsent || !ds.pending.is_empty() {
                return;
            }
        }
        let Some(dir) = self.shared.serve_dir.lock().unwrap().clone() else { return };
        let Some(mut link) = read_link(&dir) else { return };
        let Some(rel) = safe_relative_path(&link.project_file) else { return };
        match blake3_file(&dir.join(rel)) {
            Ok(hash) => {
                link.hash = hash;
                if let Err(e) = write_link(&dir, &link) {
                    eprintln!("[reamesh] couldn't update {LINK_FILE}: {e}");
                }
            }
            Err(e) => eprintln!("[reamesh] couldn't read {}: {e}", link.project_file),
        }
    }

    /// Join an announced session (client only): subscribe to its topic and
    /// download the project files. Progress is reported via `status_json`.
    pub fn join_session(&self, session_id: &str, passphrase: &str) -> bool {
        self.join_session_of(session_id, "", passphrase)
    }

    /// `join_session`, but only while `owner` (a peer id; "" for anyone) is the one
    /// hosting it: a session id is public, so any peer can announce it.
    pub fn join_session_of(&self, session_id: &str, owner: &str, passphrase: &str) -> bool {
        if self.role != Role::Client {
            return false;
        }
        let known = self
            .shared
            .sessions
            .lock()
            .unwrap()
            .get(session_id)
            .is_some_and(|s| owner.is_empty() || s.owner == owner);
        if !known {
            return false;
        }
        self.cmd_tx
            .send(Command::JoinSession {
                session_id: session_id.to_string(),
                owner: owner.to_string(),
                passphrase: passphrase.to_string(),
            })
            .is_ok()
    }

    /// Invite ticket for the session this peer is hosting: a `reamesh://` link
    /// carrying the host's peer id + dialable IPs/ports and the session id/
    /// name/auth flag, so a peer that can't overhear the LAN announcement
    /// (VPN, multicast-blocked network) can still reach it. Empty until at
    /// least one dialable listen address is known, and always empty on clients.
    pub fn session_ticket(&self) -> String {
        if self.role != Role::Owner {
            return String::new();
        }
        let (sid, name) = {
            let st = self.shared.status.lock().unwrap();
            (st.session_id.clone(), st.session_name.clone())
        };
        let (Some(sid), Some(name)) = (sid, name) else {
            return String::new();
        };
        let (ips, tcp, quic) = ticket_endpoints(&self.shared.listen_addrs.lock().unwrap());
        if ips.is_empty() || (tcp == 0 && quic == 0) {
            return String::new();
        }
        let extra = self.shared.ticket_extra.lock().unwrap().clone();
        encode_ticket(&sid, &name, &self.local_peer_id, &ips, tcp, quic, &extra)
    }

    /// Join a session through a pasted ticket (client only): dial the ticket's
    /// addresses directly, wait for the (pinned) owner's announce, then join as
    /// if it had been discovered. Returns whether the attempt was started;
    /// watch `status_json` for connecting/downloading/failed.
    pub fn join_ticket(&self, ticket: &str, passphrase: &str) -> bool {
        if self.role != Role::Client {
            return false;
        }
        let Some(info) = parse_ticket(ticket) else {
            return false;
        };
        let passphrase = if passphrase.is_empty() { info.secret.clone() } else { passphrase.to_string() };
        self.cmd_tx
            .send(Command::JoinTicket {
                info,
                passphrase,
                probe_only: false,
            })
            .is_ok()
    }

    /// Pre-check a passphrase against a ticket's host without joining (the
    /// ticket analogue of `check_passphrase`; same `probe` reporting). An
    /// unreachable host reports `ok: false` too: the caller gets a definite
    /// answer either way.
    pub fn check_ticket(&self, ticket: &str, passphrase: &str) -> bool {
        if self.role != Role::Client {
            return false;
        }
        let Some(info) = parse_ticket(ticket) else {
            return false;
        };
        *self.shared.probe_result.lock().unwrap() =
            Some((info.session_id.clone(), None, JsonValue::Null, ""));
        let passphrase = if passphrase.is_empty() { info.secret.clone() } else { passphrase.to_string() };
        self.cmd_tx
            .send(Command::JoinTicket {
                info,
                passphrase,
                probe_only: true,
            })
            .is_ok()
    }

    /// Pre-check a passphrase against the owner without joining (client only).
    /// Fires a lone manifest request; the owner's accept/reject answers "is this
    /// passphrase right?". The outcome surfaces in `status_json` under `probe`.
    /// The app calls this when the user clicks Join so a wrong passphrase shows
    /// an inline error instead of starting the whole download animation.
    pub fn check_passphrase(&self, session_id: &str, passphrase: &str) -> bool {
        if self.role != Role::Client {
            return false;
        }
        if !self.shared.sessions.lock().unwrap().contains_key(session_id) {
            return false;
        }
        // Mark the probe in flight so the app can show "checking…".
        *self.shared.probe_result.lock().unwrap() =
            Some((session_id.to_string(), None, JsonValue::Null, ""));
        self.cmd_tx
            .send(Command::ProbeAuth {
                session_id: session_id.to_string(),
                passphrase: passphrase.to_string(),
            })
            .is_ok()
    }

    /// Set the session-meta blob the manifest carries (owner only, but stored
    /// unconditionally so `session_meta_json` reads back what was set).
    pub fn set_session_meta(&self, meta: &str) {
        let clipped: String = meta.chars().take(256 * 1024).collect();
        *self.shared.session_meta.lock().unwrap() = clipped.clone();
        let _ = self.cmd_tx.send(Command::SetMeta(clipped));
    }

    /// The current session's meta blob: what this owner set, or what the
    /// owner's manifest claimed (client). "" when none is known.
    pub fn session_meta_json(&self) -> String {
        self.shared.session_meta.lock().unwrap().clone()
    }

    /// Ping a timeline spot to every session peer: `{"name","pos"}` (a
    /// "shared marker" on the wire; receivers show it as a notice). The
    /// sharer's profile name/color are stamped on by the network task. The
    /// caller shows its own copy itself (gossipsub does not loop a publish
    /// back to its sender).
    pub fn share_marker(&self, marker_json: &str) -> bool {
        let Ok(v) = serde_json::from_str::<JsonValue>(marker_json) else {
            return false;
        };
        let name: String = v
            .get("name")
            .and_then(|x| x.as_str())
            .unwrap_or("")
            .chars()
            .take(256)
            .collect();
        let pos = v.get("pos").and_then(|x| x.as_f64()).unwrap_or(0.0);
        if name.is_empty() {
            return false;
        }
        self.cmd_tx.send(Command::ShareMarker { name, pos }).is_ok()
    }

    /// The session's notes (see `reamesh_notes_poll`), "" when nothing changed
    /// since `rev`.
    pub fn notes_poll(&self, rev: u64) -> String {
        talk_desk::poll(self.talk_session().as_ref(), rev)
    }

    /// One change to the notes or the chat (see `reamesh_talk_cmd`).
    pub fn talk_cmd(&self, op_json: &str) -> bool {
        let op = serde_json::from_str(op_json).unwrap_or(JsonValue::Null);
        talk_desk::change(self.talk_session().as_ref(), op)
    }

    fn talk_session(&self) -> Option<Arc<talk_desk::Session>> {
        self.shared.talk.lock().unwrap().clone()
    }

    /// The session's messages as `[{n,id,who,name,color,ts,text}]`, what this
    /// user still has under way, and whether the host saves them (tests; the app
    /// gets its frame from the control server).
    #[doc(hidden)]
    pub fn chat_json(&self) -> String {
        self.talk_session().map_or_else(|| "{}".into(), |s| s.chat().to_string())
    }

    /// Test hook: lose every chat and notes message that arrives here.
    #[doc(hidden)]
    pub fn lose_talk(&self, on: bool) {
        self.shared.talk_test.store(if on { TALK_LOSE } else { 0 }, Ordering::Relaxed);
    }

    /// Test hook: whether a connection to this peer is open.
    #[doc(hidden)]
    pub fn linked_to(&self, peer: &str) -> bool {
        self.shared.links.lock().unwrap().keys().any(|p| p.to_string() == peer)
    }

    /// Test hook: be a build from before chat and notes.
    #[doc(hidden)]
    pub fn without_talk(&self) {
        self.shared.talk_test.store(TALK_NONE, Ordering::Relaxed);
    }

    /// Test hook: publish `body` as a chat and notes message.
    #[doc(hidden)]
    pub fn send_raw_talk(&self, body: &str) {
        let _ = self.cmd_tx.send(Command::RawTalk(body.to_string()));
    }

    /// Test hook: hand the manifest out without looking at the folder first, as
    /// hosts before 1.5 do.
    #[doc(hidden)]
    pub fn answer_at_once(&self) {
        let _ = self.cmd_tx.send(Command::AnswerAtOnce);
    }

    /// Owner-side moderation: make `peer_id` leave the session now (`ban` =
    /// false: a kick, it may rejoin at once) or keep it out for BAN_DURATION
    /// (`ban` = true). The ban lands in the process-global table immediately
    /// (so `bans_json` and file serving reflect it before the network task
    /// runs); the task publishes the 'K' notice and the updated ban table.
    /// Returns false on a client, for ourselves, or for an empty id.
    pub fn moderate(&self, peer_id: &str, ban: bool) -> bool {
        if self.role != Role::Owner || peer_id.is_empty() || peer_id == self.local_peer_id {
            return false;
        }
        if peer_id.parse::<PeerId>().is_err() {
            return false;
        }
        if ban {
            let (name, color) = self
                .shared
                .peers_info
                .lock()
                .unwrap()
                .get(peer_id)
                .map(|p| (p.name.clone(), p.color.clone()))
                .unwrap_or_default();
            BANS.lock().unwrap().insert(
                peer_id.to_string(),
                Ban {
                    name,
                    color: if color.is_empty() { default_color(peer_id) } else { color },
                    until: Instant::now() + BAN_DURATION,
                    until_unix_ms: unix_ms_now() + BAN_DURATION.as_millis() as u64,
                },
            );
            // Deliberately NOT mirrored into `shared.banned` here: the task's
            // tick detects the table change against that mirror and that is
            // what triggers the blacklist + 'B' broadcast. The owner's file
            // serving reads the global table directly, so the refusal is
            // immediate regardless.
        }
        // Gone from our roster right away, whatever it does about the notice.
        self.shared.peers_info.lock().unwrap().remove(peer_id);
        self.cmd_tx
            .send(Command::Moderate { peer: peer_id.to_string(), ban })
            .is_ok()
    }

    /// Publish the local arrange cursor: `{"t","g","fy","in","click"}`.
    pub fn send_cursor(&self, cursor_json: &str) -> bool {
        let Ok(v) = serde_json::from_str::<JsonValue>(cursor_json) else {
            return false;
        };
        let num = |k: &str| v.get(k).and_then(|x| x.as_f64()).filter(|x| x.is_finite());
        let body = json!({
            "t": num("t").unwrap_or(0.0),
            "g": v.get("g").and_then(|x| x.as_str()).unwrap_or("").chars().take(64).collect::<String>(),
            "fy": num("fy").unwrap_or(0.0).clamp(0.0, 1.0),
            "in": v.get("in").and_then(|x| x.as_bool()).unwrap_or(false),
            "click": v.get("click").and_then(|x| x.as_bool()).unwrap_or(false),
            "down": v.get("down").and_then(|x| x.as_bool()).unwrap_or(false),
            "drag": sanitize_cursor_drag(v.get("drag")),
            "trim": sanitize_cursor_trim(v.get("trim")),
            "razor": sanitize_cursor_razor(v.get("razor")),
            "k": sanitize_cursor_tool(v.get("k")),
        });
        self.cmd_tx.send(Command::Cursor(body)).is_ok()
    }

    /// Publish live gesture values (see `TAG_LIVE`). Returns whether anything
    /// was left to send after sanitizing.
    pub fn send_live(&self, live_json: &str) -> bool {
        let Ok(v) = serde_json::from_str::<JsonValue>(live_json) else {
            return false;
        };
        let body = sanitize_live(&v);
        if body.as_object().is_none_or(|o| o.is_empty()) {
            return false;
        }
        self.cmd_tx.send(Command::Live(body)).is_ok()
    }

    /// Live gesture values received since the last call, oldest first, as
    /// `[{"by","tracks","fx"}]` ("[]" when none).
    pub fn drain_live(&self) -> String {
        let drained: Vec<JsonValue> = std::mem::take(&mut *self.shared.live_inbox.lock().unwrap());
        json!(drained).to_string()
    }

    /// Cursor updates received since the last call, oldest first, as
    /// `[{"by","name","color","t","g","fy","in","click","down"}]` ("[]" when none).
    pub fn drain_cursors(&self) -> String {
        let drained: Vec<JsonValue> =
            std::mem::take(&mut *self.shared.cursor_inbox.lock().unwrap());
        json!(drained).to_string()
    }

    /// Pings (shared markers) received from peers since the last call, as a JSON array
    /// of `{"name","pos","by","color","from"}` (`from` = the sender's peer id;
    /// "[]" when none).
    pub fn drain_markers(&self) -> String {
        let drained: Vec<JsonValue> =
            std::mem::take(&mut *self.shared.marker_inbox.lock().unwrap());
        json!(drained).to_string()
    }

    /// Current session status as JSON:
    /// `{"state","progress","project_path","session_id","session_name",
    ///   "message","end_reason","reverts","reverted"}`.
    pub fn status_json(&self) -> String {
        let reverts = self.shared.reverts.load(Ordering::Relaxed);
        let reverted: Vec<JsonValue> = self
            .shared
            .reverts_detail
            .lock()
            .unwrap()
            .iter()
            .map(|(s, i, by)| json!({ "section": s, "id": i, "by": by }))
            .collect();
        let probe = match &*self.shared.probe_result.lock().unwrap() {
            // `reason` says why a probe came back false: "rejected" (wrong
            // passphrase: the only one the app may call that), "timeout",
            // "unreachable" or "gone" (the session vanished from the lobby),
            // or "version" (the host runs a build with another PROTO).
            Some((sid, ok, preview, reason)) => {
                json!({ "session_id": sid, "ok": ok, "preview": preview, "reason": reason })
            }
            None => JsonValue::Null,
        };
        let fetch = {
            let p = self.shared.fetch_progress.lock().unwrap();
            (p.done, p.total)
        };
        let sending = {
            let mut outgoing = self.shared.outgoing.lock().unwrap();
            outgoing.retain(|_, o| o.sending > 0 || o.touched.elapsed() < OUTGOING_GRACE);
            outgoing.len()
        };
        self.shared
            .status
            .lock()
            .unwrap()
            .to_json(reverts, reverted, probe, fetch, sending)
    }

    /// Full current doc state in changeset shape. For tests and debugging.
    pub fn snapshot_json(&self) -> String {
        let ds = self.shared.doc.lock().unwrap();
        let state = snapshot(&ds.doc);
        let mut out = JsonMap::new();
        for section in SECTIONS {
            let ordered: std::collections::BTreeMap<&String, &Fields> = state
                .get(section)
                .map(|s| s.iter().collect())
                .unwrap_or_default();
            out.insert(section.to_string(), json!(ordered));
        }
        JsonValue::Object(out).to_string()
    }

    /// Fetch a project-relative file from the session peers into this peer's
    /// project copy (no-op if already present or already being fetched). The
    /// file appears atomically: it exists on disk only once it is complete.
    pub fn fetch_file(&self, rel_path: &str) -> bool {
        if safe_relative_path(rel_path).is_none() {
            return false;
        }
        self.cmd_tx
            .send(Command::FetchFile(rel_path.to_string()))
            .is_ok()
    }

    pub fn local_peer_id(&self) -> &str {
        &self.local_peer_id
    }

    /// Everyone visibly in the session: self first, then the session-topic
    /// peers with an *authenticated* presence beacon, as a JSON array of
    /// `{"id","name","color",…,"age","is_self","is_owner"}`. A topic subscriber
    /// that never produced a verifying beacon (no session token) is not listed:
    /// topic membership is public knowledge, roster membership is not. A
    /// legitimate joiner appears within one beacon interval (~1s). `age` is
    /// the milliseconds since that peer's latest beacon landed here (0 for
    /// self): follow mode adds it (plus half the RTT) to the beaconed play
    /// position to estimate where the followed transport is *now*.
    pub fn peers_json(&self) -> String {
        let owner = self.shared.owner_peer.lock().unwrap().clone();
        let (my_name, my_color) = PROFILE.lock().unwrap().clone();
        let me = LIVE.lock().unwrap().clone();
        let entry = |id: &str,
                     name: &str,
                     color: &str,
                     focus: &str,
                     play: f64,
                     view: (f64, f64),
                     playing: bool,
                     follow: &str,
                     sel: &[String],
                     fx: &JsonValue,
                     frozen: bool,
                     rtt: u64,
                     age: u64,
                     is_self: bool| {
            json!({
                "id": id,
                "name": name,
                "color": if color.is_empty() { default_color(id) } else { color.to_string() },
                "focus": focus,
                "play": play,
                "v0": view.0,
                "v1": view.1,
                "playing": playing,
                "follow": follow,
                "sel": sel,
                "fx": fx,
                "frozen": frozen,
                // Smoothed round trip to this peer in whole ms (rounded up so a
                // real sub-ms LAN sample is 1, never the "unknown" 0).
                "rtt": rtt,
                "age": age,
                "is_self": is_self,
                "is_owner": id == owner,
            })
        };
        let mut arr = vec![entry(
            &self.local_peer_id,
            &my_name,
            &my_color,
            &me.focus,
            me.play,
            (me.v0, me.v1),
            me.playing,
            &me.follow,
            &me.sel,
            &me.fx,
            false, // if our own main thread were frozen, nobody would be asking
            0,     // no round trip to ourselves
            0,     // our own presence is never stale
            true,
        )];
        arr[0]["view"] = json!(me.view);
        arr[0]["rec"] = me.rec.clone();
        let mut rtts = self.shared.peer_rtt.lock().unwrap();
        rtts.retain(|_, (_, at)| at.elapsed() < RTT_STALE);
        let mut infos = self.shared.peers_info.lock().unwrap();
        let now = Instant::now();
        infos.retain(|_, p| now.duration_since(p.last_seen) < PRESENCE_STALE);
        // Everyone with a fresh authenticated beacon, directly connected or
        // not: where peers can't discover each other (multicast blocked, a
        // guest network, a ticket join), two guests are each connected only
        // to the host, and their beacons reach each other through the host's
        // gossip relay. Requiring a direct connection hid them from each
        // other. A direct member that leaves is dropped from `peers_info` by
        // the tick right away; a relayed one ages out after PRESENCE_STALE.
        // Sorted for a deterministic roster order, so the composed app state
        // doesn't "change" every tick and rows don't shuffle.
        let mut others: Vec<String> = infos
            .keys()
            .filter(|id| id.as_str() != self.local_peer_id)
            .cloned()
            .collect();
        others.sort();
        others.dedup();
        let banned = self.shared.banned.lock().unwrap();
        // How each directly connected person is reached ("relay" / "direct"
        // after a hole punch / "" for the plain LAN or VPN case).
        let links: HashMap<String, (&'static str, bool)> = self
            .shared
            .links
            .lock()
            .unwrap()
            .iter()
            .map(|(p, l)| (p.to_string(), (l.label(), l.direct == 0 && l.punch_failed)))
            .collect();
        for id in others {
            if banned.contains(&id) {
                continue;
            }
            if let Some(info) = infos.get(&id) {
                let mut e = entry(
                    &id,
                    &info.name,
                    &info.color,
                    &info.focus,
                    info.play,
                    (info.v0, info.v1),
                    info.playing,
                    &info.follow,
                    &info.sel,
                    &info.fx,
                    info.frozen,
                    rtts.get(&id).map(|(ms, _)| ms.ceil() as u64).unwrap_or(0),
                    now.duration_since(info.last_seen).as_millis() as u64,
                    false,
                );
                let (link, punch_failed) = links.get(&id).copied().unwrap_or(("", false));
                e["view"] = json!(info.view);
                e["rec"] = info.rec.clone();
                e["link"] = json!(link);
                e["relay_only"] = json!(link == "relay" && punch_failed);
                arr.push(e);
            }
        }
        json!(arr).to_string()
    }

    /// Peer ids this peer currently treats as banned (a client: the owner's
    /// last 'B' table; the owner: its tick mirror of the global table), sorted.
    /// A test hook for the ban broadcast; the app reads `bans_json` instead.
    /// Test hook: stop listening to the LAN lobby, so this peer only learns
    /// sessions the way an internet guest does (through a ticket).
    #[doc(hidden)]
    pub fn leave_lobby(&self) {
        let _ = self.cmd_tx.send(Command::LeaveLobby);
    }

    /// Relayed connections this peer has established (a test hook: proves a
    /// join really went through the relay).
    pub fn relayed_connections(&self) -> u64 {
        self.shared.relayed_conns.load(Ordering::Relaxed)
    }

    pub fn banned_peers(&self) -> Vec<String> {
        let mut v: Vec<String> = self.shared.banned.lock().unwrap().iter().cloned().collect();
        v.sort();
        v
    }

    /// Number of verified presence beacons received from `peer_id` so far
    /// (0 for an unknown peer). A test hook for the beacon cadence: the
    /// roster JSON deliberately carries no counter, since a value that moves
    /// on every beacon would churn the composed app state.
    pub fn beacon_count(&self, peer_id: &str) -> u64 {
        self.shared
            .peers_info
            .lock()
            .unwrap()
            .get(peer_id)
            .map(|p| p.beacons)
            .unwrap_or(0)
    }

    /// The live editing locks currently held by a peer *other than us*, as a
    /// JSON array of `{"section","id","field","holder","name","color"}` (name:
    /// the holder's roster name, empty until their first beacon). Read from
    /// the live lock table (`peer_locks`: what the owner broadcasts and a
    /// client last received), so it only ever lists locks still inside
    /// `LOCK_HOLD`; the owner's own held fields and a client's own held fields
    /// are filtered out (holder == us). The extension uses this purely to mark
    /// media items another peer is editing: it is a local view hint, never
    /// project state and never anything that rides back out on the wire.
    pub fn locked_entities_json(&self) -> String {
        let me = self.local_peer_id.as_str();
        // Copied out first: the two tables are never held together.
        let locks: Vec<_> = self
            .shared
            .peer_locks
            .lock()
            .unwrap()
            .iter()
            .filter(|(_, holder)| holder.as_str() != me)
            .map(|(k, holder)| (k.clone(), holder.clone()))
            .collect();
        let peers = self.shared.peers_info.lock().unwrap();
        let arr: Vec<JsonValue> = locks
            .iter()
            .map(|((section, id, field), holder)| {
                let (name, color) = peers
                    .get(holder)
                    .map(|p| (p.name.clone(), p.color.clone()))
                    .unwrap_or_default();
                json!({
                    "section": section,
                    "id": id,
                    "field": field,
                    "holder": holder,
                    "name": name,
                    "color": if color.is_empty() { default_color(holder) } else { color },
                })
            })
            .collect();
        json!(arr).to_string()
    }

    /// Number of peers currently subscribed to this session's topic.
    pub fn connected_peers(&self) -> usize {
        self.shared.session_peers.lock().unwrap().len()
    }

    pub fn listen_addrs(&self) -> Vec<String> {
        self.shared
            .listen_addrs
            .lock()
            .unwrap()
            .iter()
            .map(|a| a.to_string())
            .collect()
    }

    /// Dial a nearby host from an address hint
    /// `{"ips":["192.168.1.20"],"tcp":40123,"quic":40124}` (what the app reads
    /// off a host's Bluetooth advertisement). Only addresses in one of our own
    /// subnets are dialed; see `hint_addrs`. Returns whether anything was
    /// left to dial.
    pub fn dial_hint(&self, json: &str) -> bool {
        let addrs = hint_addrs(json, &local_subnets());
        !addrs.is_empty() && self.cmd_tx.send(Command::Hint(addrs)).is_ok()
    }

    /// Explicitly dial a peer multiaddr. Production discovery is mDNS; this
    /// exists for tests and as an escape hatch on networks without multicast.
    pub fn dial(&self, addr: &str) -> bool {
        match addr.parse::<Multiaddr>() {
            Ok(a) => self.cmd_tx.send(Command::Dial(a)).is_ok(),
            Err(_) => false,
        }
    }
}

/// How long leaving waits for the host to confirm what was just written.
const LEAVE_WAIT: Duration = Duration::from_millis(500);

impl Drop for Reamesh {
    fn drop(&mut self) {
        let talk = self.shared.talk.lock().unwrap().clone();
        let leaving = Instant::now();
        while talk.as_ref().is_some_and(|t| t.talk().waiting()) && leaving.elapsed() < LEAVE_WAIT {
            std::thread::sleep(Duration::from_millis(20));
        }
        let _ = self.cmd_tx.send(Command::Shutdown);
        // Wait (bounded) for the network task to exit on its own: tearing the
        // runtime down would cancel it at its next await, before the owner's
        // session-end farewell ever reaches the socket. Clients exit
        // immediately; owners after their ~250ms farewell flush.
        let _ = self.net_done.recv_timeout(Duration::from_secs(1));
        if let Some(rt) = self.runtime.take() {
            rt.shutdown_timeout(Duration::from_secs(2));
        }
        // The network task clears this on its way out; it may not have got there.
        drop_held_commit(&self.shared);
        // Asked again: the host may have let us in while this was on its way.
        let talk = self.shared.talk.lock().unwrap().clone();
        if let Some(t) = talk {
            talk_desk::leave(&t);
        }
    }
}

/// Read one field from the document without taking a full snapshot.
fn doc_field(doc: &Doc, section: &str, id: &str, field: &str) -> Option<JsonValue> {
    let root = doc.get_or_insert_map(section);
    let txn = doc.transact();
    match root.get(&txn, id)? {
        Out::YMap(entity) => match entity.get(&txn, field)? {
            Out::Any(any) => Some(any_to_json(&any)),
            _ => None,
        },
        _ => None,
    }
}

/// Would replacing `old_chunk` by `new_chunk` turn a file-backed media item
/// into an empty one? That is what a progressive-join placeholder (`<SOURCE
/// EMPTY>` standing in for media still downloading) looks like if it ever
/// escaped onto the wire, and there is no editing gesture in REAPER that
/// produces it: a take keeps its source until the item goes. MIDI/section/
/// empty items never had a FILE line and are unaffected. Counted per source,
/// so an item with several takes is caught when only one of them goes empty.
fn blanks_media_source(old_chunk: &str, new_chunk: &str) -> bool {
    let files = |c: &str| c.lines().filter(|l| l.trim_start().starts_with("FILE ")).count();
    let has_empty = |c: &str| c.lines().any(|l| l.trim_start().starts_with("<SOURCE EMPTY"));
    let had = files(old_chunk);
    had > 0 && has_empty(new_chunk) && files(new_chunk) < had
}

/// Strip every item `chunk` field from `changeset` that would blank a media
/// source (see `blanks_media_source`), judged against `current(id)`, the chunk
/// the item has now. Entities and sections left empty are removed too.
fn reject_media_blanking(
    changeset: &mut JsonValue,
    current: impl Fn(&str) -> Option<JsonValue>,
    who: &str,
) {
    let Some(items) = changeset.get_mut(ITEMS_ROOT).and_then(|v| v.as_object_mut()) else {
        return;
    };
    let mut dropped = Vec::new();
    for (id, fields) in items.iter_mut() {
        let Some(fields) = fields.as_object_mut() else { continue };
        let Some(new_chunk) = fields.get("chunk").and_then(|v| v.as_str()) else { continue };
        let Some(old) = current(id) else { continue };
        let Some(old_chunk) = old.as_str() else { continue };
        if blanks_media_source(old_chunk, new_chunk) {
            eprintln!("[reamesh] refused item {id} from {who}: chunk would blank its media source");
            fields.remove("chunk");
            if fields.is_empty() {
                dropped.push(id.clone());
            }
        }
    }
    for id in dropped {
        items.remove(&id);
    }
    if items.is_empty() {
        changeset.as_object_mut().map(|o| o.remove(ITEMS_ROOT));
    }
}

/// The path token of an RPP `FILE` line, `None` when `line` isn't one. REAPER
/// quotes with `"`, or with `'` / `` ` `` when the path itself holds a double
/// quote, and accepts an unquoted token too. `Some(None)` = an unterminated
/// quote (malformed: treated as unsafe by the callers).
fn rpp_file_token(line: &str) -> Option<Option<&str>> {
    let t = line.trim_start_matches([' ', '\t']);
    if !t.get(..4)?.eq_ignore_ascii_case("FILE") {
        return None;
    }
    let rest = &t[4..];
    if !rest.is_empty() && !rest.starts_with([' ', '\t']) {
        return None; // FILEX, FILE_…: some other keyword
    }
    let rest = rest.trim_matches([' ', '\t', '\r']);
    match rest.chars().next() {
        None => Some(Some("")),
        Some(q @ ('"' | '\'' | '`')) => Some(rest[1..].find(q).map(|end| &rest[1..1 + end])),
        Some(_) => Some(rest.split([' ', '\t']).next()),
    }
}

/// Whether a media path from a peer's chunk could make this machine read a
/// file outside its own project folder (or contact another host): on the
/// wire every in-project path is project-relative (the extension's
/// `relativizeChunkFiles`), so an absolute, UNC, drive-letter or URL-like
/// path, a `.`/`..`/empty component, a leading `~`, a control character or a
/// double quote (REAPER only quotes with ' or ` around such a path, and that
/// one is never relativized) all mean "not a session file". Empty = no file.
fn media_path_unsafe(path: &str) -> bool {
    if path.is_empty() {
        return false;
    }
    if path.contains(['"', ':']) || path.chars().any(char::is_control) {
        return true;
    }
    let p = path.replace('\\', "/");
    p.split('/')
        .enumerate()
        .any(|(i, c)| c.is_empty() || c == "." || c == ".." || (i == 0 && c == "~"))
}

/// Does `text` (an item chunk, or an FX chain / envelope / receive block)
/// carry a `FILE` line, at any nesting depth, whose path is unsafe (see
/// `media_path_unsafe`)? Mirrors `chunkHasUnsafeFilePath` in the extension.
fn chunk_has_unsafe_file_path(text: &str) -> bool {
    text.lines().any(|l| match rpp_file_token(l) {
        None => false,
        Some(None) => true,
        Some(Some(path)) => media_path_unsafe(path),
    })
}

/// Track fields that carry chunk text REAPER parses on apply.
const TRACK_CHUNK_FIELDS: [&str; 6] = ["fxchain", "recfx", "env", "recv", "group", "lock"];

/// Drop every part of `changeset` that names a media file by an unsafe path
/// (see `media_path_unsafe`): a whole item (an item without its chunk would
/// still be created, empty), or the offending chunk field of a track.
/// Entities and sections left empty are removed too.
fn reject_unsafe_media_paths(changeset: &mut JsonValue, who: &str) {
    if let Some(items) = changeset.get_mut(ITEMS_ROOT).and_then(|v| v.as_object_mut()) {
        items.retain(|id, fields| {
            let bad = fields
                .get("chunk")
                .and_then(|v| v.as_str())
                .is_some_and(chunk_has_unsafe_file_path);
            if bad {
                eprintln!("[reamesh] refused item {id} from {who}: media path outside the project");
            }
            !bad
        });
        if items.is_empty() {
            changeset.as_object_mut().map(|o| o.remove(ITEMS_ROOT));
        }
    }
    if let Some(tracks) = changeset.get_mut(TRACKS_ROOT).and_then(|v| v.as_object_mut()) {
        tracks.retain(|id, fields| {
            let Some(fields) = fields.as_object_mut() else { return true };
            for key in TRACK_CHUNK_FIELDS {
                if fields.get(key).and_then(|v| v.as_str()).is_some_and(chunk_has_unsafe_file_path) {
                    eprintln!("[reamesh] refused track {id}.{key} from {who}: media path outside the project");
                    fields.remove(key);
                }
            }
            !fields.is_empty()
        });
        if tracks.is_empty() {
            changeset.as_object_mut().map(|o| o.remove(TRACKS_ROOT));
        }
    }
}

fn apply_changeset_to_doc(ds: &mut DocState, changeset: &JsonValue) -> Option<Vec<u8>> {
    let roots: Vec<(&str, MapRef)> = SECTIONS
        .iter()
        .map(|s| (*s, ds.doc.get_or_insert_map(*s)))
        .collect();
    let mut txn = ds.doc.transact_mut();
    let mut changed = false;
    for (section, root) in roots {
        let Some(entities) = changeset.get(section).and_then(|v| v.as_object()) else {
            continue;
        };
        for (id, fields) in entities {
            let Some(fields) = fields.as_object() else { continue };
            let entity: MapRef = root.get_or_init(&mut txn, id.as_str());
            for (key, value) in fields {
                if entity.try_update(&mut txn, key.as_str(), json_to_any(value)) {
                    changed = true;
                }
            }
        }
    }
    changed.then(|| txn.encode_update_v1())
}

/// Copy just the fields named by `changeset` (any subset of sections) from
/// `from` into `into`, leaving every other field of `into` untouched. This is
/// how the owner re-baselines its own push: the fields it wrote are marked
/// seen, while anything else that changed in the doc meanwhile (an admitted
/// client proposal) still surfaces from the next drain_remote.
fn rebaseline_fields(into: &mut StateMap, from: &StateMap, changeset: &JsonValue) {
    for section in SECTIONS {
        let Some(entities) = changeset.get(section).and_then(|v| v.as_object()) else {
            continue;
        };
        for (id, fields) in entities {
            let Some(fields) = fields.as_object() else { continue };
            for key in fields.keys() {
                let Some(v) = from
                    .get(section)
                    .and_then(|s| s.get(id))
                    .and_then(|f| f.get(key))
                else {
                    continue;
                };
                into.entry(section.to_string())
                    .or_default()
                    .entry(id.clone())
                    .or_default()
                    .insert(key.clone(), v.clone());
            }
        }
    }
}

// ---------- session id / manifest helpers ----------

fn new_session_id() -> String {
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_nanos();
    // Mix in some address-space entropy so two hosts starting in the same
    // nanosecond (or with a skewed clock) still diverge.
    let stack_probe = &nanos as *const _ as usize;
    format!("{nanos:x}-{:x}", stack_probe & 0xffff)
}

fn skip_in_manifest(name: &str) -> bool {
    // Dotfiles also cover in-progress ".reamesh-part-*" fetch temp files.
    name.starts_with('.')
        || name.ends_with(".rpp-bak")
        || name.ends_with(".RPP-bak")
        || name.ends_with(".reapeaks")
}

/// All shareable files under `dir`, as project-relative '/'-separated paths.
///
/// Only the project folder itself has to be readable. A subfolder or entry
/// that can't be read is left out instead of failing the walk: a project
/// saved into a busy folder (the desktop, the home folder) shares it with
/// folders the user may not even be allowed to open, and none of those hold
/// anything the project uses that the project could still load.
///
/// Links are followed (a sample folder linked from another drive), except one
/// that leads back to a folder the walk came through, and only until
/// `WALK_BUDGET` entries were seen behind links: one can point at a whole drive.
fn build_manifest(dir: &Path) -> anyhow::Result<Vec<FileMeta>> {
    let mut out = Vec::new();
    // Each folder with the real locations of the links it was reached through.
    let mut stack: Vec<(PathBuf, Vec<PathBuf>)> = vec![(PathBuf::new(), Vec::new())];
    let mut link_budget = WALK_BUDGET;
    while let Some((rel, links)) = stack.pop() {
        let entries = match fs::read_dir(dir.join(&rel)) {
            Ok(rd) => rd,
            Err(e) if rel.as_os_str().is_empty() => return Err(e.into()),
            Err(_) => continue,
        };
        for entry in entries {
            let Ok(entry) = entry else { continue };
            let name = entry.file_name().to_string_lossy().into_owned();
            if skip_in_manifest(&name) {
                continue;
            }
            let rel_child = rel.join(&name);
            let Ok(mut meta) = entry.metadata() else { continue };
            let mut links = links.clone();
            if !links.is_empty() || meta.is_symlink() {
                if link_budget == 0 {
                    continue;
                }
                link_budget -= 1;
            }
            if meta.is_symlink() {
                let full = dir.join(&rel_child);
                let Ok(target) = fs::metadata(&full) else { continue };
                if target.is_dir() {
                    let (Ok(real), Ok(here)) = (fs::canonicalize(&full), fs::canonicalize(dir.join(&rel))) else {
                        continue;
                    };
                    if here.starts_with(&real) || links.contains(&real) {
                        continue; // a cycle
                    }
                    links.push(real);
                }
                meta = target;
            }
            if meta.is_dir() {
                stack.push((rel_child, links));
            } else if meta.is_file() {
                let path = rel_child
                    .components()
                    .map(|c| c.as_os_str().to_string_lossy())
                    .collect::<Vec<_>>()
                    .join("/");
                // Hash deliberately left empty: see `hash_manifest`.
                out.push(FileMeta { path, size: meta.len(), hash: String::new() });
            }
        }
    }
    out.sort_by(|a, b| a.path.cmp(&b.path));
    Ok(out)
}

/// Narrow a folder walk to the files the project actually uses: the project
/// file itself plus every file whose name appears in the project text, the
/// `.rpp` on disk and `live_text` (the live doc on a running session). The
/// text is searched with plugin state decoded too, so a sampler or
/// convolution plugin keeps the sample/impulse it loads from the project
/// folder; a referenced sub-project (`.rpp`) brings in what it uses in turn.
///
/// A file whose name is unique in the folder matches on its name alone (the
/// project may store it absolute, relative, or with Windows separators); two
/// files sharing a name match on their project-relative path. Erring towards
/// sharing a same-named file is harmless; missing one the project needs is
/// not, which is why the match is a plain case-insensitive substring search.
fn referenced_files(files: Vec<FileMeta>, dir: &Path, project_file: &str, live_text: &str) -> Vec<FileMeta> {
    use aho_corasick::{AhoCorasick, MatchKind};

    let lower = |p: &str| p.to_ascii_lowercase();
    let base_of = |p: &str| p.rsplit('/').next().unwrap_or(p).to_string();
    let mut name_count: HashMap<String, usize> = HashMap::new();
    for f in &files {
        *name_count.entry(lower(&base_of(&f.path))).or_default() += 1;
    }
    let patterns: Vec<String> = files
        .iter()
        .map(|f| {
            let base = base_of(&f.path);
            if name_count.get(&lower(&base)).copied().unwrap_or(0) > 1 { f.path.clone() } else { base }
        })
        .collect();
    let Ok(ac) = AhoCorasick::builder()
        .ascii_case_insensitive(true)
        .match_kind(MatchKind::Standard)
        .build(&patterns)
    else {
        return files; // can't search: share the walk as before rather than nothing
    };

    let mut keep: Vec<bool> = files.iter().map(|f| f.path == project_file).collect();
    let mut read_texts: HashSet<String> = HashSet::new();
    let mut texts: Vec<Vec<u8>> = vec![live_text.as_bytes().to_vec()];
    let mut to_read: Vec<String> = vec![project_file.to_string()];
    to_read.retain(|p| !p.is_empty());
    // Sub-projects nest a few levels at most; the bound only guards a cycle.
    for _ in 0..8 {
        for rel in to_read.drain(..) {
            if read_texts.insert(rel.clone())
                && let Ok(t) = fs::read(dir.join(&rel))
            {
                texts.push(t);
            }
        }
        for text in texts.drain(..) {
            let hay = expand_haystack(&without_talk_blocks(&text));
            for m in ac.find_overlapping_iter(&hay) {
                let i = m.pattern().as_usize();
                if !keep[i] {
                    keep[i] = true;
                    let path = &files[i].path;
                    if path.to_ascii_lowercase().ends_with(".rpp") && !read_texts.contains(path) {
                        to_read.push(path.clone());
                    }
                }
            }
        }
        if to_read.is_empty() {
            break;
        }
    }
    files.into_iter().zip(keep).filter_map(|(f, k)| k.then_some(f)).collect()
}

/// Project text without the ext state blocks chat and notes are kept in: what
/// people write to each other never makes the host share a file. REAPER writes
/// the section names in capitals.
fn without_talk_blocks(text: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    let mut depth = 0;
    for line in text.split_inclusive(|&b| b == b'\n') {
        let t = line.trim_ascii();
        let tag = t.split(|b| b.is_ascii_whitespace()).next().unwrap_or_default();
        if depth > 0 {
            depth += match t.first() {
                Some(b'<') => 1,
                Some(b'>') => -1,
                _ => 0,
            };
        } else if tag.eq_ignore_ascii_case(b"<REAMESHNOTES") || tag.eq_ignore_ascii_case(b"<REAMESHCHAT") {
            depth = 1;
        } else {
            out.extend_from_slice(line);
        }
    }
    out
}

/// Project text prepared for the name search in `referenced_files`: the text
/// itself with Windows separators turned into '/', followed by every run of
/// base64 lines (binary plugin state) decoded, the same way.
fn expand_haystack(text: &[u8]) -> Vec<u8> {
    let mut out: Vec<u8> = text.iter().map(|&b| if b == b'\\' { b'/' } else { b }).collect();
    let mut decoded = Vec::new();
    let (mut acc, mut bits) = (0u32, 0u32);
    for line in text.split(|&b| b == b'\n') {
        let t = line.trim_ascii();
        let is_b64 = t.len() >= 4
            && t.iter().all(|&b| b.is_ascii_alphanumeric() || b == b'+' || b == b'/' || b == b'=');
        if !is_b64 {
            if bits != 0 || decoded.last().is_some_and(|&b| b != b'\n') {
                decoded.push(b'\n');
            }
            acc = 0;
            bits = 0;
            continue;
        }
        for &c in t {
            let v = match c {
                b'A'..=b'Z' => c - b'A',
                b'a'..=b'z' => c - b'a' + 26,
                b'0'..=b'9' => c - b'0' + 52,
                b'+' => 62,
                b'/' => 63,
                _ => {
                    // Padding ends an encoded segment; the next one starts fresh.
                    acc = 0;
                    bits = 0;
                    continue;
                }
            };
            acc = (acc << 6) | v as u32;
            bits += 6;
            if bits >= 8 {
                bits -= 8;
                decoded.push((acc >> bits) as u8);
                acc &= (1 << bits) - 1;
            }
        }
    }
    out.push(b'\n');
    out.extend(decoded.into_iter().map(|b| if b == b'\\' { b'/' } else { b }));
    out
}

/// Every string field of every live (non-deleted) track and item in the doc,
/// newline-joined: what the session currently references, for
/// `referenced_files` and `doc_references`.
fn doc_text(doc: &Doc) -> String {
    let roots: Vec<MapRef> = [TRACKS_ROOT, ITEMS_ROOT].iter().map(|s| doc.get_or_insert_map(*s)).collect();
    let txn = doc.transact();
    let mut out = String::new();
    for root in roots {
        for (_, value) in root.iter(&txn) {
            let Out::YMap(entity) = value else { continue };
            if let Some(Out::Any(Any::Bool(false))) = entity.get(&txn, "present") {
                continue;
            }
            for (_, v) in entity.iter(&txn) {
                if let Out::Any(Any::String(text)) = v {
                    out.push_str(&text);
                    out.push('\n');
                }
            }
        }
    }
    out
}

/// Add the `path_key` of every safe project-relative `FILE` path in `chunk`
/// to `out`.
fn chunk_media_keys(chunk: &str, out: &mut HashSet<String>) {
    for line in chunk.lines() {
        if let Some(Some(path)) = rpp_file_token(line)
            && !path.is_empty()
            && !media_path_unsafe(path)
        {
            out.insert(path_key(path));
        }
    }
}

/// Serving check for a path no manifest has listed: whether a live item in
/// the doc names exactly this project-relative file (media added since the
/// last manifest refresh, or recorded by a guest). Exact, not the loose name
/// search `referenced_files` does for the manifest: a file this check admits
/// is one some session member deliberately put on the timeline.
fn doc_references(doc: &Doc, path: &str) -> bool {
    doc_media_keys(doc).contains(&path_key(path))
}

/// The `path_key` of every file a live item in the doc names.
fn doc_media_keys(doc: &Doc) -> HashSet<String> {
    let root = doc.get_or_insert_map(ITEMS_ROOT);
    let txn = doc.transact();
    let mut keys = HashSet::new();
    for (_, value) in root.iter(&txn) {
        let Out::YMap(entity) = value else { continue };
        if let Some(Out::Any(Any::Bool(false))) = entity.get(&txn, "present") {
            continue;
        }
        if let Some(Out::Any(Any::String(chunk))) = entity.get(&txn, "chunk") {
            chunk_media_keys(&chunk, &mut keys);
        }
    }
    keys
}

/// Remember the media an outgoing changeset brings into the session: what a linked
/// folder may serve, and what the host still has to fetch. What the doc already
/// names is left out: that came from someone else, and moving an item around must
/// not open up a file of the user's that an item merely named.
fn note_own_media(shared: &Shared, doc: &Doc, changeset: &JsonValue) {
    let Some(items) = changeset.get(ITEMS_ROOT).and_then(|v| v.as_object()) else { return };
    let mut named = HashSet::new();
    for fields in items.values() {
        if let Some(chunk) = fields.get("chunk").and_then(|v| v.as_str()) {
            chunk_media_keys(chunk, &mut named);
        }
    }
    let linked = shared.dest_join.load(Ordering::Relaxed);
    if !linked {
        // Spares an ordinary edit the walk over the doc.
        let servable = shared.servable.lock().unwrap();
        named.retain(|k| !servable.contains(k));
    }
    if named.is_empty() {
        return;
    }
    let known = doc_media_keys(doc);
    named.retain(|k| !known.contains(k));
    if linked {
        shared.own_media.lock().unwrap().extend(named.iter().cloned());
    }
    let servable = shared.servable.lock().unwrap();
    let mut outgoing = shared.outgoing.lock().unwrap();
    for key in named.into_iter().filter(|k| !servable.contains(k)) {
        outgoing.entry(key).or_insert(Outgoing { touched: Instant::now(), sending: 0 }).touched = Instant::now();
    }
}

/// A piece of a guest's file is through to the host, or its request died.
/// `complete`: the last piece, and it got there.
fn outgoing_piece_done(shared: &Shared, key: &str, complete: bool) {
    let mut outgoing = shared.outgoing.lock().unwrap();
    if complete {
        outgoing.remove(key);
    } else if let Some(o) = outgoing.get_mut(key) {
        o.sending = o.sending.saturating_sub(1);
        o.touched = Instant::now();
    }
}

/// `doc_references`, plus the item chunks this peer has proposed and not yet
/// seen confirmed: a guest's fresh recording is fetched by the owner as soon
/// as the proposal lands there, which can be before the owner's update
/// carrying it has reached the guest's own doc.
fn session_references(shared: &Shared, path: &str) -> bool {
    let ds = shared.doc.lock().unwrap();
    if doc_references(&ds.doc, path) {
        return true;
    }
    let key = path_key(path);
    let mut keys = HashSet::new();
    for ((section, _, field), (value, _, _)) in &ds.pending {
        if section == ITEMS_ROOT
            && field == "chunk"
            && let Some(chunk) = value.as_str()
        {
            chunk_media_keys(chunk, &mut keys);
        }
    }
    keys.contains(&key)
}

/// Owner-side hash cache: project-relative path -> (size, mtime, blake3) as of
/// the last time we hashed it. Never crosses the wire; it exists so a manifest
/// refresh only re-hashes the files that actually changed.
type HashCache = HashMap<String, (u64, Option<SystemTime>, String)>;

/// Fill in the blake3 hash of every manifest entry, reusing `cache` for files
/// whose size and mtime are unchanged. Runs on a background thread (never on
/// the REAPER main thread); the result replaces the served manifest via
/// `Command::ManifestReady`. A file that changed size since the walk (the user
/// is still editing) keeps an empty hash: the transfer path treats that as
/// "download unconditionally, skip resume and verify". `cancelled` is polled
/// all along, so a session that ends mid-pass (minutes, on a multi-GB
/// project) stops the pass instead of letting the thread outlive the session.
fn hash_manifest(
    dir: &Path,
    mut files: Vec<FileMeta>,
    cache: &mut HashCache,
    cancelled: &mut dyn FnMut() -> bool,
) -> Vec<FileMeta> {
    for meta in &mut files {
        meta.hash.clear();
    }
    for meta in &mut files {
        if cancelled() {
            break;
        }
        let full = dir.join(&meta.path);
        let Ok(m) = fs::metadata(&full) else { continue };
        if m.len() != meta.size {
            continue; // changed under the walk: leave it unhashed
        }
        let mtime = m.modified().ok();
        // (size, mtime) can't tell two same-length writes apart when they land
        // inside the filesystem's mtime granularity (a second on HFS+/ext3, two
        // on FAT): a stale hash there would fail every later joiner's verify
        // for the rest of the session. So the cache is only trusted for files
        // that have sat still for a couple of refresh intervals; whatever the
        // host is actively saving is simply re-hashed.
        let settled = mtime
            .and_then(|t| t.elapsed().ok())
            .is_some_and(|age| age >= 2 * MANIFEST_REFRESH);
        if settled
            && let Some((size, stamp, hash)) = cache.get(&meta.path)
            && *size == meta.size
            && *stamp == mtime
            && !hash.is_empty()
        {
            meta.hash = hash.clone();
            continue;
        }
        meta.hash = blake3_file_until(&full, cancelled).unwrap_or_default();
        cache.insert(meta.path.clone(), (meta.size, mtime, meta.hash.clone()));
    }
    files
}

/// Owner-side background worker keeping the served manifest in step with the
/// project on disk. Hosting starts with an unhashed manifest so `host()`
/// returns instantly, and the manifest was historically hashed once and then
/// frozen for the whole session, but a joiner plans its entire download
/// against it (piece offsets, per-chunk length checks, the blake3 it verifies
/// against), so any file the host rewrites mid-session: a Ctrl+S on the .rpp
/// above all: left every later join requeueing a chunk whose length no longer
/// matched until it timed out. Re-walking is cheap (one stat per file) and
/// re-hashing is limited to entries whose size or mtime moved.
///
/// A joiner that comes right after such a save would still get the old list, so
/// its request waits for a look at the folder that began after it (`looks`, see
/// `ManifestDesk`).
///
/// Exits when the network task is gone (the session ended).
fn manifest_worker(
    dir: PathBuf,
    project_file: String,
    shared: std::sync::Weak<Shared>,
    files: Vec<FileMeta>,
    cmd_tx: tokio::sync::mpsc::UnboundedSender<Command>,
    looks: std_mpsc::Receiver<u64>,
) {
    let mut cache = HashCache::new();
    let mut walked = files.clone();
    let mut keeper = ManifestKeeper {
        project: dir.join(&project_file),
        dir: dir.clone(),
        shared,
        project_file,
        cmd_tx,
        looks,
        asked: 0,
        answered: 0,
        waiting_since: None,
        // The first pass hashes everything, minutes of it in a big project:
        // until then the list goes out as it is.
        patience: Duration::ZERO,
        saved: None,
        listed: files,
    };
    keeper.saved_at();
    loop {
        let began = Instant::now();
        let look = keeper.asked;
        let hashed = hash_manifest(&dir, walked.clone(), &mut cache, &mut || keeper.poll());
        if keeper.cmd_tx.is_closed() {
            return;
        }
        keeper.publish(hashed);
        keeper.patience = MANIFEST_LOOK_PATIENCE;
        if look > keeper.answered {
            keeper.answer(look);
        }
        if !keeper.sleep(began) {
            return;
        }
        // A momentarily unreadable project folder keeps the previous walk
        // rather than publishing an empty manifest.
        if let Some(files) = keeper.walk() {
            walked = files;
        }
    }
}

/// `manifest_worker`'s side of the requests that wait for it.
struct ManifestKeeper {
    dir: PathBuf,
    shared: std::sync::Weak<Shared>,
    project: PathBuf,
    project_file: String,
    cmd_tx: tokio::sync::mpsc::UnboundedSender<Command>,
    looks: std_mpsc::Receiver<u64>,
    /// The newest look asked for, and the newest one that is done.
    asked: u64,
    answered: u64,
    waiting_since: Option<Instant>,
    patience: Duration,
    /// The project file's time stamp, and when that was first seen.
    saved: Option<(SystemTime, SystemTime)>,
    /// The list the network task has.
    listed: Vec<FileMeta>,
}

impl ManifestKeeper {
    fn note(&mut self, look: u64) {
        self.asked = self.asked.max(look);
        self.waiting_since.get_or_insert_with(Instant::now);
    }

    /// Called all along a pass; true = the session is over. A pass that has a big
    /// file to hash doesn't keep a joiner waiting for all of it.
    fn poll(&mut self) -> bool {
        while let Ok(look) = self.looks.try_recv() {
            self.note(look);
        }
        if self.waiting_since.is_some_and(|t| t.elapsed() >= self.patience) {
            if let Some(files) = self.walk() {
                self.publish(known_so_far(files, &self.listed, &self.project_file));
            }
            self.answer(self.asked);
        }
        self.cmd_tx.is_closed()
    }

    /// The files of the project as they are in the folder now, not hashed. The live
    /// doc counts as project text too: media the host added since the last save is
    /// listed for a late joiner without waiting for a Ctrl+S.
    fn walk(&self) -> Option<Vec<FileMeta>> {
        let files = build_manifest(&self.dir).ok()?;
        let live = self.shared.upgrade().map(|sh| doc_text(&sh.doc.lock().unwrap().doc)).unwrap_or_default();
        Some(referenced_files(files, &self.dir, &self.project_file, &live))
    }

    /// When the project file was last written, by this machine's clock: the folder
    /// may be on another one, whose clock is ahead.
    fn saved_at(&mut self) -> Option<SystemTime> {
        let stamp = fs::metadata(&self.project).and_then(|m| m.modified()).ok()?;
        if self.saved.is_none_or(|(s, _)| s != stamp) {
            self.saved = Some((stamp, SystemTime::now()));
        }
        self.saved.map(|(stamp, seen)| stamp.min(seen))
    }

    fn publish(&mut self, files: Vec<FileMeta>) {
        if files != self.listed {
            let _ = self.cmd_tx.send(Command::ManifestReady(files.clone()));
            self.listed = files;
        }
    }

    /// The list is as current as it gets for every request up to `look`. The
    /// project file is read once more: it is what gets saved all the time, and the
    /// pass may have caught it half written.
    fn answer(&mut self, look: u64) {
        if let Some((size, hash)) = blake3_steady(&self.project) {
            let mut files = self.listed.clone();
            if let Some(f) = files.iter_mut().find(|f| f.path == self.project_file) {
                f.size = size;
                f.hash = hash;
            }
            self.publish(files);
        }
        let saved = self.saved_at();
        let _ = self.cmd_tx.send(Command::ManifestLooked { look, saved });
        self.answered = look;
        self.waiting_since = (self.asked > look).then(Instant::now);
    }

    /// Until the next pass is due, or somebody asks for one. False = the session
    /// is over.
    fn sleep(&mut self, began: Instant) -> bool {
        if self.asked == self.answered {
            match self.looks.recv_timeout(MANIFEST_REFRESH) {
                Ok(look) => self.note(look),
                Err(std_mpsc::RecvTimeoutError::Timeout) => {}
                Err(std_mpsc::RecvTimeoutError::Disconnected) => return false,
            }
        }
        if self.asked > self.answered {
            std::thread::sleep(MANIFEST_LOOK_GAP.saturating_sub(began.elapsed()));
        }
        while let Ok(look) = self.looks.try_recv() {
            self.note(look);
        }
        !self.cmd_tx.is_closed()
    }
}

/// `files` (just walked) with the hashes known from `listed`. A file whose length is
/// another one by now has none, like one that is new. The project file never goes
/// without: it stays as listed until it can be read whole.
fn known_so_far(mut files: Vec<FileMeta>, listed: &[FileMeta], project_file: &str) -> Vec<FileMeta> {
    let known: HashMap<&str, &FileMeta> = listed.iter().map(|f| (f.path.as_str(), f)).collect();
    for f in &mut files {
        match known.get(f.path.as_str()) {
            Some(k) if k.size == f.size || f.path == project_file => *f = (*k).clone(),
            _ => f.hash.clear(),
        }
    }
    files
}

/// Size and blake3 of a file that didn't change while it was read.
fn blake3_steady(path: &Path) -> Option<(u64, String)> {
    let stamp = || fs::metadata(path).ok().map(|m| (m.len(), m.modified().ok()));
    for attempt in 0..4 {
        if attempt > 0 {
            std::thread::sleep(Duration::from_millis(100));
        }
        let before = stamp();
        let hash = blake3_file(path).ok();
        if let (Some(at), Some(hash)) = (before, hash)
            && stamp() == Some(at)
        {
            return Some((at.0, hash));
        }
    }
    None
}

/// Owner: join requests that wait for their list to be current. The network task
/// can't look at the folder itself (hashing on it would hold up everybody), so
/// `manifest_worker` does, and the answer goes out once it has.
#[derive(Default)]
struct ManifestDesk {
    held: Vec<HeldManifest>,
    asked: u64,
    looked: u64,
    /// When the project file was last written, and when the extension last named
    /// its plugins: a list and the plugins of an older file don't belong together.
    saved: Option<SystemTime>,
    named: Option<SystemTime>,
    at_once: bool,
}

struct HeldManifest {
    peer: PeerId,
    request: XferRequest,
    channel: request_response::ResponseChannel<XferResponse>,
    look: u64,
    since: Instant,
}

impl ManifestDesk {
    /// Take a request in; gives it back when it has to be answered right away.
    fn hold(
        &mut self,
        looks: &std_mpsc::Sender<u64>,
        peer: PeerId,
        request: XferRequest,
        channel: request_response::ResponseChannel<XferResponse>,
    ) -> Option<request_response::ResponseChannel<XferResponse>> {
        if self.at_once || self.held.len() >= 64 || looks.send(self.asked + 1).is_err() {
            return Some(channel);
        }
        self.asked += 1;
        self.held.push(HeldManifest { peer, request, channel, look: self.asked, since: Instant::now() });
        None
    }

    /// The requests that can be answered now.
    fn due(&mut self) -> Vec<HeldManifest> {
        let named = match (self.saved, self.named) {
            (Some(saved), Some(named)) => saved <= named,
            _ => true,
        };
        let (due, held) = std::mem::take(&mut self.held)
            .into_iter()
            .partition(|h| h.since.elapsed() >= MANIFEST_HOLD || (named && h.look <= self.looked));
        self.held = held;
        due
    }
}

/// Owner: send the manifests that waited (see `ManifestDesk`).
fn answer_held(swarm: &mut Swarm<Behaviour>, shared: &Shared, hosting: Option<&Hosting>, desk: &mut ManifestDesk) {
    for h in desk.due() {
        let token = shared.auth_token.lock().unwrap().clone();
        let banned = banned_ids().contains(&h.peer.to_string());
        let me = *swarm.local_peer_id();
        let resp = serve_xfer(hosting, None, &token, &me, &h.peer, banned, &h.request, &|_| ServeScope::No);
        let _ = swarm.behaviour_mut().xfer.send_response(h.channel, resp);
    }
}

/// blake3 of a file's contents as a hex string, streamed so large media never
/// loads fully into memory.
fn blake3_file(path: &Path) -> std::io::Result<String> {
    blake3_file_until(path, &mut || false)
}

/// `blake3_file` that gives up with an error once `cancelled` says so.
fn blake3_file_until(path: &Path, cancelled: &mut dyn FnMut() -> bool) -> std::io::Result<String> {
    let mut f = fs::File::open(path)?;
    let mut hasher = blake3::Hasher::new();
    let mut buf = vec![0u8; 256 * 1024];
    loop {
        if cancelled() {
            return Err(std::io::Error::other("cancelled"));
        }
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
    }
    Ok(hasher.finalize().to_hex().to_string())
}

/// Whether a project-relative file is worth compressing: text-shaped project
/// data (.rpp and friends) shrinks ~10x; audio is already dense, so it is left
/// raw to avoid burning CPU for nothing.
fn is_compressible(path: &str) -> bool {
    let lower = path.to_ascii_lowercase();
    // No .reapeaks here: peak caches are deliberately never transferred
    // (skip_in_manifest drops them, and a mid-session fetch only ever asks for
    // media paths parsed out of item chunks), so listing them would only
    // suggest otherwise.
    [".rpp", ".rtracktemplate", ".rfxchain", ".txt", ".xml", ".csv"]
        .iter()
        .any(|ext| lower.ends_with(ext))
}

/// Decompress a zstd stream, refusing to allocate more than `limit` bytes.
/// A compressed chunk arrives from an arbitrary session-topic peer (no auth is
/// required to answer a File request), so an unbounded `decode_all` would let a
/// crafted ~1 MB stream inflate to gigabytes and OOM the receiver. Every
/// legitimate chunk is at most `CHUNK_SIZE`, so anything larger is hostile.
fn zstd_decode_bounded(data: &[u8], limit: usize) -> std::io::Result<Vec<u8>> {
    let dec = zstd::stream::Decoder::new(data)?;
    let mut out = Vec::new();
    // Read one past the limit so an over-long stream is detected, not truncated.
    dec.take(limit as u64 + 1).read_to_end(&mut out)?;
    if out.len() > limit {
        return Err(std::io::Error::other("decompressed chunk exceeds limit"));
    }
    Ok(out)
}

/// Entry budget of a bounded directory walk: enough for any real project
/// tree, small enough that a huge staging root can't turn a sweep into a
/// full-disk walk.
const WALK_BUDGET: u32 = 50_000;

/// Depth-first walk of everything under `root`, calling `visit` with each
/// entry and its metadata (unreadable directories and entries are skipped).
/// Returns `false` when the entry budget ran out: the walk was partial.
fn walk_bounded(root: &Path, mut visit: impl FnMut(&fs::DirEntry, &fs::Metadata)) -> bool {
    let mut stack = vec![root.to_path_buf()];
    let mut budget = WALK_BUDGET;
    while let Some(dir) = stack.pop() {
        let Ok(rd) = fs::read_dir(&dir) else { continue };
        for entry in rd.flatten() {
            if budget == 0 {
                return false;
            }
            budget -= 1;
            let Ok(meta) = entry.metadata() else { continue };
            if meta.is_dir() {
                stack.push(entry.path());
            }
            visit(&entry, &meta);
        }
    }
    true
}

/// Newest modification time anywhere under `dir` (the directory's own stamp
/// when it is empty or unreadable). A tree too big to walk within the budget
/// reports `None` ("unknown"), never an age derived from a partial walk that
/// could brand a live project copy stale.
fn newest_mtime(dir: &Path) -> Option<SystemTime> {
    let mut newest = fs::metadata(dir).and_then(|m| m.modified()).ok();
    let complete = walk_bounded(dir, |_, meta| {
        if let Ok(t) = meta.modified()
            && newest.is_none_or(|n| t > n)
        {
            newest = Some(t);
        }
    });
    if complete { newest } else { None }
}

/// Delete staging subdirectories nothing has touched for `STAGING_MAX_AGE`.
///
/// Each join downloads a full copy of the host's project into its own
/// directory, and a session id is minted fresh per hosting run, so rejoining
/// the same project tomorrow never reuses today's directory, and the dedup path
/// *copies* the matching bytes across rather than sharing them. Nothing else
/// ever removes any of it, so a few evenings of sessions used to leave tens of
/// gigabytes behind with no way for the user to find or clear them.
///
/// Age is the newest mtime found anywhere inside. Never remove a live session,
/// a directory served by another local REAPER instance, a project in `keep`, or
/// a copy the user chose to keep (`KEEP_FILE`).
fn prune_staging(root: &Path, keep: &[PathBuf]) {
    prune_older_than(root, keep, STAGING_MAX_AGE);
}

fn prune_older_than(root: &Path, keep: &[PathBuf], max_age: Duration) {
    let Ok(rd) = fs::read_dir(root) else { return };
    for entry in rd.flatten() {
        if !entry.file_type().map(|t| t.is_dir()).unwrap_or(false) {
            continue;
        }
        let path = entry.path();
        if keep.iter().any(|k| k.starts_with(&path)) || path.join(KEEP_FILE).exists() {
            continue;
        }
        let stale = newest_mtime(&path)
            .and_then(|t| t.elapsed().ok())
            .is_some_and(|age| age > max_age);
        if stale {
            eprintln!("[reamesh] pruning stale staging copy {}", path.display());
            let _ = fs::remove_dir_all(&path);
        }
    }
}

/// What every joined copy keeps about itself, beside the project: which hosted
/// project it is a copy of, and the state of the project file it last agreed on
/// with that host. A dotfile, so it is outside every manifest and never served.
/// "Save as" takes it along, which is what links the saved folder.
const LINK_FILE: &str = ".reamesh-link.json";
/// A copy in the staging root the user chose to keep has this beside the project:
/// the sweep leaves that folder alone and a join that names no folder goes past it
/// (`staging_dir_for`). The app writes and removes it, and being a dotfile it is
/// outside every manifest too.
const KEEP_FILE: &str = ".reamesh-keep";
/// Where a join into a linked folder keeps what it replaced, as
/// `<unix seconds>/<project-relative path>`. Also outside every manifest. Nothing
/// ever empties it.
const BACKUP_DIR: &str = ".reamesh-backup";
/// The status messages of a refused join into a linked folder; the extension maps
/// each to a stable code. They have to stay clear of the words its later checks
/// look for.
const LOCAL_CHANGED_MESSAGE: &str = "your copy of the project has changed";
const LINK_MISSING_MESSAGE: &str = "linked folder not found";
const LINK_FOREIGN_MESSAGE: &str = "linked folder holds something else";
const LINK_BUSY_MESSAGE: &str = "a file of your copy is in use";
/// How long a join into a linked folder waits for the host's hashes: without one
/// it can't tell an unchanged file from a changed one and would replace them all.
const DEST_HASH_WAIT: Duration = Duration::from_secs(15);
/// A file another program has open now may well be free in a moment (a virus
/// scanner, usually).
const MOVE_ATTEMPTS: u32 = 4;
const MOVE_PAUSE: Duration = Duration::from_millis(250);

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
struct CopyLink {
    /// The project's lasting id (`meta.project`). A link matches only together
    /// with `owner`, the transport-authenticated peer id: anyone can copy an id.
    project: String,
    owner: String,
    project_file: String,
    name: String,
    /// blake3 of the project file as of the last agreement with the session.
    hash: String,
}

fn read_link(dir: &Path) -> Option<CopyLink> {
    serde_json::from_slice(&fs::read(dir.join(LINK_FILE)).ok()?).ok()
}

/// Whole or not at all: a half-written link would read as a foreign folder.
fn write_link(dir: &Path, link: &CopyLink) -> std::io::Result<()> {
    let tmp = dir.join(format!("{LINK_FILE}.tmp"));
    fs::write(&tmp, serde_json::to_vec_pretty(link).map_err(std::io::Error::other)?)?;
    fs::rename(&tmp, dir.join(LINK_FILE))
}

/// The lasting project id in a manifest's meta blob, if it holds a proper one.
fn project_id_of(meta: &str) -> Option<String> {
    let v: JsonValue = serde_json::from_str(meta).ok()?;
    let id = v.get("project")?.as_str()?;
    talk::id_ok(id).then(|| id.to_string())
}

/// A folder the user chose for this project, for one join.
struct JoinDest {
    dir: PathBuf,
    overwrite: bool,
}

/// What a running download knows about the linked folder it goes into.
struct DestJoin {
    overwrite: bool,
    /// The link's `hash` when the join started.
    base: String,
}

/// Whether a join may go into this linked folder, asked before anything is
/// written. The folder must be there (a user's folder is never recreated), must
/// hold this very project of this very host, and without `overwrite` its project
/// file must be the state it last agreed on or the state it is about to get. So
/// nothing that skips the trust dialog (a reconnect) can lose a local edit.
/// A project file that isn't there matches nothing: a host that renamed its
/// project ends up here too, and the dialog then offers to overwrite, which keeps
/// the old file under its old name.
fn check_dest(
    dir: &Path,
    overwrite: bool,
    project: Option<&str>,
    owner: &PeerId,
    project_file: &str,
    files: &[FileMeta],
) -> Result<String, String> {
    if !dir.is_absolute() || !dir.is_dir() {
        return Err(LINK_MISSING_MESSAGE.into());
    }
    let Some(link) = read_link(dir) else {
        return Err(LINK_FOREIGN_MESSAGE.into());
    };
    if project != Some(link.project.as_str()) || link.owner != owner.to_string() {
        return Err(LINK_FOREIGN_MESSAGE.into());
    }
    if !overwrite && !project_file_agrees(dir, project_file, &link.hash, files) {
        return Err(LOCAL_CHANGED_MESSAGE.into());
    }
    Ok(link.hash)
}

/// The local project file is the state the link names or the manifest's.
fn project_file_agrees(dir: &Path, project_file: &str, base: &str, files: &[FileMeta]) -> bool {
    let Ok(local) = blake3_file(&dir.join(project_file)) else { return false };
    local == base || files.iter().any(|f| f.path == project_file && f.hash == local)
}

/// `fs::rename`, with a moment's patience for a file that is merely busy.
fn rename_patiently(from: &Path, to: &Path) -> std::io::Result<()> {
    let mut last = None;
    for attempt in 0..MOVE_ATTEMPTS {
        if attempt > 0 {
            std::thread::sleep(MOVE_PAUSE);
        }
        match fs::rename(from, to) {
            Ok(()) => return Ok(()),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Err(e),
            Err(e) => last = Some(e),
        }
    }
    Err(last.unwrap_or_else(|| std::io::Error::other("rename failed")))
}

/// The status message for a file of a linked copy that wouldn't move. REAPER
/// holds the media of the project it has open, and Windows won't move those.
fn busy_message(path: &Path, e: &std::io::Error) -> String {
    eprintln!("[reamesh] can't move {}: {e}", path.display());
    let name = path.file_name().unwrap_or_default().to_string_lossy();
    format!("{LINK_BUSY_MESSAGE}: {name}")
}

/// Whether a file could be moved right now, by moving it and putting it back:
/// better to know before downloading its replacement than after.
fn check_movable(path: &Path) -> Result<(), String> {
    let name = path.file_name().unwrap_or_default().to_string_lossy();
    let aside = path.with_file_name(format!(".reamesh-moving-{name}"));
    rename_patiently(path, &aside).map_err(|e| busy_message(path, &e))?;
    rename_patiently(&aside, path).map_err(|e| busy_message(path, &e))
}

/// A folder for this join's backups: `<dir>/.reamesh-backup/<unix seconds>`, the
/// next free second when that one is taken.
fn new_backup_root(dir: &Path) -> std::io::Result<PathBuf> {
    let parent = dir.join(BACKUP_DIR);
    fs::create_dir_all(&parent)?;
    let now = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    let mut last = None;
    for n in 0..100 {
        let root = parent.join((now + n).to_string());
        match fs::create_dir(&root) {
            Ok(()) => return Ok(root),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => last = Some(e),
            Err(e) => return Err(e),
        }
    }
    Err(last.unwrap_or_else(|| std::io::Error::other("no free backup folder")))
}

/// Before a join into a staging folder replaces the project file in there: one with
/// changes of the user's own (saved after the session, or edits that never reached
/// the host) goes to the backup folder first. Returns where it went, relative to
/// `dir`; `None` when the file is the session's.
fn keep_own_version(dir: &Path, project_file: &str, files: &[FileMeta]) -> Result<Option<String>, String> {
    let path = dir.join(project_file);
    let base = read_link(dir).map(|l| l.hash).unwrap_or_default();
    if !path.exists() || project_file_agrees(dir, project_file, &base, files) {
        return Ok(None);
    }
    let moved = new_backup_root(dir).and_then(|root| {
        let backup = root.join(project_file);
        if let Some(parent) = backup.parent() {
            fs::create_dir_all(parent)?;
        }
        rename_patiently(&path, &backup)?;
        Ok(root)
    });
    match moved {
        Ok(root) => {
            let stamp = root.file_name().unwrap_or_default().to_string_lossy().into_owned();
            Ok(Some(format!("{BACKUP_DIR}/{stamp}/{project_file}")))
        }
        Err(e) => Err(busy_message(&path, &e)),
    }
}

/// Undo `keep_own_version` after a join whose project was never opened: `kept` is
/// what that returned. False = it stays in the backup folder, because it can't be
/// moved or its place holds something that isn't the session's file.
fn put_own_version_back(dir: &Path, kept: &str) -> bool {
    let mut parts = kept.splitn(3, '/');
    let (Some(BACKUP_DIR), Some(stamp), Some(project_file)) = (parts.next(), parts.next(), parts.next()) else {
        return false;
    };
    let path = dir.join(project_file);
    let base = read_link(dir).map(|l| l.hash).unwrap_or_default();
    if path.exists() && !project_file_agrees(dir, project_file, &base, &[]) {
        return false;
    }
    if let Err(e) = rename_patiently(&dir.join(kept), &path) {
        eprintln!("[reamesh] can't put {kept} back: {e}");
        return false;
    }
    // The folders made for it, unless there is more in them.
    let root = dir.join(BACKUP_DIR);
    let _ = fs::remove_dir(root.join(stamp)).and_then(|_| fs::remove_dir(root));
    true
}

/// Put a finished download into its linked folder. Everything so far went to
/// temp files beside the old ones, so a download that breaks off leaves the copy
/// as it was and reads as a pending update. Here the old files go to the backup
/// folder and the new ones take their place, the project file last: until it has
/// landed the link still names the old state. A failure on the way puts everything
/// back and fails the join. Every replaced file is kept, the project file too:
/// after a host lost its unsaved work, this copy may be the only one with it.
fn commit_dest(dl: &Download, dest: &DestJoin) -> Result<(), String> {
    // The user may have saved in REAPER while this downloaded.
    if !dest.overwrite
        && dl.files.iter().any(|f| f.tmp != f.dest && f.meta.path == dl.project_file)
        && dl.dir.join(&dl.project_file).exists()
    {
        let metas: Vec<FileMeta> = dl.files.iter().map(|f| f.meta.clone()).collect();
        if !project_file_agrees(&dl.dir, &dl.project_file, &dest.base, &metas) {
            return Err(LOCAL_CHANGED_MESSAGE.into());
        }
    }
    let mut pending: Vec<&FileDl> = dl.files.iter().filter(|f| f.tmp != f.dest).collect();
    pending.sort_by_key(|f| f.meta.path == dl.project_file);

    let mut root: Option<PathBuf> = None;
    let mut landed: Vec<(&FileDl, Option<PathBuf>)> = Vec::new();
    let result = (|| -> Result<(), String> {
        for f in &pending {
            let mut backup = None;
            if f.dest.symlink_metadata().is_ok() {
                if root.is_none() {
                    root = Some(new_backup_root(&dl.dir).map_err(|e| busy_message(&f.dest, &e))?);
                }
                let rel = safe_relative_path(&f.meta.path)
                    .ok_or_else(|| busy_message(&f.dest, &std::io::Error::other("unsafe path")))?;
                let to = root.as_ref().unwrap().join(rel);
                to.parent().map(fs::create_dir_all).transpose().map_err(|e| busy_message(&f.dest, &e))?;
                rename_patiently(&f.dest, &to).map_err(|e| busy_message(&f.dest, &e))?;
                backup = Some(to);
            }
            if let Err(e) = rename_patiently(&f.tmp, &f.dest) {
                if let Some(to) = &backup {
                    let _ = rename_patiently(to, &f.dest);
                }
                return Err(busy_message(&f.dest, &e));
            }
            landed.push((f, backup));
        }
        Ok(())
    })();
    if result.is_err() {
        // Newest first. The new file goes back to its temp name, which the
        // failure path clears; a restore that can't happen leaves the old file
        // in the backup folder, and that is never emptied.
        for (f, backup) in landed.iter().rev() {
            let _ = rename_patiently(&f.dest, &f.tmp);
            if let Some(to) = backup
                && let Err(e) = rename_patiently(to, &f.dest)
            {
                eprintln!("[reamesh] couldn't restore {}: {e}", f.dest.display());
            }
        }
        if let Some(root) = &root {
            remove_empty_tree(root);
        }
    }
    result
}

/// Remove a folder tree that holds nothing but folders. Anything with a file in
/// it stays.
fn remove_empty_tree(dir: &Path) {
    if let Ok(rd) = fs::read_dir(dir) {
        for entry in rd.flatten() {
            if entry.file_type().is_ok_and(|t| t.is_dir()) {
                remove_empty_tree(&entry.path());
            }
        }
    }
    let _ = fs::remove_dir(dir);
}

/// Folder (under the staging root) a join downloads into: the session name
/// plus 16 hex digits of a hash over the full session id and the owner's peer
/// id. A host picks its session id and name freely but can't take another
/// host's peer id, so it can't aim its download at a folder an earlier join
/// of someone else's session left behind and overwrite files there. (Copies
/// from before carried the session id's first 8 characters instead.)
///
/// `nth` counts the folders of one session: past 0 only with the ones before it
/// kept (`staging_dir_for`).
fn staging_dir_name(session_name: &str, session_id: &str, owner: &PeerId, nth: u32) -> String {
    let mut h = blake3::Hasher::new();
    h.update(b"reamesh/staging\0");
    h.update(session_id.as_bytes());
    h.update(b"\0");
    h.update(&owner.to_bytes());
    if nth > 0 {
        h.update(b"\0");
        h.update(&nth.to_le_bytes());
    }
    let tag = h.finalize().to_hex();
    format!("{}-{}", sanitize_dir_name(session_name), &tag.as_str()[..16])
}

/// The folder a join of this session downloads into when it names none: the
/// session's own, or with that one kept the next one beside it. A rejoin of the
/// same hosting run would otherwise replace a kept copy in place, with no check
/// and no backup. The way into a kept folder is as a `JoinDest`.
fn staging_dir_for(staging_root: Option<&Path>, session_name: &str, session_id: &str, owner: &PeerId) -> PathBuf {
    let root = staging_root.map(Path::to_path_buf).unwrap_or_else(std::env::temp_dir);
    let mut nth = 0;
    loop {
        let dir = root.join(staging_dir_name(session_name, session_id, owner, nth));
        if !dir.join(KEEP_FILE).exists() {
            return dir;
        }
        nth += 1;
    }
}

fn sanitize_dir_name(name: &str) -> String {
    let cleaned: String = name
        .chars()
        .map(|c| {
            if c.is_alphanumeric() || c == '-' || c == '_' || c == ' ' || c == '.' {
                c
            } else {
                '_'
            }
        })
        .collect();
    let trimmed = cleaned.trim().trim_start_matches('.');
    if trimmed.is_empty() { "session".into() } else { trimmed.to_string() }
}

/// Reject transfer paths that could escape the project/staging directory or
/// mean something else to some filesystem: only '/'-separated plain names,
/// none empty, `.` or `..`. Also refused on every platform alike (a session
/// mixes macOS and Windows peers, and the same path has to mean the same file
/// on both): a backslash, a `:` (drive letter, NTFS alternate data stream), a
/// control character, a trailing dot or space (Windows drops it, aliasing
/// another file), and the Windows device names (`CON`, `NUL`, `COM1`, … with
/// or without an extension).
fn safe_relative_path(p: &str) -> Option<PathBuf> {
    if p.is_empty() || p.len() > 4096 {
        return None;
    }
    let mut out = PathBuf::new();
    for part in p.split('/') {
        if !safe_path_component(part) {
            return None;
        }
        out.push(part);
    }
    // Belt and braces: whatever `push` made of it must still be plain names.
    out.components().all(|c| matches!(c, Component::Normal(_))).then_some(out)
}

fn safe_path_component(c: &str) -> bool {
    !c.is_empty()
        && c != "."
        && c != ".."
        && !c.contains(['\\', ':'])
        && !c.chars().any(char::is_control)
        && !c.ends_with(['.', ' '])
        && !windows_device_name(c)
}

/// `CON`, `PRN`, `AUX`, `NUL`, `COM0`–`COM9`, `LPT0`–`LPT9` (and the
/// superscript-digit forms), `CONIN$`, `CONOUT$`: Windows opens the device
/// for any of these, whatever the extension (`nul.wav`) or trailing spaces.
fn windows_device_name(c: &str) -> bool {
    let stem = c.split('.').next().unwrap_or(c).trim_end_matches(' ').to_uppercase();
    match stem.as_str() {
        "CON" | "PRN" | "AUX" | "NUL" | "CONIN$" | "CONOUT$" => true,
        s => {
            let mut chars = s.chars();
            let head: String = chars.by_ref().take(3).collect();
            let tail: Vec<char> = chars.collect();
            (head == "COM" || head == "LPT")
                && tail.len() == 1
                && (tail[0].is_ascii_digit() || matches!(tail[0], '¹' | '²' | '³'))
        }
    }
}

/// Comparison key for a project-relative path: '/' separators, ASCII
/// lower-case (the session mixes case-insensitive and case-sensitive
/// filesystems, and REAPER writes whatever case the user's file has).
fn path_key(p: &str) -> String {
    p.replace('\\', "/").to_ascii_lowercase()
}

// ---------- networking ----------

#[derive(NetworkBehaviour)]
struct Behaviour {
    /// First, so a connection past the caps is refused before any other
    /// behaviour sets up a handler for it.
    limits: libp2p::connection_limits::Behaviour,
    ip_limits: relay::IpLimits,
    /// Session-topic gossip: every connection, relayed ones included.
    gossipsub: links::Greeting,
    /// Lobby gossip (session announces), on LAN connections only: a relayed
    /// or internet connection never carries announces either way.
    lobby: relay::LanOnly<links::Greeting>,
    mdns: Toggle<mdns::tokio::Behaviour>,
    xfer: request_response::cbor::Behaviour<XferRequest, XferResponse>,
    /// Round-trip probe to every connected peer: the only latency signal the
    /// app has (gossip carries no timestamps), see `Shared::peer_rtt`.
    ping: ping::Behaviour,
    /// Circuit relay v2 client: a host reserves a slot on its relays, a guest
    /// dials the host through one when no direct route answers.
    relay_client: libp2p::relay::client::Behaviour,
    /// Hole punching over a relayed connection (DCUtR), so a direct
    /// connection takes over where the NATs allow.
    dcutr: libp2p::dcutr::Behaviour,
    /// Observed addresses (what DCUtR punches towards) and the peer's listen
    /// addresses.
    identify: libp2p::identify::Behaviour,
    /// The host's `/reamesh/relay-auth/1` proof before it reserves.
    relay_auth: relay::AuthBehaviour,
    relay_info: relay::InfoBehaviour,
    /// The relay's session list: asking whether it keeps one, and our entry.
    relay_sessions: relay_list::SessionsBehaviour,
    relay_publish: relay_list::PublishBehaviour,
}

/// Gossipsub protocol prefix for session topics. The lobby keeps the default
/// (`/meshsub`) so builds of other versions still see each other's announces
/// (and grey them out); sessions get their own so the lobby instance and the
/// session instance never answer each other's streams.
const SESSION_GOSSIP_PROTOCOL: &str = "/reamesh/session";
/// identify's protocol version string.
const IDENTIFY_PROTOCOL: &str = "/reamesh/id/1";
/// Connection caps: in total, per peer id, and half-open inbound. Per IP is
/// `relay::MAX_INBOUND_PER_IP`.
const MAX_CONNECTIONS: u32 = 256;
const MAX_CONNECTIONS_PER_PEER: u32 = 8;
const MAX_PENDING_INBOUND: u32 = 64;

fn session_topic(session_id: &str) -> gossipsub::IdentTopic {
    gossipsub::IdentTopic::new(format!("reamesh/v2/session/{session_id}"))
}

/// The swarm, and the identity it runs under (a relay list entry is signed
/// with it).
fn build_swarm(role: Role) -> anyhow::Result<(Swarm<Behaviour>, libp2p::identity::Keypair)> {
    // The per-install persisted keypair when the extension registered one
    // (lasting identity: remembered hosts, tickets that survive a restart), a
    // fresh ephemeral one otherwise (tests spin many peers per process).
    build_swarm_as(identity_keypair(), role)
}

fn build_swarm_as(
    identity: libp2p::identity::Keypair,
    role: Role,
) -> anyhow::Result<(Swarm<Behaviour>, libp2p::identity::Keypair)> {
    let (dns_cfg, dns_opts) = dns_config();
    let mut swarm = libp2p::SwarmBuilder::with_existing_identity(identity.clone())
        .with_tokio()
        .with_tcp(
            tcp::Config::default(),
            noise::Config::new,
            yamux::Config::default,
        )
        .map_err(|e| anyhow::anyhow!("tcp transport: {e}"))?
        // QUIC (UDP) connects in fewer round-trips than TCP and avoids
        // head-of-line blocking between concurrent file chunks; libp2p picks
        // whichever transport a peer's advertised address uses, falling back
        // to TCP. Same identity keypair as the TCP transport.
        .with_quic()
        // A relay code may name its relay by DNS name.
        .with_dns_config(dns_cfg, dns_opts)
        .with_relay_client(noise::Config::new, yamux::Config::default)
        .map_err(|e| anyhow::anyhow!("relay client: {e}"))?
        .with_behaviour(|key, relay_client| {
            // Item/FX-chain state chunks ride gossipsub; plugin state blobs
            // (samplers etc.) can be tens of MB.
            let mut gs_config = gossipsub::ConfigBuilder::default();
            gs_config
                .max_transmit_size(MAX_GOSSIP_MESSAGE)
                .protocol_id_prefix(SESSION_GOSSIP_PROTOCOL);
            if role == Role::Owner {
                gs_config.publish_queue_duration(OWNER_SEND_PATIENCE);
            }
            let gs_config = gs_config
                .build()
                .map_err(std::io::Error::other)?;
            let gossipsub = links::Greeting::new(
                gossipsub::Behaviour::new(
                    gossipsub::MessageAuthenticity::Signed(key.clone()),
                    gs_config,
                )
                .map_err(std::io::Error::other)?,
            );
            // Announces are a few hundred bytes.
            let lobby_config = gossipsub::ConfigBuilder::default()
                .max_transmit_size(64 * 1024)
                .build()
                .map_err(std::io::Error::other)?;
            let lobby = relay::LanOnly::new(links::Greeting::new(
                gossipsub::Behaviour::new(
                    gossipsub::MessageAuthenticity::Signed(key.clone()),
                    lobby_config,
                )
                .map_err(std::io::Error::other)?,
            ));
            // mDNS needs a multicast socket; in sandboxed environments that
            // can fail, in which case we still run (peers must dial directly).
            let mdns = if loopback_only() {
                Toggle::from(None)
            } else {
                match mdns::tokio::Behaviour::new(
                    mdns::Config::default(),
                    key.public().to_peer_id(),
                ) {
                    Ok(b) => Toggle::from(Some(b)),
                    Err(e) => {
                        eprintln!("[reamesh] mDNS unavailable ({e}); discovery disabled");
                        Toggle::from(None)
                    }
                }
            };
            let xfer = request_response::cbor::Behaviour::new(
                [(StreamProtocol::new(XFER_PROTOCOL), ProtocolSupport::Full)],
                request_response::Config::default()
                    .with_request_timeout(Duration::from_secs(30)),
            );
            let ping = ping::Behaviour::new(
                ping::Config::new()
                    .with_interval(PING_INTERVAL)
                    .with_timeout(PING_TIMEOUT),
            );
            let limits = libp2p::connection_limits::Behaviour::new(
                libp2p::connection_limits::ConnectionLimits::default()
                    .with_max_established(Some(MAX_CONNECTIONS))
                    .with_max_established_per_peer(Some(MAX_CONNECTIONS_PER_PEER))
                    .with_max_pending_incoming(Some(MAX_PENDING_INBOUND)),
            );
            let identify = libp2p::identify::Behaviour::new(libp2p::identify::Config::new(
                IDENTIFY_PROTOCOL.into(),
                key.public(),
            ));
            Ok(Behaviour {
                limits,
                ip_limits: relay::IpLimits::default(),
                gossipsub,
                lobby,
                mdns,
                xfer,
                ping,
                relay_client,
                dcutr: libp2p::dcutr::Behaviour::new(key.public().to_peer_id()),
                identify,
                relay_auth: relay::auth_behaviour(),
                relay_info: relay::info_behaviour(),
                relay_sessions: relay_list::sessions_behaviour(),
                relay_publish: relay_list::publish_behaviour(),
            })
        })
        .map_err(|e| anyhow::anyhow!("behaviour: {e}"))?
        .with_swarm_config(|c| c.with_idle_connection_timeout(Duration::from_secs(3600)))
        .build();

    swarm
        .behaviour_mut()
        .lobby
        .inner_mut()
        .subscribe(&gossipsub::IdentTopic::new(LOBBY_TOPIC))?;
    let host = if loopback_only() { "127.0.0.1" } else { "0.0.0.0" };
    swarm.listen_on(format!("/ip4/{host}/tcp/0").parse()?)?;
    swarm.listen_on(format!("/ip4/{host}/udp/0/quic-v1").parse()?)?;
    Ok((swarm, identity))
}

/// One file in an in-progress download. Written to a hidden temp at chunk
/// offsets (out of order is fine) and renamed to `dest` when whole.
struct FileDl {
    meta: FileMeta,
    tmp: PathBuf, // equals `dest` for files already present (never requested)
    dest: PathBuf,
    file: Option<fs::File>,
    remaining: u64, // chunks not yet written
    tries: u32,     // hash-mismatch re-downloads
    /// Set after a checksum mismatch: pieces of this file go to the owner only.
    owner_only: bool,
    /// Whole and verified at `dest` (dedup'd, empty, or renamed into place).
    complete: bool,
    /// Audio/video by extension: held back behind the project file and the
    /// small files, then streamed in timeline order (progressive join).
    media: bool,
    /// The host's file isn't the one its manifest describes (saved since, most
    /// likely): not a byte more of it until there is a new list
    /// (`adopt_new_list`). `doubted` is when that was first noticed, `got` the
    /// hash of what came instead ("" while it wasn't whole).
    stale: bool,
    doubted: Option<Instant>,
    got: String,
    /// How often the host listed it anew.
    renewed: u32,
}

impl FileDl {
    fn new(meta: FileMeta, tmp: PathBuf, dest: PathBuf, file: Option<fs::File>, remaining: u64) -> Self {
        FileDl {
            // Without the host's hash nothing could catch another peer's wrong
            // bytes: such a file comes from the owner alone.
            owner_only: file.is_some() && meta.hash.is_empty(),
            complete: file.is_none(),
            media: is_media_path(&meta.path),
            meta,
            tmp,
            dest,
            file,
            remaining,
            tries: 0,
            stale: false,
            doubted: None,
            got: String::new(),
            renewed: 0,
        }
    }

    /// All of it has arrived: whole, or being checked.
    fn arrived(&self) -> bool {
        self.complete || (self.remaining == 0 && !self.stale)
    }
}

/// One outstanding chunk: which file index, at what byte offset.
#[derive(Clone, Copy, Debug)]
struct Piece {
    file: usize,
    offset: u64,
}

/// Client-side state of an in-progress project download. Pieces are pulled
/// from `queue` into a sliding window of in-flight requests (pipelining), each
/// sent to a peer chosen round-robin from `peers` (swarming: other clients
/// that already have the project serve too); files already present
/// byte-for-byte are skipped (dedup/resume). Each file lands atomically.
struct Download {
    owner: PeerId,
    /// Joined session id: the session topic is subscribed only once the owner
    /// accepts our token (manifest served), never at request time.
    session_id: String,
    session_name: String,
    dir: PathBuf,
    /// Set when `dir` is a linked folder of the user's rather than a staging
    /// folder: every file waits under its temp name until all of them are here.
    dest: Option<DestJoin>,
    /// Where identical files may be copied from: the staging root, never the
    /// surroundings of a user's folder.
    reuse_root: PathBuf,
    /// What the folder's link says once the project file is in place.
    link: Option<CopyLink>,
    project_file: String,
    auth: String,
    got_manifest: bool,
    manifest_req: Option<request_response::OutboundRequestId>,
    files: Vec<FileDl>,
    queue: VecDeque<Piece>,
    inflight: HashMap<request_response::OutboundRequestId, (Piece, Instant)>,
    /// When each peer last delivered a good piece (for `StatusState::sources`).
    senders: HashMap<PeerId, Instant>,
    /// Current pipelining depth (see DOWNLOAD_WINDOW_MIN).
    window: usize,
    peers: Vec<PeerId>,
    next_peer: usize,
    total: u64,
    done: u64,
    last_activity: Instant,
    /// When the join started: bounds how long we keep re-requesting a
    /// manifest from an owner that never answers.
    started: Instant,
    /// Last time a new byte actually landed (or the manifest arrived):
    /// bounds how long pieces are requeued without any forward progress.
    last_progress: Instant,
    /// Completed files whose blake3 verification is still running on a
    /// blocking task (hashing a GB file would stall the event loop). The
    /// download only finalizes once this drops to zero.
    verifying: usize,
    /// Media pieces held back until the project file is on disk, so they can
    /// be queued in timeline order (see `release_media`).
    media: Vec<Piece>,
    media_released: bool,
    /// Progressive join: `ready` was already reported with media outstanding.
    early_ready: bool,
    /// The plan is being built on a blocking task (see `plan_download`).
    planning: Option<PlanGuard>,
    /// When the host was last asked for its list again (`FileDl::stale`).
    relisted: Option<Instant>,
}

/// Names the running plan of a download, and stops it when the download goes
/// away (left, failed, replaced by another join).
struct PlanGuard(Arc<AtomicBool>);

impl Drop for PlanGuard {
    fn drop(&mut self) {
        self.0.store(true, Ordering::Relaxed);
    }
}

/// What `plan_download` worked out, for `Download::adopt`. Dropped without
/// being adopted (cancelled, failed half way), it takes its temp files along.
#[derive(Default)]
struct DownloadPlan {
    files: Vec<FileDl>,
    queue: VecDeque<Piece>,
    media: Vec<Piece>,
    total: u64,
    done: u64,
}

impl Drop for DownloadPlan {
    fn drop(&mut self) {
        for f in self.files.drain(..) {
            if f.tmp != f.dest {
                let _ = fs::remove_file(&f.tmp);
            }
        }
    }
}

/// A finished plan on its way back to the event loop, with the flag of the
/// `PlanGuard` it belongs to.
type PlanResult = (Arc<AtomicBool>, std::io::Result<DownloadPlan>);
type PlanTx = tokio::sync::mpsc::UnboundedSender<PlanResult>;

/// Chunk offsets for a file of `size` bytes.
fn file_pieces(file: usize, size: u64) -> Vec<Piece> {
    let mut v = Vec::new();
    let mut off: u64 = 0;
    while off < size {
        v.push(Piece { file, offset: off });
        let Some(next) = off.checked_add(CHUNK_SIZE) else { break };
        off = next;
    }
    v
}

/// Largest single file a transfer accepts (initial download or mid-session
/// fetch); a manifest or answer claiming more is refused.
const MAX_FILE_BYTES: u64 = 16 << 30;
/// Largest whole project a join downloads.
const MAX_PROJECT_BYTES: u64 = 64 << 30;
/// Free space a download or fetch leaves on the disk.
const DISK_RESERVE: u64 = 256 << 20;

/// Bytes available to this user on the filesystem holding `dir`, `None` when
/// it can't be told (then nothing is refused for lack of space).
#[cfg(unix)]
fn available_space(dir: &Path) -> Option<u64> {
    use std::os::unix::ffi::OsStrExt;
    let c = std::ffi::CString::new(dir.as_os_str().as_bytes()).ok()?;
    // SAFETY: a zeroed statvfs is a valid out-parameter; `c` is NUL-terminated.
    let mut st: libc::statvfs = unsafe { std::mem::zeroed() };
    if unsafe { libc::statvfs(c.as_ptr(), &mut st) } != 0 {
        return None;
    }
    #[allow(clippy::unnecessary_cast)]
    Some((st.f_bavail as u64).saturating_mul(st.f_frsize as u64))
}

#[cfg(windows)]
fn available_space(dir: &Path) -> Option<u64> {
    use std::os::windows::ffi::OsStrExt;
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetDiskFreeSpaceExW(dir: *const u16, avail: *mut u64, total: *mut u64, free: *mut u64) -> i32;
    }
    let wide: Vec<u16> = dir.as_os_str().encode_wide().chain(Some(0)).collect();
    let mut avail = 0u64;
    // SAFETY: `wide` is NUL-terminated; the two null out-parameters are optional.
    let ok = unsafe {
        GetDiskFreeSpaceExW(wide.as_ptr(), &mut avail, std::ptr::null_mut(), std::ptr::null_mut())
    };
    (ok != 0).then_some(avail)
}

#[cfg(not(any(unix, windows)))]
fn available_space(_dir: &Path) -> Option<u64> {
    None
}

/// Whether `needed` more bytes fit on the disk holding `dir`, keeping
/// `DISK_RESERVE` free. Unknown free space counts as enough.
fn space_for(dir: &Path, needed: u64) -> bool {
    available_space(dir).is_none_or(|free| needed.saturating_add(DISK_RESERVE) <= free)
}

/// `available_space` for a folder that may not exist yet: its nearest existing
/// ancestor is on the disk it would be created on.
fn available_space_near(dir: &Path) -> Option<u64> {
    dir.ancestors().find(|p| p.is_dir()).and_then(available_space)
}

/// What a join into `dir` would still have to write, as the join preview tells
/// it: the manifest's usable files (the same ones `download_build` plans) minus
/// those already there at the same size. Sizes only: this runs on the network
/// loop, so nothing is hashed, and a same-size file that turns out stale is
/// left to the check the download itself makes.
fn bytes_needed(dir: &Path, files: &[FileMeta]) -> u64 {
    let existing = dir.is_dir();
    let mut seen: HashSet<String> = HashSet::new();
    let mut needed = 0u64;
    for meta in files {
        let Some(rel) = safe_relative_path(&meta.path) else { continue };
        if !seen.insert(path_key(&meta.path)) {
            continue;
        }
        let present = existing
            && fs::metadata(dir.join(&rel)).is_ok_and(|m| m.is_file() && m.len() == meta.size);
        if !present {
            needed = needed.saturating_add(meta.size);
        }
    }
    needed
}

/// The status message a join fails with when the project won't fit on the
/// disk, and when it exceeds the transfer limits; the extension maps both to
/// stable codes.
const DISK_SPACE_MESSAGE: &str = "not enough disk space for this project";
const TOO_LARGE_MESSAGE: &str = "project too large to download";

impl Download {
    fn request(&self, p: Piece) -> XferRequest {
        XferRequest::File {
            path: self.files[p.file].meta.path.clone(),
            offset: p.offset,
            auth: self.auth.clone(),
        }
    }
}

/// Mid-session fetch of one project-relative file from the session peers.
/// Written to a hidden ".part" temp name and renamed when complete, so the
/// destination path existing means the file is whole.
struct Fetch {
    rel: String,
    /// The request currently in flight. A response to any other request (a
    /// stall retry that was superseded) is dropped: appended at the current
    /// offset it would silently corrupt the file.
    req: Option<request_response::OutboundRequestId>,
    candidates: Vec<PeerId>,
    idx: usize,
    tmp: PathBuf,
    dest: PathBuf,
    out: Option<fs::File>,
    written: u64,
    last_activity: Instant,
    attempts: u32,
    auth: String,
    /// The session owner: the one peer whose `hash` a fetch trusts.
    owner: Option<PeerId>,
    /// Size the current candidate announced in its first piece; every later
    /// piece must agree.
    size: Option<u64>,
    /// The owner's blake3 for the file, when it sent one: checked once whole.
    expected_hash: String,
    /// Running blake3 over what has been written (pieces arrive in order).
    hasher: blake3::Hasher,
}

impl Fetch {
    /// Drop what the current candidate sent and move on to the next one.
    fn next_candidate(&mut self) {
        self.idx += 1;
        self.out = None;
        self.written = 0;
        self.attempts = 0;
        self.size = None;
        self.expected_hash.clear();
        self.hasher = blake3::Hasher::new();
        let _ = fs::remove_file(&self.tmp);
    }

    fn request(&self) -> XferRequest {
        XferRequest::File {
            path: self.rel.clone(),
            offset: self.written,
            auth: self.auth.clone(),
        }
    }

    fn peer(&self) -> Option<PeerId> {
        self.candidates.get(self.idx).copied()
    }
}

type FetchMap = HashMap<String, Fetch>;
type FetchReqs = HashMap<request_response::OutboundRequestId, String>;

/// Bytes across the mid-session fetches, for the status. A batch lasts until
/// nothing is left to fetch: a finished file stays counted until then, so the
/// figures don't drop every time one lands. A file counts for nothing until its
/// first piece has said how big it is.
#[derive(Default)]
struct FetchProgress {
    /// Bytes of the files this batch already finished.
    finished: u64,
    done: u64,
    total: u64,
}

fn publish_fetch_progress(shared: &Shared, fetches: &FetchMap) {
    let mut p = shared.fetch_progress.lock().unwrap();
    if fetches.is_empty() {
        *p = FetchProgress::default();
        return;
    }
    p.done = p.finished + fetches.values().map(|f| f.written).sum::<u64>();
    p.total = p.finished + fetches.values().map(|f| f.size.unwrap_or(0)).sum::<u64>();
}

/// Passphrase pre-check, matched by request id. A manifest confirms access;
/// errors distinguish rejection, a ban, and an unreachable host.
struct Probe {
    req: request_response::OutboundRequestId,
    session_id: String,
    started: Instant,
    /// The token the passphrase derived, to check the owner's host proof.
    token: String,
    owner: PeerId,
}

/// Deadline for a passphrase pre-check. Expiry reports a timeout,
/// not an incorrect passphrase.
const PROBE_TIMEOUT: Duration = Duration::from_secs(8);

/// Fire the lone manifest request a passphrase pre-check consists of. The
/// owner answers `Manifest` iff the token derived from its salt and this
/// passphrase is right (`Error` otherwise). The reply is matched by request id
/// and verifies the passphrase without any download or
/// topic subscription. Shared by the discovered-session and the ticket check.
fn send_probe(
    swarm: &mut Swarm<Behaviour>,
    owner: &PeerId,
    salt: &str,
    session_id: String,
    passphrase: &str,
) -> Probe {
    let token = auth_token(salt, passphrase);
    let me = *swarm.local_peer_id();
    let req = swarm.behaviour_mut().xfer.send_request(
        owner,
        prove_request(XferRequest::Manifest { auth: String::new() }, &token, &me, owner),
    );
    Probe { req, session_id, started: Instant::now(), token, owner: *owner }
}

fn fetch_send(
    swarm: &mut Swarm<Behaviour>,
    fetch_reqs: &mut FetchReqs,
    fetch: &mut Fetch,
) -> bool {
    let Some(peer) = fetch.peer() else { return false };
    fetch.last_activity = Instant::now();
    let me = *swarm.local_peer_id();
    let req = prove_request(fetch.request(), &fetch.auth, &me, &peer);
    let id = swarm.behaviour_mut().xfer.send_request(&peer, req);
    fetch.req = Some(id);
    fetch_reqs.insert(id, fetch.rel.clone());
    true
}

fn start_fetch(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    fetches: &mut FetchMap,
    fetch_reqs: &mut FetchReqs,
    rel: String,
) {
    if fetches.contains_key(&rel) {
        return;
    }
    let Some(dir) = shared.serve_dir.lock().unwrap().clone() else { return };
    let Some(rel_path) = safe_relative_path(&rel) else { return };
    // Already here under another spelling counts as here.
    let dest = on_disk_path(&dir, &rel_path);
    if dest.exists() {
        return;
    }
    let candidates = serving_peers(shared);
    if candidates.is_empty() {
        return; // the host re-requests on its tick once peers are around
    }
    let tmp = dest.with_file_name(format!(
        ".reamesh-part-{}",
        dest.file_name().unwrap_or_default().to_string_lossy()
    ));
    let mut fetch = Fetch {
        req: None,
        rel,
        candidates,
        idx: 0,
        tmp,
        dest,
        out: None,
        written: 0,
        last_activity: Instant::now(),
        attempts: 0,
        auth: shared.auth_token.lock().unwrap().clone(),
        owner: shared.owner_peer.lock().unwrap().parse().ok(),
        size: None,
        expected_hash: String::new(),
        hasher: blake3::Hasher::new(),
    };
    if fetch_send(swarm, fetch_reqs, &mut fetch) {
        fetches.insert(fetch.rel.clone(), fetch);
    }
}

/// The peers a file may come from: the owner, plus the session members whose
/// presence beacon proved the passphrase (`peers_info` holds only verified
/// ones). A peer that merely subscribed to the public session topic is never
/// asked: it could feed us any bytes it likes.
fn serving_peers(shared: &Shared) -> Vec<PeerId> {
    let owner = shared.owner_peer.lock().unwrap().clone();
    let verified = shared.peers_info.lock().unwrap();
    let mut out: Vec<PeerId> = shared
        .session_peers
        .lock()
        .unwrap()
        .iter()
        .filter(|p| {
            let id = p.to_string();
            id == owner || verified.contains_key(&id)
        })
        .copied()
        .collect();
    // The owner first: it is the one peer whose hash a fetch can check.
    if let Some(i) = out.iter().position(|p| p.to_string() == owner) {
        out.swap(0, i);
    }
    out
}

/// Feed a response (with the transport-authenticated peer that answered) or
/// a failure (`response = None`) for a fetch request id.
fn handle_fetch_response(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    fetches: &mut FetchMap,
    fetch_reqs: &mut FetchReqs,
    rel: &str,
    request_id: request_response::OutboundRequestId,
    response: Option<(PeerId, XferResponse)>,
) {
    let Some(fetch) = fetches.get_mut(rel) else { return };
    if fetch.req != Some(request_id) {
        return; // a superseded retry answering late; only the live request counts
    }
    let me = *swarm.local_peer_id();
    let (peer, response) = match response {
        Some((p, r)) => (Some(p), Some(r)),
        None => (None, None),
    };
    let genuine = |r: &XferResponse| peer.is_some_and(|p| serve_proof_ok(r, &fetch.auth, &p, &me));

    // What to do with this answer: write a piece, or give up on this candidate.
    let accepted = match response {
        Some(ref r @ XferResponse::FileChunk { size, ref hash, .. }) if genuine(r) => {
            let first = fetch.size.is_none();
            if first {
                // The first piece fixes the size; a lying peer can't make us
                // reserve more than the cap or than the disk holds.
                let fits = fetch.dest.parent().is_none_or(|d| space_for(d, size));
                if size > MAX_FILE_BYTES || !fits {
                    eprintln!("[reamesh] fetch {} refused: {size} bytes (limit or free space)", fetch.rel);
                    None
                } else {
                    fetch.size = Some(size);
                    if peer.is_some() && peer == fetch.owner {
                        fetch.expected_hash = hash.clone();
                    }
                    Some(size)
                }
            } else if fetch.size == Some(size) {
                Some(size)
            } else {
                None // the file changed size under the fetch, or a lying peer
            }
        }
        _ => None,
    };
    let Some(size) = accepted else {
        // Any other response (peer cannot serve the file, no valid proof,
        // inconsistent size) or an outright request failure (None): start
        // over with the next candidate; out of candidates, give up: the
        // extension re-requests while the file is missing.
        fetch.next_candidate();
        if fetch.peer().is_some() {
            let mut fetch = fetches.remove(rel).unwrap();
            fetch_send(swarm, fetch_reqs, &mut fetch);
            fetches.insert(rel.to_string(), fetch);
        } else {
            fetches.remove(rel);
        }
        return;
    };
    let Some(XferResponse::FileChunk { compressed, data, .. }) = response else { return };
    fetch.attempts = 0;
    let chunk = if compressed {
        match zstd_decode_bounded(&data, CHUNK_SIZE as usize) {
            Ok(d) => d,
            Err(_) => return, // corrupt/oversized; in-order request stays in flight
        }
    } else {
        data
    };
    let expected = CHUNK_SIZE.min(size.saturating_sub(fetch.written)) as usize;
    if chunk.len() != expected {
        return; // stale retry; the in-order request stays in flight
    }
    let mut write = || -> std::io::Result<bool> {
        if fetch.out.is_none() {
            if let Some(parent) = fetch.tmp.parent() {
                fs::create_dir_all(parent)?;
            }
            fetch.out = Some(fs::File::create(&fetch.tmp)?);
            fetch.written = 0;
            fetch.hasher = blake3::Hasher::new();
        }
        fetch.out.as_mut().unwrap().write_all(&chunk)?;
        fetch.hasher.update(&chunk);
        fetch.written += chunk.len() as u64;
        if fetch.written >= size {
            fetch.out = None; // close before rename
            if !fetch.expected_hash.is_empty()
                && fetch.hasher.finalize().to_hex().as_str() != fetch.expected_hash
            {
                return Err(std::io::Error::other("checksum mismatch"));
            }
            fs::rename(&fetch.tmp, &fetch.dest)?;
            return Ok(true);
        }
        Ok(false)
    };
    match write() {
        Ok(true) => {
            eprintln!("[reamesh] fetched {} ({size} bytes)", fetch.rel);
            shared.fetch_progress.lock().unwrap().finished += size;
            // Ours now: other members may fetch it from this copy too.
            shared.servable.lock().unwrap().insert(path_key(&fetch.rel));
            fetches.remove(rel);
        }
        Ok(false) => {
            let mut fetch = fetches.remove(rel).unwrap();
            fetch_send(swarm, fetch_reqs, &mut fetch);
            fetches.insert(rel.to_string(), fetch);
        }
        Err(e) => {
            eprintln!("[reamesh] fetch {} failed: {e}", fetch.rel);
            let f = fetches.remove(rel);
            if let Some(f) = f {
                let _ = fs::remove_file(&f.tmp);
            }
        }
    }
}

/// Publish our presence beacon on the session topic: name, color, focused
/// track, timeline position, view span, transport state, who we follow, the
/// selected items and the open FX window (the last two are what a follower
/// mirrors to see what this user is editing).
/// Called from the network thread's beacon timer (see `PRESENCE_INTERVAL` /
/// `PRESENCE_FAST_INTERVAL` for the cadence).
fn publish_presence(swarm: &mut Swarm<Behaviour>, shared: &Shared, topic: &gossipsub::IdentTopic) {
    let (name, color) = PROFILE.lock().unwrap().clone();
    let live = LIVE.lock().unwrap().clone();
    // The MAC proves token possession; peers only roster beacons that verify
    // (see presence_mac).
    let mac = presence_mac(
        &shared.auth_token.lock().unwrap().clone(),
        &swarm.local_peer_id().to_string(),
    );
    let mut beacon = json!({
        "name": name,
        "color": color,
        "focus": live.focus,
        "play": live.play,
        "v0": live.v0,
        "v1": live.v1,
        "playing": live.playing,
        "follow": live.follow,
        "sel": live.sel,
        "fx": live.fx,
        // This beacon is sent by the *network* thread; the main-thread
        // presence feed going quiet while it still runs is exactly
        // "REAPER isn't responding".
        "frozen": main_thread_stale(),
        "view": live.view,
        "rec": live.rec,
        "mac": mac,
    });
    if shared.talk_test.load(Ordering::Relaxed) & TALK_NONE == 0
        && let Some(session) = &*shared.talk.lock().unwrap()
    {
        beacon["talk"] = json!(session.talk().number());
        beacon["notes"] = json!(1);
    }
    let mut data = vec![TAG_PRESENCE];
    data.extend_from_slice(beacon.to_string().as_bytes());
    let _ = publish_session(swarm, shared, topic, &data);
}

/// A ping (see `TAG_MARKER`); `note` is the id of the note it announces.
fn marker_msg(swarm: &Swarm<Behaviour>, shared: &Shared, name: &str, pos: f64, note: Option<&str>) -> Vec<u8> {
    let (by, color) = PROFILE.lock().unwrap().clone();
    let mac = presence_mac(
        &shared.auth_token.lock().unwrap().clone(),
        &swarm.local_peer_id().to_string(),
    );
    let mut marker = json!({ "name": name, "pos": pos, "by": by, "color": color, "mac": mac });
    if let Some(id) = note {
        marker["note"] = json!(id);
    }
    let mut data = vec![TAG_MARKER];
    data.extend_from_slice(marker.to_string().as_bytes());
    data
}

/// Chat and notes: look who is here and publish what is due. Runs on the fast
/// timer, so changes made close together go out as one message; what gets lost
/// comes again (see `talk.rs`), so nothing is queued for a retry.
fn talk_tick(swarm: &mut Swarm<Behaviour>, shared: &Shared, topic: Option<&gossipsub::IdentTopic>) {
    let Some(session) = shared.talk.lock().unwrap().clone() else { return };
    if shared.talk_test.load(Ordering::Relaxed) & TALK_NONE != 0 {
        return;
    }
    let owner = shared.owner_peer.lock().unwrap().clone();
    let people: Vec<talk::Seen> = shared
        .peers_info
        .lock()
        .unwrap()
        .iter()
        .filter(|(_, p)| p.last_seen.elapsed() < PRESENCE_STALE)
        .map(|(id, p)| talk::Seen {
            peer: id.clone(),
            name: p.name.clone(),
            owner: *id == owner,
            talk: p.talk,
            notes: p.notes,
        })
        .collect();
    let over = matches!(shared.status.lock().unwrap().state.as_str(), "ended" | "failed");
    let (out, announce) = {
        let mut t = session.talk();
        t.see(topic.is_some() && !over, &people);
        (t.outgoing(talk_desk::now()), t.take_announce())
    };
    let Some(topic) = topic else { return };
    if let Some(msg) = out {
        let mut data = vec![TAG_TALK];
        data.extend_from_slice(msg.to_string().as_bytes());
        let _ = publish_session(swarm, shared, topic, &data);
    }
    for note in announce {
        let data = marker_msg(swarm, shared, &note.text, note.pos, Some(&note.id));
        let _ = publish_session(swarm, shared, topic, &data);
    }
}

/// A chat and notes message from `src`, the authenticated sender.
fn talk_message(shared: &Shared, src: &str, body: &[u8]) {
    let Some(session) = shared.talk.lock().unwrap().clone() else { return };
    if shared.talk_test.load(Ordering::Relaxed) != 0 {
        return;
    }
    let host = session.talk().part() == talk::Part::Host;
    // Only the host's log counts, and only the host takes changes.
    let most = if host { talk::OPS_BYTES } else { talk::LOG_BYTES };
    if body.len() > most || (!host && src != *shared.owner_peer.lock().unwrap()) {
        return;
    }
    let Ok(v) = serde_json::from_slice::<JsonValue>(body) else { return };
    match v.get("k").and_then(|k| k.as_str()) {
        Some("ops") if host => {
            let person = shared
                .peers_info
                .lock()
                .unwrap()
                .get(src)
                .filter(|p| p.last_seen.elapsed() < PRESENCE_STALE)
                .map(|p| {
                    let color = if p.color.is_empty() { default_color(src) } else { p.color.clone() };
                    (p.name.clone(), color)
                });
            session.talk().take_ops(src, person, &v, talk_desk::now(), unix_ms_now());
        }
        Some("log") if !host => {
            let settled = session.talk().take_log(&v);
            talk_desk::settled(&session, settled);
        }
        _ => {}
    }
}

fn set_status(shared: &Shared, f: impl FnOnce(&mut StatusState)) {
    f(&mut shared.status.lock().unwrap());
}

/// What a serving check decided about a requested path.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum ServeScope {
    No,
    /// Found by this peer's own manifest walk of its project folder. The walk
    /// follows the user's links (a linked sample folder), so this is served
    /// wherever the link points.
    Listed,
    /// Named by a session member (a live item, a manifest from the host):
    /// served only from inside the project folder, links that lead out of it
    /// refused.
    Contained,
}

/// `rel` under `dir` as the disk spells it. A peer whose file system ignores
/// case (macOS, Windows) can name a file in another case than its folder
/// holds, since its own disk answers either way; on a file system that
/// doesn't, such a path names nothing. So each part that doesn't exist as
/// written is looked up among its folder's entries ignoring case. From the
/// first part nothing matches, the rest is kept as written: a file about to be
/// created lands in the folder that is there, not in a second one that
/// differs only in case. A path that exists as written costs one `lstat`.
fn on_disk_path(dir: &Path, rel: &Path) -> PathBuf {
    let direct = dir.join(rel);
    if direct.symlink_metadata().is_ok() {
        return direct;
    }
    let mut out = dir.to_path_buf();
    let mut parts = rel.components();
    while let Some(part) = parts.next() {
        let exact = out.join(part);
        if exact.symlink_metadata().is_ok() {
            out = exact;
            continue;
        }
        let want = part.as_os_str().to_string_lossy().to_lowercase();
        // The smallest match, so every call picks the same one of several.
        let found = fs::read_dir(&out).ok().and_then(|entries| {
            entries
                .flatten()
                .map(|e| e.file_name())
                .filter(|name| name.to_string_lossy().to_lowercase() == want)
                .min()
        });
        match found {
            Some(name) => out.push(name),
            None => {
                out.push(part);
                out.extend(parts.by_ref());
            }
        }
    }
    out
}

/// Open `full` for serving: a regular file (never a device, pipe or folder),
/// and for `contained`, one whose real location is inside `dir`.
fn open_served(dir: &Path, full: &Path, contained: bool) -> std::io::Result<fs::File> {
    if contained {
        let root = fs::canonicalize(dir)?;
        if !fs::canonicalize(full)?.starts_with(&root) {
            return Err(std::io::Error::other("outside the project folder"));
        }
    }
    // Checked before opening: opening a FIFO would block the event loop.
    if !fs::metadata(full)?.is_file() {
        return Err(std::io::Error::other("not a regular file"));
    }
    let f = fs::File::open(full)?;
    if !f.metadata()?.is_file() {
        return Err(std::io::Error::other("not a regular file"));
    }
    Ok(f)
}

/// Handler for transfer requests. Every request carries the session access
/// token, checked against `auth_token` (empty = open session) before anything
/// is served. `Manifest` is owner-only; `File` is served by every peer that
/// has a project copy (which powers both the windowed initial download and
/// mid-session media fetch), limited to the paths `may_serve` admits and
/// never a file the manifest walk skips (dotfiles, backups, peak caches,
/// transfer temps). Project text chunks are returned zstd-compressed.
fn serve_xfer(
    hosting: Option<&Hosting>,
    serve_dir: Option<&Path>,
    auth_token: &str,
    me: &PeerId,
    requester: &PeerId,
    banned: bool,
    req: &XferRequest,
    may_serve: &dyn Fn(&str) -> ServeScope,
) -> XferResponse {
    // A banned peer gets a distinct answer (a probe/join reports "banned",
    // not "wrong password"), and it gets it whether or not it still holds
    // the right token: the ban outranks the passphrase.
    if banned {
        return XferResponse::Error {
            message: BANNED_MESSAGE.into(),
        };
    }
    let presented = match req {
        XferRequest::Manifest { auth } | XferRequest::File { auth, .. } => auth.as_str(),
        // Answered by the network task itself, which holds the announce.
        XferRequest::Announce => {
            return XferResponse::Error { message: "no session announced here".into() };
        }
    };
    let expected = xfer_proof(auth_token, PROOF_REQUEST, requester, me);
    if !ct_eq(presented.as_bytes(), expected.as_bytes()) {
        return XferResponse::Error {
            message: "wrong or missing session passphrase".into(),
        };
    }
    match req {
        XferRequest::File { path, offset, .. } => {
            let Some(dir) = serve_dir else {
                return XferResponse::Error {
                    message: "no project copy to serve from".into(),
                };
            };
            let Some(rel) = safe_relative_path(path) else {
                return XferResponse::Error {
                    message: format!("unsafe path: {path}"),
                };
            };
            let scope = if path.split('/').any(skip_in_manifest) {
                ServeScope::No
            } else {
                may_serve(path)
            };
            if scope == ServeScope::No {
                return XferResponse::Error {
                    message: format!("not part of this session: {path}"),
                };
            }
            let full = on_disk_path(dir, &rel);
            let compress = is_compressible(path);
            let read = || -> std::io::Result<(u64, bool, Vec<u8>)> {
                let mut f = open_served(dir, &full, scope == ServeScope::Contained)?;
                let size = f.metadata()?.len();
                f.seek(SeekFrom::Start(*offset))?;
                let want = CHUNK_SIZE.min(size.saturating_sub(*offset)) as usize;
                let mut buf = vec![0u8; want];
                f.read_exact(&mut buf)?;
                if compress {
                    // Level 1: this runs synchronously in the serving peer's
                    // network event loop, once per chunk: throughput over
                    // ratio (.rpp text still shrinks ~8x).
                    if let Ok(z) = zstd::encode_all(&buf[..], 1) {
                        return Ok((size, true, z));
                    }
                }
                Ok((size, false, buf))
            };
            match read() {
                Ok((size, compressed, data)) => {
                    // The owner vouches for the bytes with its manifest hash
                    // while the file still has the size it was hashed at.
                    let key = path_key(path);
                    let hash = hosting
                        .and_then(|h| h.files.iter().find(|f| f.size == size && path_key(&f.path) == key))
                        .map(|f| f.hash.clone())
                        .unwrap_or_default();
                    XferResponse::FileChunk {
                        size,
                        compressed,
                        data,
                        hash,
                        proof: xfer_proof(auth_token, PROOF_SERVE, me, requester),
                    }
                }
                Err(e) => XferResponse::Error {
                    message: format!("read {path}: {e}"),
                },
            }
        }
        XferRequest::Manifest { .. } => match hosting {
            Some(h) => XferResponse::Manifest {
                session_id: h.session_id.clone(),
                session_name: h.session_name.clone(),
                project_file: h.project_file.clone(),
                files: h.files.clone(),
                meta: relay::meta_with_notices(&h.meta, &h.relays),
                host_proof: xfer_proof(auth_token, PROOF_HOST, me, requester),
            },
            None => XferResponse::Error {
                message: "not hosting".into(),
            },
        },
        XferRequest::Announce => unreachable!("answered above"),
    }
}

/// The refusal a banned peer gets from every serving peer, and the status
/// message its own join fails with. The extension maps it to a stable code;
/// a probe maps it to reason "banned".
const BANNED_MESSAGE: &str = "banned from this session by the host";

/// Owner-side proposal admission under the soft editing lock. A field is
/// admitted (and `proposer` becomes/refreshes its lock holder) unless someone
/// else currently holds it: i.e. the proposer is the active editor, or the
/// field is free. A field a different peer holds is rejected; the proposer's
/// own lock broadcast will snap it back. `proposer` is the authenticated
/// gossipsub source. Returns the update to re-broadcast.
fn admit_proposal(shared: &Shared, payload: &[u8], proposer: &str) -> Option<Vec<u8>> {
    let envelope: JsonValue = serde_json::from_slice(payload).ok()?;
    // Gate live edits on the session token, exactly as file serving is gated in
    // serve_xfer: subscribing to the (publicly-announced) session topic must
    // not by itself authorize writing to the authoritative doc.
    let presented = envelope.get("auth").and_then(|v| v.as_str()).unwrap_or("");
    let expected = shared.auth_token.lock().unwrap().clone();
    if !ct_eq(presented.as_bytes(), expected.as_bytes()) {
        eprintln!("[reamesh] proposal rejected: wrong or missing session token");
        return None;
    }
    let mut parsed = envelope.get("cs")?.clone();
    // Replay guard: a proposal must be newer than the last one admitted from
    // this proposer. gossipsub's duplicate cache forgets a message after a
    // couple of minutes, after which any topic member could re-forward a
    // captured (still validly signed and sealed) proposal as that client's edit.
    let seq = envelope.get("seq").and_then(|v| v.as_u64()).unwrap_or(0);
    {
        let mut seqs = shared.proposal_seqs.lock().unwrap();
        let last = seqs.get(proposer).copied().unwrap_or(0);
        if seq <= last {
            eprintln!("[reamesh] proposal from {proposer} rejected: sequence {seq} not after {last}");
            return None;
        }
        seqs.insert(proposer.to_string(), seq);
    }

    let mut ds = shared.doc.lock().unwrap();
    // Only known fields, in the shape and size capture produces, and no marker
    // list that brings in a new action marker (see `limits::sanitize_proposal`).
    let current_markers = doc_field(&ds.doc, PROJECT_ROOT, "project", "markers");
    let dropped =
        limits::sanitize_proposal(&mut parsed, current_markers.as_ref().and_then(|v| v.as_str()));
    if dropped > 0 {
        eprintln!("[reamesh] proposal from {proposer}: dropped {dropped} malformed or unknown field(s)");
    }
    // Third line of the placeholder guard (after the extension's diff pinning
    // and the client's push_local check): a chunk that would blank a media
    // source out of an item is refused here too, so no client build, however
    // broken, can ever strip media from the host's project.
    reject_media_blanking(&mut parsed, |id| doc_field(&ds.doc, ITEMS_ROOT, id, "chunk"), proposer);
    reject_unsafe_media_paths(&mut parsed, proposer);
    let now = Instant::now();
    let mut admitted = JsonMap::new();
    for section in SECTIONS {
        let Some(entities) = parsed.get(section).and_then(|v| v.as_object()) else {
            continue;
        };
        let mut sec_out = JsonMap::new();
        for (id, fields) in entities {
            let Some(fields) = fields.as_object() else { continue };
            let mut keep = Fields::new();
            for (key, value) in fields {
                let fk = (section.to_string(), id.clone(), key.clone());
                match lock_holder(&mut ds.locks, &fk, now) {
                    Some(h) if h != proposer => {
                        eprintln!(
                            "[reamesh] proposal for {section}/{id}.{key} rejected (held by {h})"
                        );
                    }
                    _ => {
                        // Free or already the proposer's: grant + refresh.
                        ds.locks.insert(
                            fk,
                            Lock { holder: proposer.to_string(), touched: now },
                        );
                        keep.insert(key.clone(), value.clone());
                    }
                }
            }
            if !keep.is_empty() {
                sec_out.insert(id.clone(), JsonValue::Object(keep));
            }
        }
        if !sec_out.is_empty() {
            admitted.insert(section.to_string(), JsonValue::Object(sec_out));
        }
    }
    if admitted.is_empty() {
        return None;
    }
    let update = apply_changeset_to_doc(&mut ds, &JsonValue::Object(admitted))?;
    // Deliberately no last_state re-baseline: the admitted change must
    // surface from the owner's next drain_remote so its REAPER applies it.
    shared.dirty.store(true, Ordering::SeqCst);
    Some(update)
}

/// Owner: publish the editing-lock table when the live set changed (an
/// acquisition or a lapse), so peers can mark held items and snap a rejected
/// edit back at once. Called right after every admitted edit, and as a
/// `heartbeat` from the periodic tick, which also keeps resending while locks
/// are live (a dropped packet self-heals) and for a few ticks after the set
/// empties (a dropped "released" can't leave a mark stuck). `peer_locks`
/// doubles as the owner's last-broadcast cache (the owner never receives a
/// lock table: only clients do).
fn publish_locks(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    topic: &gossipsub::IdentTopic,
    resend: &mut i32,
    heartbeat: bool,
) {
    let live = {
        let mut ds = shared.doc.lock().unwrap();
        live_locks(&mut ds.locks, Instant::now())
    };
    let current: HashMap<FieldKey, String> = live.iter().cloned().collect();
    let current_empty = current.is_empty();
    let changed = {
        let mut last = shared.peer_locks.lock().unwrap();
        if *last != current {
            *last = current;
            true
        } else {
            false
        }
    };
    if !current_empty {
        *resend = 4;
    } else if heartbeat {
        *resend = (*resend - 1).max(0);
    }
    if changed || (heartbeat && *resend > 0) {
        let mut data = vec![TAG_LOCKS];
        data.extend_from_slice(&lock_table_json(&live, next_ctl_seq(shared)));
        let _ = publish_session(swarm, shared, topic, &data);
    }
}

/// Publish one tagged message on the session topic, compressing it when it is
/// large (see `TAG_COMPRESSED`) and then sealing it when the session is
/// passphrase-protected (see `TAG_SEALED`). Every session-topic
/// publish goes through here so no message class can leak plaintext by
/// accident. Returns whether the publish succeeded: callers use a failure to
/// queue a retry / full sync exactly as they did with a raw publish. Callers
/// keep (and retry with) the *plaintext* tagged message; each attempt is
/// sealed fresh with a new nonce.
fn publish_session(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    topic: &gossipsub::IdentTopic,
    tagged: &[u8],
) -> bool {
    // Receivers refuse to inflate past this, so don't send it at all (the
    // on-wire cap, MAX_GOSSIP_MESSAGE, is gossipsub's to enforce below).
    if tagged.len() > MAX_INFLATED_GOSSIP {
        eprintln!(
            "[reamesh] session message too large ({} bytes); not sent",
            tagged.len()
        );
        return false;
    }
    // Compress, then seal: ciphertext is incompressible.
    let packed = compress_session_msg(tagged);
    let data = match gossip_key(&shared.auth_token.lock().unwrap()) {
        Some(key) => {
            let sender = swarm.local_peer_id().to_string();
            match seal_session_msg(&key, &packed, &sender) {
                Some(sealed) => sealed,
                None => return false,
            }
        }
        None => packed.into_owned(),
    };
    swarm
        .behaviour_mut()
        .gossipsub
        .publish(topic.clone(), data)
        .is_ok()
}

/// Whether `publish_session` could ever send this message: one over the size
/// limits fails every time, and queued it would hold up what waits behind it.
fn session_msg_fits(tagged: &[u8]) -> bool {
    // What sealing adds: tag, nonce, authentication tag.
    const SEAL_OVERHEAD: usize = 1 + SEAL_NONCE_LEN + 16;
    tagged.len() <= MAX_INFLATED_GOSSIP
        && compress_session_msg(tagged).len() + SEAL_OVERHEAD <= MAX_GOSSIP_MESSAGE
}

/// Publish what is queued, oldest first; what fails again stays queued.
/// Proposals never overtake each other: the owner refuses one that is older
/// than the last it admitted (see `admit_proposal`).
fn flush_retries(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    topic: &gossipsub::IdentTopic,
    retry_pubs: &mut Vec<Vec<u8>>,
) {
    let mut held = false;
    for data in std::mem::take(retry_pubs) {
        let proposal = data.first() == Some(&TAG_PROPOSAL);
        if (proposal && held) || !publish_session(swarm, shared, topic, &data) {
            held |= proposal;
            retry_pubs.push(data);
        }
    }
}

/// The 'B' ban-table message for `live` (peer id strings), stamped with the
/// owner's control sequence `seq`.
fn ban_table_msg(live: &HashSet<String>, seq: u64) -> Vec<u8> {
    let mut ids: Vec<&String> = live.iter().collect();
    ids.sort();
    let mut data = vec![TAG_BANS];
    data.extend_from_slice(json!({ "bans": ids, "seq": seq }).to_string().as_bytes());
    data
}

/// The ban table for a peer that is (back) in the session, with the next retries.
fn queue_ban_table(shared: &Shared, retry_pubs: &mut Vec<Vec<u8>>) {
    let live = shared.banned.lock().unwrap().clone();
    if !live.is_empty() && retry_pubs.len() < 256 {
        retry_pubs.push(ban_table_msg(&live, next_ctl_seq(shared)));
    }
}

/// Bring gossipsub's blacklist in line with `want`: newly banned peers are
/// blacklisted (their messages rejected, their future connections ignored by
/// gossipsub), peers no longer banned are released. `current` tracks what is
/// blacklisted now.
fn sync_blacklist(
    swarm: &mut Swarm<Behaviour>,
    current: &mut HashSet<PeerId>,
    want: &HashSet<String>,
) {
    let want: HashSet<PeerId> = want.iter().filter_map(|s| s.parse().ok()).collect();
    for p in current.difference(&want) {
        swarm.behaviour_mut().gossipsub.remove_blacklisted_peer(p);
        swarm.behaviour_mut().lobby.inner_mut().remove_blacklisted_peer(p);
    }
    for p in want.difference(current) {
        swarm.behaviour_mut().gossipsub.blacklist_peer(p);
        swarm.behaviour_mut().lobby.inner_mut().blacklist_peer(p);
    }
    *current = want;
}

/// A LAN peer (mDNS, a nearby hint) is an explicit peer of both gossip
/// instances: its announces flow at once and its session messages are always
/// forwarded to it.
fn add_explicit_both(swarm: &mut Swarm<Behaviour>, peer: &PeerId) {
    swarm.behaviour_mut().gossipsub.add_explicit_peer(peer);
    swarm.behaviour_mut().lobby.inner_mut().add_explicit_peer(peer);
}

fn remove_explicit_both(swarm: &mut Swarm<Behaviour>, peer: &PeerId) {
    swarm.behaviour_mut().gossipsub.remove_explicit_peer(peer);
    swarm.behaviour_mut().lobby.inner_mut().remove_explicit_peer(peer);
}

/// An in-flight ticket join/check: dialing + waiting for the pinned owner's
/// announce (see Command::JoinTicket and the tick handling).
struct PendingJoin {
    info: TicketInfo,
    passphrase: String,
    probe_only: bool,
    started: Instant,
    last_dial: Instant,
    /// Set once the transport handshake to the pinned host completes. Until it
    /// does, TICKET_CONNECT_TIMEOUT fast-fails an unreachable host; after it
    /// does, the host is alive and gets the full TICKET_JOIN_TIMEOUT to
    /// announce.
    connected: bool,
    /// When the relay circuits were last dialed (None = not yet).
    relays_dialed: Option<Instant>,
}

impl PendingJoin {
    /// How long the host may take to accept a connection at all: a relayed
    /// path (dial the relay, then the circuit, then noise through it) gets
    /// more time than a direct dial.
    fn connect_timeout(&self) -> Duration {
        if self.info.relays.is_empty() { TICKET_CONNECT_TIMEOUT } else { TICKET_RELAY_CONNECT_TIMEOUT }
    }

    fn join_timeout(&self) -> Duration {
        self.connect_timeout() + (TICKET_JOIN_TIMEOUT - TICKET_CONNECT_TIMEOUT)
    }
}

/// A ticket join dials the host's direct addresses first and adds the relay
/// circuits once those haven't connected within this long (at once when the
/// link names none): a LAN or VPN route is faster and costs the relay nothing.
const RELAY_FALLBACK_AFTER: Duration = Duration::from_secs(3);
/// How often the circuits are re-dialed while the join waits.
const RELAY_REDIAL: Duration = Duration::from_secs(8);
/// `TICKET_CONNECT_TIMEOUT` for a link that names relays.
const TICKET_RELAY_CONNECT_TIMEOUT: Duration = Duration::from_secs(25);

/// Dial the host through every relay its link names. A separate dial from the
/// direct one (which may still be waiting out an unreachable address), so it
/// must not wait for that dial to end.
fn dial_ticket_relays(swarm: &mut Swarm<Behaviour>, info: &TicketInfo) {
    let addrs = info.circuit_addrs();
    if addrs.is_empty() {
        return;
    }
    swarm.behaviour_mut().gossipsub.add_explicit_peer(&info.peer);
    for a in &addrs {
        swarm.add_peer_address(info.peer, a.clone());
    }
    eprintln!("[reamesh] ticket: dialing {} through {} relay address(es)", info.peer, addrs.len());
    if let Err(e) = swarm.dial(
        DialOpts::peer_id(info.peer)
            .addresses(addrs)
            .condition(libp2p::swarm::dial_opts::PeerCondition::Disconnected)
            .build(),
    ) {
        eprintln!("[reamesh] ticket relay dial: {e}");
    }
}

/// Whether a connection runs through a relay circuit.
fn endpoint_relayed(endpoint: &libp2p::core::ConnectedPoint) -> bool {
    match endpoint {
        libp2p::core::ConnectedPoint::Dialer { address, .. } => relay::is_relayed(None, address),
        libp2p::core::ConnectedPoint::Listener { local_addr, send_back_addr } => {
            relay::is_relayed(Some(local_addr), send_back_addr)
        }
    }
}

// ---------- host side: relay reservations ----------

/// Where a hosting run stands with one of its relays.
#[derive(Debug)]
enum RelayPhase {
    /// Waiting for `retry_at` (or never tried yet).
    Idle,
    Dialing { since: Instant },
    /// Connected; the auth proof is out.
    Authing { req: request_response::OutboundRequestId, since: Instant },
    /// Key accepted; the reservation is out on this listener.
    Reserving { listener: libp2p::core::transport::ListenerId, since: Instant },
    /// The relay holds a circuit slot for us: guests can come in through it.
    Reserved { listener: libp2p::core::transport::ListenerId },
    /// Refused for a reason a retry can't fix (a wrong or banned key, not a
    /// ReaMesh relay): left alone until the next hosting run.
    Refused,
}

/// One configured relay during a hosting run. Lost reservations (the relay
/// restarted, our network changed, the connection died) come back on their
/// own: `RELAY_BACKOFF_MIN`, doubling to `RELAY_BACKOFF_MAX`, reset once a
/// reservation is accepted. The peer id is pinned in the invite link, so a
/// re-reservation keeps every link valid.
struct RelaySlot {
    code: relay::RelayCode,
    phase: RelayPhase,
    retry_at: Instant,
    backoff: Duration,
    /// The relay's name for our key, from its auth answer.
    key_label: String,
    /// Why the last attempt failed ("" = it didn't).
    reason: &'static str,
    /// Consecutive ping timeouts to the relay (a dead path the OS hasn't
    /// noticed yet, e.g. after a network change).
    ping_misses: u32,
    /// The request asking how the relay stands, out and held by the relay until
    /// its answer changes, and that answer's `rev`.
    info_req: Option<request_response::OutboundRequestId>,
    info_rev: u64,
    info_next: Instant,
    /// The relay doesn't know the info protocol: don't ask again.
    info_unsupported: bool,
    /// The address our connection to it runs over.
    connected: Option<Multiaddr>,
    /// When the relay said it is going away.
    stopping_at: Option<Instant>,
    /// This relay's session list, and our entry on it.
    listing: relay_list::HostListing,
}

const RELAY_BACKOFF_MIN: Duration = Duration::from_secs(2);
const RELAY_BACKOFF_MAX: Duration = Duration::from_secs(60);
/// A relay at capacity is asked again more slowly.
const RELAY_FULL_BACKOFF: Duration = Duration::from_secs(30);
/// Each step (dial, auth, reservation) may take this long.
const RELAY_STEP_TIMEOUT: Duration = Duration::from_secs(15);
/// Ping timeouts in a row after which the relay connection is dropped (and
/// re-established).
const RELAY_PING_MISSES: u32 = 3;
/// A pause between two answers of a relay, in case its answers keep changing.
const RELAY_INFO_GAP: Duration = Duration::from_secs(5);
/// How soon to ask again after a request failed.
const RELAY_INFO_RETRY: Duration = Duration::from_secs(30);
/// After the relay said it is going away, losing it is no surprise for this long.
const RELAY_PAUSE_CALM: Duration = Duration::from_secs(10 * 60);

impl RelaySlot {
    fn new(code: relay::RelayCode) -> Self {
        Self {
            code,
            phase: RelayPhase::Idle,
            retry_at: Instant::now(),
            backoff: RELAY_BACKOFF_MIN,
            key_label: String::new(),
            reason: "",
            ping_misses: 0,
            info_req: None,
            info_rev: 0,
            info_next: Instant::now(),
            info_unsupported: false,
            connected: None,
            stopping_at: None,
            listing: relay_list::HostListing::new(),
        }
    }

    fn peer(&self) -> PeerId {
        self.code.addr.peer
    }

    /// Back to Idle after a failure, with the backoff for `reason`.
    fn fail(&mut self, reason: &'static str) {
        eprintln!("[reamesh] relay {}: {reason}", self.code.addr.host());
        self.reason = reason;
        self.ping_misses = 0;
        if matches!(reason, "bad_key" | "banned" | "not_relay" | "expired") {
            self.phase = RelayPhase::Refused;
            return;
        }
        let wait = if reason == "full" { self.backoff.max(RELAY_FULL_BACKOFF) } else { self.backoff };
        self.retry_at = Instant::now() + wait;
        self.backoff = (self.backoff * 2).min(RELAY_BACKOFF_MAX);
        self.phase = RelayPhase::Idle;
    }

    fn status(&self) -> JsonValue {
        let state = match self.phase {
            RelayPhase::Reserved { .. } => "reserved",
            RelayPhase::Refused => "refused",
            RelayPhase::Idle if !self.reason.is_empty() => "retrying",
            _ => "connecting",
        };
        // Announced by the relay itself, so not a problem to report.
        let paused = state != "reserved"
            && state != "refused"
            && self.stopping_at.is_some_and(|t| t.elapsed() < RELAY_PAUSE_CALM);
        json!({
            "peer": self.peer().to_string(),
            "label": if self.key_label.is_empty() { self.code.label.clone() } else { self.key_label.clone() },
            "host": self.code.addr.host(),
            "state": state,
            "reason": if paused { "paused" } else { self.reason },
        })
    }
}

fn publish_relay_status(slots: &[RelaySlot]) {
    relay::set_status(JsonValue::Array(slots.iter().map(RelaySlot::status).collect()));
}

fn relay_send_info(swarm: &mut Swarm<Behaviour>, slot: &mut RelaySlot) {
    let me = *swarm.local_peer_id();
    let proof = relay::auth_proof(&slot.code.key, &slot.peer(), &me).to_vec();
    let req = relay::InfoRequest { proof, rev: slot.info_rev };
    slot.info_req = Some(swarm.behaviour_mut().relay_info.send_request(&slot.peer(), req));
}

/// The relay answered: file it, and take a changed address along.
fn relay_on_info(
    slots: &mut [RelaySlot],
    req: request_response::OutboundRequestId,
    resp: Result<relay::InfoResponse, bool>,
) {
    let Some(slot) = slots.iter_mut().find(|s| s.info_req == Some(req)) else { return };
    slot.info_req = None;
    match resp {
        Ok(r) => {
            let r = r.sanitized();
            slot.info_rev = if r.ok { r.rev } else { 0 };
            slot.info_next = Instant::now() + RELAY_INFO_GAP;
            if r.stopping {
                slot.stopping_at = Some(Instant::now());
            }
            let new = r.ok.then(|| r.updated_addr(&slot.code.addr, slot.connected.as_ref(), loopback_only())).flatten();
            let new_code = new.map(|addr| {
                slot.code.addr = addr;
                slot.code.encode()
            });
            relay::set_info(&slot.peer(), relay::info_json(&r, new_code));
        }
        Err(true) => {
            slot.info_unsupported = true;
            relay::set_info_outdated(&slot.peer());
        }
        Err(false) => slot.info_next = Instant::now() + RELAY_INFO_RETRY,
    }
}

fn relay_send_auth(swarm: &mut Swarm<Behaviour>, slot: &mut RelaySlot) {
    let me = *swarm.local_peer_id();
    let proof = relay::auth_proof(&slot.code.key, &slot.peer(), &me).to_vec();
    let req = swarm.behaviour_mut().relay_auth.send_request(&slot.peer(), relay::AuthRequest { proof });
    slot.phase = RelayPhase::Authing { req, since: Instant::now() };
}

/// Drive every slot one step: start what is due, time out what hangs.
fn relay_tick(swarm: &mut Swarm<Behaviour>, slots: &mut [RelaySlot]) {
    let now = Instant::now();
    for slot in slots.iter_mut() {
        if matches!(slot.phase, RelayPhase::Reserved { .. })
            && slot.info_req.is_none()
            && !slot.info_unsupported
            && now >= slot.info_next
        {
            relay_send_info(swarm, slot);
        }
        match slot.phase {
            RelayPhase::Idle if now >= slot.retry_at => {
                if swarm.is_connected(&slot.peer()) {
                    relay_send_auth(swarm, slot);
                } else {
                    let opts = DialOpts::peer_id(slot.peer())
                        .addresses(slot.code.addr.dial_addrs())
                        .condition(libp2p::swarm::dial_opts::PeerCondition::DisconnectedAndNotDialing)
                        .build();
                    match swarm.dial(opts) {
                        Ok(()) => slot.phase = RelayPhase::Dialing { since: now },
                        Err(e) => {
                            eprintln!("[reamesh] relay dial: {e}");
                            slot.fail("unreachable");
                        }
                    }
                }
            }
            RelayPhase::Dialing { since } if now.duration_since(since) > RELAY_STEP_TIMEOUT => {
                slot.fail("unreachable")
            }
            RelayPhase::Authing { since, .. } if now.duration_since(since) > RELAY_STEP_TIMEOUT => {
                slot.fail("timeout")
            }
            RelayPhase::Reserving { listener, since } if now.duration_since(since) > RELAY_STEP_TIMEOUT => {
                swarm.remove_listener(listener);
                slot.fail("timeout");
            }
            _ => {}
        }
    }
}

/// Our session's entry for one relay, unsigned: what the host says about it.
/// No file name (it doesn't belong on a list) and no direct address: the ticket
/// names only this relay, so the host's IP stays hidden until someone joins.
fn relay_entry(
    announce: &JsonValue,
    h: &Hosting,
    relay_addr: &relay::RelayAddr,
) -> Option<String> {
    let get = |k: &str| announce.get(k).and_then(|x| x.as_str()).unwrap_or("").to_string();
    let extra = TicketExtra { auth: h.auth, secret: h.open_secret.clone(), relays: vec![relay_addr.clone()] };
    let owner = get("owner");
    let entry = reamesh_relay_proto::sessions::SessionEntry {
        v: reamesh_relay_proto::sessions::SessionEntry::VERSION,
        relay: relay_addr.peer.to_string(),
        session_id: h.session_id.clone(),
        session_name: h.session_name.clone(),
        owner_name: get("owner_name"),
        owner_color: get("owner_color"),
        auth: h.auth,
        salt: h.salt.clone(),
        files: announce.get("files").and_then(|x| x.as_u64()).unwrap_or(0),
        bytes: announce.get("bytes").and_then(|x| x.as_u64()).unwrap_or(0),
        proto: PROTO,
        ver: VERSION.to_string(),
        ticket: encode_ticket(&h.session_id, &h.session_name, &owner, &[], 0, 0, &extra),
        owner,
        extra: Default::default(),
    };
    relay_list::entry_json(&entry)
}

/// The session list side of each reservation: ask whether the relay keeps a
/// list (and keep asking, so `reamesh-relay list on` reaches a running session),
/// and bring our entry in line with what the user chose.
fn relay_list_tick(
    swarm: &mut Swarm<Behaviour>,
    identity: &libp2p::identity::Keypair,
    slots: &mut [RelaySlot],
    announce: Option<&JsonValue>,
    hosting: Option<&Hosting>,
) {
    let me = *swarm.local_peer_id();
    let now = Instant::now();
    for slot in slots.iter_mut() {
        if !matches!(slot.phase, RelayPhase::Reserved { .. }) {
            slot.listing.reservation_lost();
            continue;
        }
        if slot.listing.query_due(now) {
            let proof = relay::auth_proof(&slot.code.key, &slot.peer(), &me).to_vec();
            let req = reamesh_relay_proto::sessions::SessionsRequest { proof, rev: slot.listing.rev() };
            let id = swarm.behaviour_mut().relay_sessions.send_request(&slot.peer(), req);
            slot.listing.query_sent(id, now);
        }
        let entry = match (announce, hosting) {
            (Some(a), Some(h)) => relay_entry(a, h, &slot.code.addr),
            _ => None,
        };
        let Some(what) = slot.listing.publish_due(&slot.peer(), entry, now) else { continue };
        match relay_list::publish_request(identity, &slot.code, &me, what.as_deref()) {
            Some(req) => {
                let id = swarm.behaviour_mut().relay_publish.send_request(&slot.peer(), req);
                slot.listing.publish_sent(id, what);
            }
            None => slot.listing.publish_too_large(),
        }
    }
}

/// A (direct) connection to a relay peer came up: authenticate if we were
/// waiting for it.
fn relay_on_connected(swarm: &mut Swarm<Behaviour>, slots: &mut [RelaySlot], peer: &PeerId, addr: &Multiaddr) {
    for slot in slots.iter_mut().filter(|s| s.peer() == *peer) {
        slot.connected = Some(addr.clone());
        if matches!(slot.phase, RelayPhase::Dialing { .. }) {
            relay_send_auth(swarm, slot);
        }
    }
}

/// The relay answered our proof: reserve on success.
fn relay_on_auth(
    swarm: &mut Swarm<Behaviour>,
    slots: &mut [RelaySlot],
    req: request_response::OutboundRequestId,
    resp: Result<relay::AuthResponse, &'static str>,
) {
    let Some(slot) = slots
        .iter_mut()
        .find(|s| matches!(s.phase, RelayPhase::Authing { req: r, .. } if r == req))
    else {
        return;
    };
    match resp {
        Ok(r) if r.ok => {
            slot.key_label = limits::clip(r.key_label.as_deref().unwrap_or(""), 64);
            // The reservation rides the connection we just authenticated
            // (the relay client reuses a direct connection to the relay).
            let base = slot.code.addr.dial_addrs().into_iter().next();
            let Some(base) = base else { return slot.fail("unreachable") };
            let addr = base.with(Protocol::P2p(slot.peer())).with(Protocol::P2pCircuit);
            match swarm.listen_on(addr) {
                Ok(listener) => slot.phase = RelayPhase::Reserving { listener, since: Instant::now() },
                Err(e) => {
                    eprintln!("[reamesh] relay listen: {e}");
                    slot.fail("refused");
                }
            }
        }
        Ok(r) => {
            let reason = relay::refusal_reason(&r);
            slot.fail(reason);
            // Why it is full or who to ask about an expired key: worth one
            // question while the connection is up.
            if matches!(reason, "full" | "expired") && slot.info_req.is_none() && !slot.info_unsupported {
                slot.info_rev = 0;
                relay_send_info(swarm, slot);
            }
        }
        Err(reason) => slot.fail(reason),
    }
}

/// The relay accepted (or renewed) our reservation.
fn relay_on_reserved(slots: &mut [RelaySlot], relay_peer: &PeerId) {
    for slot in slots.iter_mut().filter(|s| s.peer() == *relay_peer) {
        if let RelayPhase::Reserving { listener, .. } | RelayPhase::Reserved { listener } = slot.phase {
            if !matches!(slot.phase, RelayPhase::Reserved { .. }) {
                eprintln!("[reamesh] relay {}: reserved", slot.code.addr.host());
            }
            slot.phase = RelayPhase::Reserved { listener };
            slot.backoff = RELAY_BACKOFF_MIN;
            slot.reason = "";
            slot.stopping_at = None;
        }
    }
}

/// A relay listener ended: the reservation was refused or lost.
fn relay_on_listener_closed(slots: &mut [RelaySlot], id: libp2p::core::transport::ListenerId) {
    for slot in slots.iter_mut() {
        match slot.phase {
            RelayPhase::Reserving { listener, .. } if listener == id => slot.fail("refused"),
            RelayPhase::Reserved { listener } if listener == id => slot.fail("lost"),
            _ => {}
        }
    }
}

/// The last connection to a relay peer closed.
fn relay_on_disconnected(swarm: &mut Swarm<Behaviour>, slots: &mut [RelaySlot], peer: &PeerId) {
    for slot in slots.iter_mut().filter(|s| s.peer() == *peer) {
        match slot.phase {
            RelayPhase::Reserving { listener, .. } | RelayPhase::Reserved { listener } => {
                swarm.remove_listener(listener);
                slot.fail("lost");
            }
            RelayPhase::Authing { .. } => slot.fail("lost"),
            _ => {}
        }
    }
}

/// Our network changed (an interface came or went): every relay path is
/// suspect, so drop the relay connections and re-reserve right away.
fn relay_on_network_change(swarm: &mut Swarm<Behaviour>, slots: &mut [RelaySlot]) {
    for slot in slots.iter_mut() {
        if matches!(slot.phase, RelayPhase::Refused) {
            continue;
        }
        let _ = swarm.disconnect_peer_id(slot.peer());
        if let RelayPhase::Reserving { listener, .. } | RelayPhase::Reserved { listener } = slot.phase {
            swarm.remove_listener(listener);
        }
        slot.phase = RelayPhase::Idle;
        slot.backoff = RELAY_BACKOFF_MIN;
        slot.retry_at = Instant::now();
    }
}

/// The set of our non-loopback interface IPs, to notice a network change.
fn interface_ips() -> Vec<IpAddr> {
    let mut v: Vec<IpAddr> = if_addrs::get_if_addrs()
        .unwrap_or_default()
        .into_iter()
        .filter(|i| !i.is_loopback())
        .map(|i| i.ip())
        .collect();
    v.sort();
    v
}

/// Most addresses one hint may name, and how soon the same address may be
/// dialed again from a hint. A Bluetooth advertisement is readable by anyone
/// nearby, so the hint path must not turn into "make every lobby dial
/// whatever I advertise as often as I like".
const HINT_MAX_ADDRS: usize = 8;
const HINT_REDIAL: Duration = Duration::from_secs(15);

/// Our non-loopback interface networks as (address, prefix mask) pairs.
fn local_subnets() -> Vec<(std::net::IpAddr, std::net::IpAddr)> {
    if_addrs::get_if_addrs()
        .unwrap_or_default()
        .into_iter()
        .filter(|i| !i.is_loopback())
        .filter_map(|i| match i.addr {
            if_addrs::IfAddr::V4(a) => Some((a.ip.into(), a.netmask.into())),
            if_addrs::IfAddr::V6(a) => Some((a.ip.into(), a.netmask.into())),
        })
        .collect()
}

/// Whether `ip` lies in one of `subnets` without being one of our own
/// addresses. Unspecified, loopback, multicast and broadcast never pass.
fn in_local_subnet(ip: std::net::IpAddr, subnets: &[(std::net::IpAddr, std::net::IpAddr)]) -> bool {
    use std::net::IpAddr;
    if ip.is_unspecified() || ip.is_loopback() || ip.is_multicast() {
        return false;
    }
    if let IpAddr::V4(v4) = ip
        && v4.is_broadcast()
    {
        return false;
    }
    subnets.iter().any(|(net, mask)| match (ip, net, mask) {
        (IpAddr::V4(a), IpAddr::V4(n), IpAddr::V4(m)) => {
            let (a, n, m) = (u32::from(a), u32::from(*n), u32::from(*m));
            // A host route (/32) is no subnet to share; nor is our own address
            // or the network's broadcast address.
            m != u32::MAX && a & m == n & m && a != n && a | m != u32::MAX
        }
        (IpAddr::V6(a), IpAddr::V6(n), IpAddr::V6(m)) => {
            let (a, n, m) = (u128::from(a), u128::from(*n), u128::from(*m));
            m != u128::MAX && a & m == n & m && a != n
        }
        _ => false,
    })
}

/// Dialable addresses from a nearby-host hint (see `Reamesh::dial_hint`):
/// each IP in our own subnets, expanded to its TCP and QUIC address. Malformed
/// input, foreign subnets and zero ports yield nothing.
fn hint_addrs(json: &str, subnets: &[(std::net::IpAddr, std::net::IpAddr)]) -> Vec<Multiaddr> {
    let Ok(v) = serde_json::from_str::<JsonValue>(json) else { return Vec::new() };
    let port = |k: &str| {
        v.get(k).and_then(|p| p.as_u64()).filter(|p| (1..=u16::MAX as u64).contains(p)).map(|p| p as u16)
    };
    let (tcp, quic) = (port("tcp"), port("quic"));
    let mut out = Vec::new();
    let ips = v.get("ips").and_then(|a| a.as_array()).cloned().unwrap_or_default();
    for ip in ips.iter().filter_map(|x| x.as_str()).take(HINT_MAX_ADDRS) {
        let Ok(ip) = ip.parse::<std::net::IpAddr>() else { continue };
        if !in_local_subnet(ip, subnets) {
            continue;
        }
        let base = match ip {
            std::net::IpAddr::V4(a) => Multiaddr::empty().with(Protocol::Ip4(a)),
            std::net::IpAddr::V6(a) => Multiaddr::empty().with(Protocol::Ip6(a)),
        };
        if let Some(p) = tcp {
            out.push(base.clone().with(Protocol::Tcp(p)));
        }
        if let Some(p) = quic {
            out.push(base.with(Protocol::Udp(p)).with(Protocol::QuicV1));
        }
    }
    out
}

/// Dial a ticket's host: remember its addresses (request-response dials by
/// peer id), mark it an explicit gossipsub peer, and connect. When one of the
/// ticket's addresses is actually one of *our own* IPs (two instances on one
/// machine: the documented dev setup), also try the loopback rewrite, for the
/// same reason the mDNS path does.
fn dial_ticket(
    swarm: &mut Swarm<Behaviour>,
    info: &TicketInfo,
    local_ips: &std::collections::HashSet<std::net::IpAddr>,
) {
    if info.addrs.is_empty() {
        return;
    }
    swarm.behaviour_mut().gossipsub.add_explicit_peer(&info.peer);
    let mut addresses = Vec::new();
    for addr in &info.addrs {
        if let Some(lo) = loopback_variant(addr, local_ips) {
            swarm.add_peer_address(info.peer, lo.clone());
            addresses.push(lo);
        }
        swarm.add_peer_address(info.peer, addr.clone());
        addresses.push(addr.clone());
    }
    if let Err(e) = swarm.dial(
        DialOpts::peer_id(info.peer)
            .addresses(addresses)
            .allocate_new_port()
            .build(),
    ) {
        // Includes the benign "already connected/dialing" conditions.
        eprintln!("[reamesh] ticket dial: {e}");
    }
}

/// What a join derives the token from: the passphrase the user typed, or for
/// an open session announced on the LAN with a link secret, that secret.
fn session_passphrase<'a>(info: &'a SessionInfo, typed: &'a str) -> &'a str {
    if typed.is_empty() && !info.auth && !info.open_secret.is_empty() {
        &info.open_secret
    } else {
        typed
    }
}

/// Begin joining an announced session: derive + remember the token, reset the
/// per-session client state, and fire the manifest request. Returns the
/// in-progress download, or None with status already set to "failed". A session
/// hosted by anyone but `owner` ("" = anyone) counts as gone. Shared
/// by discovered joins (Command::JoinSession) and ticket joins once the
/// ticket's owner announce arrived.
fn start_join(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    staging_dir: Option<&Path>,
    session_id: &str,
    owner: &str,
    passphrase: &str,
) -> Option<Download> {
    // For this join only, however it goes.
    let dest = shared.join_dest.lock().unwrap().take();
    let info = shared
        .sessions
        .lock()
        .unwrap()
        .get(session_id)
        .filter(|i| owner.is_empty() || i.owner == owner)
        .cloned();
    let Some(info) = info else {
        set_status(shared, |s| {
            s.state = "failed".into();
            s.message = Some(format!("session {session_id} is no longer announced"));
        });
        return None;
    };
    if info.proto != PROTO {
        // The app greys such a session out; this covers a ticket join (whose
        // link carries no version) and anything that got past the lobby.
        set_status(shared, |s| {
            s.state = "failed".into();
            s.message = Some(format!(
                "version mismatch: host {} (proto {}), here {VERSION} (proto {PROTO})",
                if info.version.is_empty() { "?" } else { &info.version },
                info.proto
            ));
        });
        return None;
    }
    let Ok(owner) = info.owner.parse::<PeerId>() else {
        set_status(shared, |s| {
            s.state = "failed".into();
            s.message = Some("bad owner peer id in announcement".into());
        });
        return None;
    };
    // Derive (and remember) this session's access token so we
    // both present it and can serve other peers later.
    let token = auth_token(&info.salt, session_passphrase(&info, passphrase));
    *shared.auth_token.lock().unwrap() = token.clone();
    *shared.owner_peer.lock().unwrap() = info.owner.clone();
    // Deliberately NOT subscribing to the session topic yet:
    // joining the topic is what makes a peer visible in the
    // session (peer lists, presence). That visibility must be
    // gated on the owner accepting our token: otherwise a
    // wrong-passphrase joiner flashes up as a ghost peer on
    // everyone's roster until its download fails. The
    // subscribe happens when the manifest arrives.
    let staged = staging_dir_for(staging_dir, &info.session_name, session_id, &owner);
    let reuse_root = staged.parent().map_or_else(|| staged.clone(), Path::to_path_buf);
    let (dir, dest) = match dest {
        Some(d) => (d.dir, Some(DestJoin { overwrite: d.overwrite, base: String::new() })),
        None => (staged, None),
    };
    shared.dest_join.store(dest.is_some(), Ordering::Relaxed);
    shared.own_media.lock().unwrap().clear();
    shared.outgoing.lock().unwrap().clear();
    shared.servable.lock().unwrap().clear();
    let sid = session_id.to_string();
    let name = info.session_name.clone();
    let dir_str = dir.to_string_lossy().into_owned();
    set_status(shared, |s| {
        s.state = "connecting".into();
        s.progress = 0.0;
        s.dir = Some(dir_str);
        s.kept_copy = None;
        s.session_id = Some(sid);
        s.session_name = Some(name);
        s.message = None;
        s.end_reason = None;
    });
    shared.reverts.store(0, Ordering::Relaxed);
    shared.reverts_detail.lock().unwrap().clear();
    shared.peer_locks.lock().unwrap().clear();
    *shared.peer_locks_at.lock().unwrap() = None;
    shared.force_revert.lock().unwrap().clear();
    // Per-session extras from any previous join on this handle. The roster
    // lists every fresh beacon, so the previous session's people go too.
    shared.session_meta.lock().unwrap().clear();
    shared.peers_info.lock().unwrap().clear();
    shared.marker_inbox.lock().unwrap().clear();
    shared.cursor_inbox.lock().unwrap().clear();
    shared.live_inbox.lock().unwrap().clear();
    // Drop any proposals left in flight from a previous session
    // (e.g. before an auto-rejoin): their stale timestamps would
    // otherwise time out and surface as phantom snap-backs the
    // moment we reconnect.
    {
        let mut ds = shared.doc.lock().unwrap();
        ds.pending.clear();
        ds.unsent = false;
    }
    let me = *swarm.local_peer_id();
    let req = swarm.behaviour_mut().xfer.send_request(
        &owner,
        prove_request(XferRequest::Manifest { auth: String::new() }, &token, &me, &owner),
    );
    Some(Download {
        owner,
        session_id: session_id.to_string(),
        session_name: info.session_name.clone(),
        dir,
        dest,
        reuse_root,
        link: None,
        project_file: info.project_file.clone(),
        auth: token,
        got_manifest: false,
        manifest_req: Some(req),
        files: Vec::new(),
        queue: VecDeque::new(),
        inflight: HashMap::new(),
        senders: HashMap::new(),
        window: DOWNLOAD_WINDOW_MIN,
        peers: vec![owner],
        next_peer: 0,
        total: 0,
        done: 0,
        last_activity: Instant::now(),
        started: Instant::now(),
        last_progress: Instant::now(),
        verifying: 0,
        media: Vec::new(),
        media_released: false,
        early_ready: false,
        planning: None,
        relisted: None,
    })
}

/// The host's announce as of now: `base` plus the parts that can change
/// mid-session. The profile half is stamped on per publish so a name/color
/// change reaches the lobby without a re-host; sizes ride along because the
/// manifest follows the project on disk (see manifest_worker), so a
/// precomputed pair would drift the moment the host saves or records.
fn announce_now(base: &JsonValue, hosting: Option<&Hosting>) -> JsonValue {
    let (name, color) = PROFILE.lock().unwrap().clone();
    let mut v = base.clone();
    v["owner_name"] = json!(name);
    v["owner_color"] = json!(color);
    if let Some(h) = hosting {
        v["files"] = json!(h.files.len() as u64);
        v["bytes"] = json!(h.files.iter().map(|f| f.size).sum::<u64>());
    }
    v
}

/// Take in one session announce (from the LAN lobby, or a ticket host's
/// `direct` `Announce` answer): bound to its authenticated `signer`, validated,
/// and folded into the session table under the first-seen-owner rule.
fn ingest_announce(
    shared: &Shared,
    superseded: &mut HashMap<String, Instant>,
    data: &[u8],
    signer: Option<PeerId>,
    direct: bool,
) {
    // Any LAN peer can publish here: an announce is a few
    // hundred bytes, so anything far larger isn't parsed
    // at all, and every kept string is bounded.
    let Some(v) = (data.len() <= limits::ANNOUNCE_MAX_BYTES)
        .then(|| serde_json::from_slice::<JsonValue>(data).ok())
        .flatten()
    else {
        return;
    };
    let kind = v.get("kind").and_then(|k| k.as_str());
    if kind == Some("withdraw") {
        // A host that stopped: drop its card, but only when the signer is the
        // owner the table already has for that session.
        let id = v.get("session_id").and_then(|x| x.as_str()).unwrap_or("");
        let mut sessions = shared.sessions.lock().unwrap();
        if let Some(src) = signer
            && sessions.get(id).is_some_and(|s| s.owner == src.to_string())
        {
            sessions.remove(id);
            if superseded.len() < limits::MAX_SESSIONS {
                superseded.insert(id.to_string(), Instant::now());
            }
        }
        return;
    }
    if kind == Some("announce") {
        let get = |k: &str| v.get(k).and_then(|x| x.as_str()).unwrap_or("").to_string();
        let clipped = |k: &str, max: usize| limits::clip(&get(k), max);
        // Bind the announcement to its authenticated signer:
        // the claimed `owner` peer id must match the message
        // source. Otherwise any LAN peer could announce a
        // session naming someone else as owner, steering a
        // joining client's manifest request (and trust) at an
        // attacker-chosen peer.
        let owner = get("owner");
        let signer_is_owner = signer.is_some_and(|src| src.to_string() == owner);
        let mut info = SessionInfo {
            session_id: get("session_id"),
            session_name: clipped("session_name", 128),
            project_file: clipped("project_file", 256),
            owner,
            owner_name: clipped("owner_name", 64),
            owner_color: clipped("owner_color", 16),
            auth: v.get("auth").and_then(|x| x.as_bool()).unwrap_or(false),
            salt: get("salt"),
            files: v.get("files").and_then(|x| x.as_u64()).unwrap_or(0),
            bytes: v.get("bytes").and_then(|x| x.as_u64()).unwrap_or(0),
            last_seen: Instant::now(),
            contested: false,
            proto: v
                .get("proto")
                .and_then(|x| x.as_u64())
                .unwrap_or(0)
                .min(u32::MAX as u64) as u32,
            version: clipped("ver", 32),
            open_secret: Some(get("open_secret"))
                .filter(|x| valid_link_secret(x))
                .unwrap_or_default(),
            direct,
        };
        superseded.retain(|_, at| at.elapsed() < SESSION_STALE);
        if signer_is_owner
            && valid_session_id(&info.session_id)
            && limits::valid_salt(&info.salt)
            && !superseded.contains_key(&info.session_id)
        {
            let mut sessions = shared.sessions.lock().unwrap();
            // One peer id hosts one session at a time (each
            // REAPER instance has its own identity slot), so
            // a new session id from a known owner means it
            // stopped and re-hosted: drop its old card now
            // instead of showing both until SESSION_STALE.
            // Keyed on the authenticated signer, so a peer
            // can only retire entries it owns itself.
            if !sessions.contains_key(&info.session_id) {
                let old: Vec<String> = sessions
                    .iter()
                    .filter(|(id, s)| s.owner == info.owner && **id != info.session_id)
                    .map(|(id, _)| id.clone())
                    .collect();
                for id in old {
                    sessions.remove(&id);
                    if superseded.len() < limits::MAX_SESSIONS {
                        superseded.insert(id, Instant::now());
                    }
                }
            }
            // Bounded: a stream of distinct (signed, but
            // freely minted) announcers can't grow the
            // table past MAX_SESSIONS; the stalest goes.
            limits::evict_for(
                &mut sessions,
                &info.session_id,
                limits::MAX_SESSIONS,
                |s| s.last_seen,
            );
            match sessions.get_mut(&info.session_id) {
                // Pin the first-seen owner. Binding the
                // announce to its signer (above) stops a
                // peer naming *someone else* as owner, but
                // not from naming *itself* under a session
                // id it overheard: the ids are public and
                // last-write-wins would hand the card, and
                // with it the manifest request and the
                // user's trust, to whoever announces last.
                // A re-host always mints a fresh id, so a
                // second owner on a live id is never
                // legitimate: keep the incumbent, flag the
                // clash, and let the lobby say so.
                Some(existing) if existing.owner != info.owner => {
                    existing.contested = true;
                    existing.last_seen = Instant::now();
                    eprintln!(
                        "[reamesh] session {} announced by a second peer ({}); keeping the first-seen owner {}",
                        info.session_id, info.owner, existing.owner
                    );
                }
                Some(existing) => {
                    // Same owner: refresh, but a clash once
                    // seen stays sticky for the entry's life
                    // so the warning can't be raced away.
                    info.contested = existing.contested;
                    info.direct = direct && existing.direct;
                    *existing = info;
                }
                None => {
                    sessions.insert(info.session_id.clone(), info);
                }
            }
        }
    }
}

async fn run_network(
    mut swarm: Swarm<Behaviour>,
    identity: libp2p::identity::Keypair,
    cfg: NetConfig,
    shared: Arc<Shared>,
    mut cmd_rx: tokio::sync::mpsc::UnboundedReceiver<Command>,
) {
    // IPs this host listens on; used to recognize same-host peers (see below).
    let mut local_ips: std::collections::HashSet<std::net::IpAddr> =
        std::collections::HashSet::new();
    // Address-hint dials: when each address was last tried, and the
    // connections they opened (made explicit gossipsub peers once
    // established, like an mDNS discovery, so the lobby announce flows at once).
    let mut hint_dialed: HashMap<Multiaddr, Instant> = HashMap::new();
    let mut hint_conns: HashSet<libp2p::swarm::ConnectionId> = HashSet::new();
    // Global hint-dial rate cap, and the peers hints made explicit (oldest
    // first, at most HINT_PEERS_MAX). mDNS-discovered peers are tracked so a
    // hint eviction never takes their explicit status away.
    let mut hint_rate = limits::HintRate::default();
    let mut hint_peers: VecDeque<PeerId> = VecDeque::new();
    let mut mdns_peers: HashSet<PeerId> = HashSet::new();

    let lobby = gossipsub::IdentTopic::new(LOBBY_TOPIC);
    let mut hosting = cfg.hosting;

    // The session topic this node is currently active on. Owners have one
    // from the start; clients get one when they join.
    let mut sess_topic: Option<gossipsub::IdentTopic> = None;
    if let Some(h) = &hosting {
        let t = session_topic(&h.session_id);
        if let Err(e) = swarm.behaviour_mut().gossipsub.subscribe(&t) {
            eprintln!("[reamesh] subscribe to session topic failed: {e}");
        }
        sess_topic = Some(t);
    }
    // Everything in the announce except the host's profile and the project
    // sizes, both of which can change mid-session: that half is stamped on at
    // publish time below.
    let announce_base: Option<JsonValue> = hosting.as_ref().map(|h| {
        json!({
            "kind": "announce",
            "session_id": h.session_id,
            "session_name": h.session_name,
            "project_file": h.project_file,
            "owner": swarm.local_peer_id().to_string(),
            "auth": h.auth,
            "salt": h.salt,
            "proto": PROTO,
            "ver": VERSION,
        })
    });
    // The LAN lobby announce also carries an open session's link secret
    // (LAN peers join it as before, without typing anything); the direct
    // `Announce` answer never does.
    let lobby_secret = hosting.as_ref().map(|h| h.open_secret.clone()).unwrap_or_default();
    // Host: the configured relays this run reserves on.
    let mut relay_slots: Vec<RelaySlot> = hosting
        .as_ref()
        .map(|h| h.relays.iter().cloned().map(RelaySlot::new).collect())
        .unwrap_or_default();
    if !relay_slots.is_empty() {
        publish_relay_status(&relay_slots);
    }
    let mut last_ifaces = interface_ips();

    let mut download: Option<Download> = None;
    // Mid-session file fetches, keyed by project-relative path, plus the
    // outstanding request ids that belong to them (request-response gives us
    // back the id, which is how fetch responses are told apart from the
    // initial project download).
    let mut fetches: FetchMap = HashMap::new();
    let mut fetch_reqs: FetchReqs = HashMap::new();
    // In-flight passphrase pre-check (at most one at a time).
    let mut probe: Option<Probe> = None;
    // Owner: join requests waiting for a look at the project folder.
    let mut desk = ManifestDesk::default();
    // In-flight ticket join/check: dialing the ticket's addresses and waiting
    // for the pinned owner's announce to arrive over the direct connection.
    let mut pending_join: Option<PendingJoin> = None;
    // Lobby entries a host replaced by announcing a newer session (see the
    // announce handler), so a late copy of an old announce can't bring the
    // stale card back.
    let mut superseded: HashMap<String, Instant> = HashMap::new();

    // Anti-entropy (owner): whenever a peer (re)appears on the session topic,
    // or a publish fails because nobody was listening, we owe the network a
    // full-state update. yrs updates are idempotent, so over-sending is
    // harmless.
    let mut need_full_sync = false;
    let mut last_full_sync: Option<Instant> = None;
    // Session messages that failed to publish (nobody connected yet); retried
    // on the tick. Bounded so a long-dead session can't grow without limit.
    let mut retry_pubs: Vec<Vec<u8>> = Vec::new();
    // Peers currently blacklisted in gossipsub (both roles: mirrors
    // `shared.banned`), and banned peers whose connections are to be dropped
    // once their 'K' notice has had a moment to leave the socket.
    let mut blacklisted: HashSet<PeerId> = HashSet::new();
    let mut ban_disconnects: Vec<(PeerId, Instant)> = Vec::new();
    // Lock-table heartbeat (owner): the lock broadcast is normally edge-driven
    // (only on change), so a single dropped "lock released" packet would strand
    // a stale lock on a client, and its grey item tint with it. To self-heal,
    // re-broadcast every tick while any lock is live, and for a short tail after
    // the set empties (covers a dropped clear). Counts down to 0 when idle, so a
    // session with nobody editing stays silent.
    let mut lock_resend: i32 = 0;

    // Results of off-loop blake3 verification of completed download files.
    let (verify_tx, mut verify_rx) =
        tokio::sync::mpsc::unbounded_channel::<(PathBuf, String)>();
    // Download plans built off the loop.
    let (plan_tx, mut plan_rx) = tokio::sync::mpsc::unbounded_channel::<PlanResult>();

    let mut tick = tokio::time::interval(Duration::from_millis(500));
    tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    let mut tick_count: u64 = 0;
    // Presence beacon timer. Runs at the *fast* cadence and decides per tick
    // whether a beacon is due: always while a peer follows us (their beacon
    // says `follow` == our id), else once per PRESENCE_INTERVAL. A single
    // publish path keeps both cadences on the same message.
    let mut beacon_tick = tokio::time::interval(PRESENCE_FAST_INTERVAL);
    beacon_tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    let mut last_beacon: Option<Instant> = None;
    // Client: last time the session owner was seen on the session topic (for
    // the owner-vanished fallback below).
    let mut last_owner_seen = Instant::now();
    // Client: the last sign of life from the owner itself.
    let mut owner_heard = Instant::now();
    // Client: pieces of this guest's files on their way to the owner, by request:
    // the file's `path_key`, and whether it is the last piece.
    let mut outgoing_replies: HashMap<request_response::InboundRequestId, (String, bool)> = HashMap::new();
    // Client: the last redial of an owner we lost every connection to, our
    // interface IPs and when they last changed (or the machine woke up), so a
    // socket that died on our side doesn't count as the host being gone.
    let mut owner_last_dial: Option<Instant> = None;
    let mut client_ifaces: Option<Vec<IpAddr>> = None;
    let mut net_changed_at: Option<Instant> = None;
    let mut last_tick_at = Instant::now();
    let mut links = links::Links::default();
    // Peers whose dead connection was closed on the last tick.
    let mut cut_off: Vec<PeerId> = Vec::new();
    // Peers that just left the topic: a beacon of theirs may still arrive.
    let mut left: HashMap<PeerId, Instant> = HashMap::new();

    loop {
        tokio::select! {
            Some((tmp, got)) = verify_rx.recv() => {
                handle_verify_result(&mut swarm, &shared, &mut download, tmp, got);
            }
            Some((id, plan)) = plan_rx.recv() => {
                handle_download_plan(&mut swarm, &shared, &mut download, id, plan);
            }
            cmd = cmd_rx.recv() => match cmd {
                Some(Command::PublishAuthoritative(update)) => {
                    let mut data = vec![TAG_AUTHORITATIVE];
                    data.extend_from_slice(&update);
                    if let Some(t) = sess_topic.clone() {
                        if !publish_session(&mut swarm, &shared, &t, &data) {
                            need_full_sync = true;
                        }
                        // Our own edit took locks: announce them right away.
                        publish_locks(&mut swarm, &shared, &t, &mut lock_resend, false);
                    }
                }
                Some(Command::PublishProposal(payload)) => {
                    let mut data = vec![TAG_PROPOSAL];
                    data.extend_from_slice(&payload);
                    match sess_topic.clone() {
                        Some(t) => {
                            // Behind any that still wait, never past them.
                            let waiting = retry_pubs.iter().any(|d| d.first() == Some(&TAG_PROPOSAL));
                            if (waiting || !publish_session(&mut swarm, &shared, &t, &data))
                                && retry_pubs.len() < 256
                                && session_msg_fits(&data)
                            {
                                retry_pubs.push(data);
                                if waiting {
                                    flush_retries(&mut swarm, &shared, &t, &mut retry_pubs);
                                }
                            }
                        }
                        None => eprintln!("[reamesh] dropped proposal: not in a session"),
                    }
                }
                Some(Command::ProbeAuth { session_id, passphrase }) => {
                    let info = shared.sessions.lock().unwrap().get(&session_id).cloned();
                    match info.and_then(|i| i.owner.parse::<PeerId>().ok().map(|o| (o, i))) {
                        Some((_, i)) if i.proto != PROTO => {
                            *shared.probe_result.lock().unwrap() =
                                Some((session_id, Some(false), JsonValue::Null, "version"));
                        }
                        Some((owner, i)) => {
                            let pass = session_passphrase(&i, &passphrase);
                            probe = Some(send_probe(&mut swarm, &owner, &i.salt, session_id, pass));
                        }
                        None => {
                            // Session gone or unparseable owner -> can't verify.
                            *shared.probe_result.lock().unwrap() =
                                Some((session_id, Some(false), JsonValue::Null, "gone"));
                        }
                    }
                }
                Some(Command::JoinSession { session_id, owner, passphrase }) => {
                    pending_join = None;
                    if let Some(dl) = start_join(
                        &mut swarm,
                        &shared,
                        cfg.staging_dir.as_deref(),
                        &session_id,
                        &owner,
                        &passphrase,
                    ) {
                        download = Some(dl);
                    }
                }
                Some(Command::JoinTicket { info, passphrase, probe_only }) => {
                    eprintln!(
                        "[reamesh] ticket {}: dialing {} at {} address(es)",
                        if probe_only { "check" } else { "join" },
                        info.peer,
                        info.addrs.len()
                    );
                    dial_ticket(&mut swarm, &info, &local_ips);
                    // No direct address at all: the relays are the only way.
                    let relays_dialed = if info.addrs.is_empty() {
                        dial_ticket_relays(&mut swarm, &info);
                        Some(Instant::now())
                    } else {
                        None
                    };
                    if !probe_only {
                        // Show "connecting" (with the ticket's own name) while
                        // we wait for the host's announce to arrive over the
                        // fresh connection.
                        let (sid, name) = (info.session_id.clone(), info.session_name.clone());
                        set_status(&shared, |s| {
                            s.state = "connecting".into();
                            s.progress = 0.0;
                            s.session_id = Some(sid);
                            s.session_name = Some(name);
                            s.message = None;
                            s.end_reason = None;
                        });
                    }
                    // Still connected from a check a moment ago: no new
                    // connection event will come, so ask for the announce now.
                    let connected = swarm.is_connected(&info.peer);
                    if connected {
                        swarm.behaviour_mut().xfer.send_request(&info.peer, XferRequest::Announce);
                    }
                    pending_join = Some(PendingJoin {
                        info,
                        passphrase,
                        probe_only,
                        started: Instant::now(),
                        last_dial: Instant::now(),
                        connected,
                        relays_dialed,
                    });
                }
                Some(Command::FetchFile(rel)) => {
                    // A file the running (progressive) download will deliver
                    // anyway is not fetched a second time on the side.
                    let in_download = download
                        .as_ref()
                        .is_some_and(|dl| dl.files.iter().any(|f| f.meta.path == rel && !f.complete));
                    if !in_download {
                        start_fetch(&mut swarm, &shared, &mut fetches, &mut fetch_reqs, rel);
                    }
                }
                Some(Command::ManifestReady(files)) => {
                    if let Some(h) = hosting.as_mut() {
                        eprintln!("[reamesh] manifest updated ({} files)", files.len());
                        h.ever_listed.extend(files.iter().map(|f| path_key(&f.path)));
                        h.files = files;
                    }
                }
                Some(Command::ManifestLooked { look, saved }) => {
                    desk.looked = look;
                    desk.saved = saved;
                    answer_held(&mut swarm, &shared, hosting.as_ref(), &mut desk);
                }
                Some(Command::AnswerAtOnce) => desk.at_once = true,
                Some(Command::SetMeta(meta)) => {
                    if let Some(h) = hosting.as_mut() {
                        h.meta = meta;
                        desk.named = Some(SystemTime::now());
                        answer_held(&mut swarm, &shared, hosting.as_ref(), &mut desk);
                    }
                }
                Some(Command::ShareMarker { name, pos }) => {
                    let data = marker_msg(&swarm, &shared, &name, pos, None);
                    match sess_topic.clone() {
                        Some(t) => {
                            // Retry like a proposal if the mesh isn't up yet:
                            // a marker shared right after joining must not
                            // vanish into a not-yet-grafted mesh.
                            if !publish_session(&mut swarm, &shared, &t, &data)
                                && retry_pubs.len() < 256
                            {
                                retry_pubs.push(data);
                            }
                        }
                        None => eprintln!("[reamesh] dropped shared marker: not in a session"),
                    }
                }
                Some(Command::Live(mut body)) => {
                    // Ephemeral like cursors: never queued for retry.
                    if let Some(t) = sess_topic.clone() {
                        body["mac"] = json!(presence_mac(
                            &shared.auth_token.lock().unwrap().clone(),
                            &swarm.local_peer_id().to_string(),
                        ));
                        let mut data = vec![TAG_LIVE];
                        data.extend_from_slice(body.to_string().as_bytes());
                        let _ = publish_session(&mut swarm, &shared, &t, &data);
                    }
                }
                Some(Command::Cursor(mut body)) => {
                    // Cursor traffic is ephemeral: never queued for retry,
                    // a lost update is replaced by the next one.
                    if let Some(t) = sess_topic.clone() {
                        body["mac"] = json!(presence_mac(
                            &shared.auth_token.lock().unwrap().clone(),
                            &swarm.local_peer_id().to_string(),
                        ));
                        let mut data = vec![TAG_CURSOR];
                        data.extend_from_slice(body.to_string().as_bytes());
                        let _ = publish_session(&mut swarm, &shared, &t, &data);
                    }
                }
                Some(Command::Moderate { peer, ban }) => {
                    if hosting.is_none() {
                        eprintln!("[reamesh] moderation ignored: not hosting");
                    } else if let Some(t) = sess_topic.clone() {
                        let mut data = vec![TAG_KICK];
                        data.extend_from_slice(
                            json!({ "peer": peer, "ban": ban, "seq": next_ctl_seq(&shared) })
                                .to_string()
                                .as_bytes(),
                        );
                        if !publish_session(&mut swarm, &shared, &t, &data) && retry_pubs.len() < 256 {
                            retry_pubs.push(data);
                        }
                        eprintln!("[reamesh] {} {peer}", if ban { "banned" } else { "kicked" });
                        if ban && let Ok(pid) = peer.parse::<PeerId>() {
                            // The tick mirrors the table into the blacklist
                            // at once; the connection itself goes a moment
                            // later so the notice above isn't cut off.
                            ban_disconnects.push((pid, Instant::now() + Duration::from_millis(1500)));
                        }
                    }
                }
                Some(Command::Dial(addr)) => {
                    if let Err(e) = swarm.dial(addr) {
                        eprintln!("[reamesh] dial failed: {e}");
                    }
                }
                Some(Command::Hint(addrs)) => {
                    hint_dialed.retain(|_, at| at.elapsed() < HINT_REDIAL);
                    for addr in addrs {
                        if hint_dialed.contains_key(&addr) || hint_dialed.len() >= 4 * HINT_MAX_ADDRS {
                            continue;
                        }
                        if !hint_rate.allow(Instant::now()) {
                            eprintln!("[reamesh] address hint dropped: dial rate cap reached");
                            break;
                        }
                        hint_dialed.insert(addr.clone(), Instant::now());
                        let opts = DialOpts::unknown_peer_id().address(addr).allocate_new_port().build();
                        let id = opts.connection_id();
                        if swarm.dial(opts).is_ok() {
                            hint_conns.insert(id);
                        }
                    }
                }
                Some(Command::LeaveLobby) => {
                    swarm.behaviour_mut().lobby.inner_mut().unsubscribe(&lobby);
                }
                Some(Command::RawTalk(body)) => {
                    if let Some(t) = sess_topic.clone() {
                        let mut data = vec![TAG_TALK];
                        data.extend_from_slice(body.as_bytes());
                        let _ = publish_session(&mut swarm, &shared, &t, &data);
                    }
                }
                Some(Command::Shutdown) | None => {
                    // Farewell, then keep driving the swarm briefly so it
                    // actually leaves the socket before the runtime is torn
                    // down. Owner: a session-end broadcast (clients that miss
                    // it are covered by their OWNER_GONE_TIMEOUT fallback).
                    // Client: a topic unsubscribe, so the other peers drop it
                    // from their rosters immediately instead of waiting out
                    // the presence staleness window.
                    if let Some(t) = sess_topic.clone() {
                        // The last words and notes go first.
                        talk_tick(&mut swarm, &shared, Some(&t));
                        if hosting.is_some() {
                            let _ = publish_session(&mut swarm, &shared, &t, &[TAG_SESSION_END]);
                            // Take the card out of every Lobby now instead of
                            // leaving it there until SESSION_STALE.
                            if let Some(base) = &announce_base {
                                let v = json!({
                                    "kind": "withdraw",
                                    "session_id": base.get("session_id").cloned().unwrap_or(JsonValue::Null),
                                    "owner": swarm.local_peer_id().to_string(),
                                });
                                let _ = swarm
                                    .behaviour_mut()
                                    .lobby
                                    .inner_mut()
                                    .publish(lobby.clone(), v.to_string().into_bytes());
                            }
                        } else {
                            swarm.behaviour_mut().gossipsub.unsubscribe(&t);
                        }
                        let deadline = tokio::time::Instant::now() + Duration::from_millis(250);
                        loop {
                            tokio::select! {
                                _ = tokio::time::sleep_until(deadline) => break,
                                _ = swarm.select_next_some() => {}
                            }
                        }
                    }
                    if !relay_slots.is_empty() {
                        relay::set_status(json!([]));
                    }
                    // Leaving mid-download: no temp files left behind, least of
                    // all in a folder of the user's.
                    download_cleanup(&mut download);
                    drop_held_commit(&shared);
                    // Close the connections instead of leaving them to time out
                    // (QUIC has no FIN): gossipsub tells a peer its subscriptions
                    // on the first connection only, so a peer still counting an
                    // old one wouldn't tell the next swarm of this identity, and
                    // a session hosted again right away stays out of its Lobby.
                    let peers: Vec<PeerId> = swarm.connected_peers().copied().collect();
                    if !peers.is_empty() {
                        for peer in peers {
                            let _ = swarm.disconnect_peer_id(peer);
                        }
                        let deadline = tokio::time::Instant::now() + Duration::from_millis(100);
                        loop {
                            tokio::select! {
                                _ = tokio::time::sleep_until(deadline) => break,
                                _ = swarm.select_next_some() => {}
                            }
                        }
                    }
                    break;
                }
            },
            _ = beacon_tick.tick() => {
                if let Some(t) = sess_topic.clone() {
                    let me = swarm.local_peer_id().to_string();
                    let followed = shared
                        .peers_info
                        .lock()
                        .unwrap()
                        .values()
                        .any(|p| p.follow == me && p.last_seen.elapsed() < PRESENCE_STALE);
                    let due = followed
                        || last_beacon.is_none_or(|at| at.elapsed() >= PRESENCE_INTERVAL);
                    if due {
                        last_beacon = Some(Instant::now());
                        publish_presence(&mut swarm, &shared, &t);
                    }
                }
                talk_tick(&mut swarm, &shared, sess_topic.as_ref());
            }
            _ = tick.tick() => {
                tick_count += 1;
                answer_held(&mut swarm, &shared, hosting.as_ref(), &mut desk);
                // End an unanswered passphrase check with a timeout result.
                if probe.as_ref().is_some_and(|p| p.started.elapsed() > PROBE_TIMEOUT) {
                    let p = probe.take().unwrap();
                    *shared.probe_result.lock().unwrap() =
                        Some((p.session_id, Some(false), JsonValue::Null, "timeout"));
                }
                // Ticket join/check in flight: once the *pinned* owner's
                // announce lands in the session table, proceed exactly like a
                // discovered session; keep re-dialing until then; give up
                // after TICKET_JOIN_TIMEOUT. An announce for the same session
                // id signed by anyone else is ignored: fail closed rather
                // than join an impostor.
                if let Some(pj) = &mut pending_join {
                    // The salt from the pinned owner's own announce, once it
                    // has landed; an announce signed by anyone else never
                    // matches, so it can't be a stand-in.
                    let pinned_salt = shared
                        .sessions
                        .lock()
                        .unwrap()
                        .get(&pj.info.session_id)
                        .filter(|i| i.owner == pj.info.peer.to_string())
                        .map(|i| (i.salt.clone(), i.proto));
                    if let Some((salt, proto)) = pinned_salt {
                        let pj = pending_join.take().unwrap();
                        if pj.probe_only && proto != PROTO {
                            *shared.probe_result.lock().unwrap() =
                                Some((pj.info.session_id, Some(false), JsonValue::Null, "version"));
                        } else if pj.probe_only {
                            probe = Some(send_probe(
                                &mut swarm,
                                &pj.info.peer,
                                &salt,
                                pj.info.session_id,
                                &pj.passphrase,
                            ));
                        } else if let Some(dl) = start_join(
                            &mut swarm,
                            &shared,
                            cfg.staging_dir.as_deref(),
                            &pj.info.session_id,
                            &pj.info.peer.to_string(),
                            &pj.passphrase,
                        ) {
                            download = Some(dl);
                        }
                    } else if (!pj.connected && pj.started.elapsed() > pj.connect_timeout())
                        || pj.started.elapsed() > pj.join_timeout()
                    {
                        // Two ways to give up: never reached the host at all
                        // (fast-fail: it's dead/on another network), or reached
                        // it but it never announced within the full window.
                        let pj = pending_join.take().unwrap();
                        eprintln!(
                            "[reamesh] ticket {} gave up ({}, connected={})",
                            if pj.probe_only { "check" } else { "join" },
                            pj.info.peer,
                            pj.connected
                        );
                        if pj.probe_only {
                            // Unreachable reports false, like an unanswered
                            // probe: a definite answer beats a hang.
                            *shared.probe_result.lock().unwrap() =
                                Some((pj.info.session_id, Some(false), JsonValue::Null, "unreachable"));
                        } else {
                            set_status(&shared, |s| {
                                s.state = "failed".into();
                                // Distinct message so the extension can localize
                                // "the invited host isn't reachable" cleanly.
                                s.message = Some("ticket host unreachable".into());
                            });
                        }
                    } else {
                        if !pj.connected
                            && !pj.info.relays.is_empty()
                            && pj.started.elapsed() >= RELAY_FALLBACK_AFTER
                            && pj.relays_dialed.is_none_or(|at| at.elapsed() >= RELAY_REDIAL)
                        {
                            pj.relays_dialed = Some(Instant::now());
                            dial_ticket_relays(&mut swarm, &pj.info);
                        }
                        if pj.last_dial.elapsed() >= Duration::from_secs(3) {
                            pj.last_dial = Instant::now();
                            if swarm.is_connected(&pj.info.peer) {
                                // Connected, but no announce yet: ask again
                                // (the first answer may have been lost).
                                swarm.behaviour_mut().xfer.send_request(&pj.info.peer, XferRequest::Announce);
                            } else {
                                dial_ticket(&mut swarm, &pj.info, &local_ips);
                            }
                        }
                    }
                }
                let tick_gap = last_tick_at.elapsed();
                last_tick_at = Instant::now();
                if tick_gap > TICK_GAP_SLEPT {
                    links.woke(last_tick_at);
                }
                // Not left to ConnectionClosed: a dead TCP connection with a
                // full send buffer can take minutes to close.
                for peer in std::mem::take(&mut cut_off) {
                    swarm.behaviour_mut().gossipsub.greet(&peer);
                    swarm.behaviour_mut().lobby.inner_mut().greet(&peer);
                    if hosting.is_some() {
                        need_full_sync = true;
                        queue_ban_table(&shared, &mut retry_pubs);
                    }
                }
                for (peer, id) in links.take_dead(last_tick_at) {
                    // A reservation hangs on its connection; relays have their
                    // own ping rule.
                    if relay_slots.iter().any(|s| s.peer() == peer) {
                        continue;
                    }
                    eprintln!("[reamesh] closing a dead connection to {peer}; a newer one works");
                    swarm.close_connection(id);
                    cut_off.push(peer);
                }
                left.retain(|_, at| at.elapsed() < LEFT_QUIET);
                // Recompute session-topic peers from gossipsub's view. (Event
                // counting misses subscriptions learned before we joined the
                // topic ourselves.)
                if let Some(t) = &sess_topic {
                    let hash = t.hash();
                    // A banned peer that keeps its subscription is neither a
                    // fetch candidate nor a counted member.
                    let peers: Vec<PeerId> = swarm.behaviour().gossipsub.all_peers()
                        .filter(|(_, topics)| topics.iter().any(|th| **th == hash))
                        .map(|(p, _)| *p)
                        .filter(|p| !blacklisted.contains(p))
                        .collect();
                    // A direct member that just left the topic (unsubscribed,
                    // disconnected) leaves the roster now, not after its last
                    // beacon goes stale. If it is still in the session behind
                    // the host, its next relayed beacon brings it back.
                    let prev = std::mem::replace(&mut *shared.session_peers.lock().unwrap(), peers.clone());
                    let gone: Vec<String> = prev
                        .iter()
                        .filter(|p| !peers.contains(p))
                        .map(|p| p.to_string())
                        .collect();
                    if !gone.is_empty() {
                        let mut infos = shared.peers_info.lock().unwrap();
                        for id in &gone {
                            infos.remove(id);
                        }
                    }
                }
                // Owner: mirror the process-global ban table (a new ban, a
                // revoke, an expiry) into the shared set, the gossipsub
                // blacklist, and a 'B' broadcast whenever it changes.
                if hosting.is_some() {
                    let live = banned_ids();
                    let changed = {
                        let mut cur = shared.banned.lock().unwrap();
                        if *cur != live {
                            *cur = live.clone();
                            true
                        } else {
                            false
                        }
                    };
                    if changed {
                        sync_blacklist(&mut swarm, &mut blacklisted, &live);
                        let mut infos = shared.peers_info.lock().unwrap();
                        infos.retain(|id, _| !live.contains(id));
                        drop(infos);
                        if let Some(t) = sess_topic.clone() {
                            let data = ban_table_msg(&live, next_ctl_seq(&shared));
                            if !publish_session(&mut swarm, &shared, &t, &data) && retry_pubs.len() < 256 {
                                retry_pubs.push(data);
                            }
                        }
                    }
                }
                // Drop a banned peer's connections once its notice is out:
                // gossipsub ignores a blacklisted peer from the next connect
                // on, so this is what takes it out of the mesh for good.
                if !ban_disconnects.is_empty() {
                    let now = Instant::now();
                    let (due, later): (Vec<_>, Vec<_>) =
                        ban_disconnects.drain(..).partition(|(_, at)| *at <= now);
                    ban_disconnects = later;
                    for (pid, _) in due {
                        let _ = swarm.disconnect_peer_id(pid);
                    }
                }
                // Client fallback: the owner vanished from the session topic
                // (crash, quit without the farewell reaching us): end the
                // session instead of leaving the user stranded in a dead one.
                // Covers an in-progress download too (the topic is subscribed
                // from the manifest on), so a host that dies mid-transfer
                // doesn't leave the client requeueing pieces forever.
                if cfg.role == Role::Client && sess_topic.is_some() {
                    if tick_gap > TICK_GAP_SLEPT {
                        net_changed_at = Some(Instant::now());
                    }
                    if tick_count % 4 == 0 {
                        let ifaces = interface_ips();
                        if client_ifaces.as_ref().is_some_and(|old| *old != ifaces) {
                            net_changed_at = Some(Instant::now());
                        }
                        client_ifaces = Some(ifaces);
                    }
                    let owner = shared.owner_peer.lock().unwrap().clone();
                    let owner_present = !owner.is_empty()
                        && shared
                            .session_peers
                            .lock()
                            .unwrap()
                            .iter()
                            .any(|p| p.to_string() == owner);
                    let owner_pid = owner.parse::<PeerId>().ok();
                    let owner_connected = owner_pid.is_some_and(|p| swarm.is_connected(&p));
                    if !owner_present
                        && !owner_connected
                        && let Some(pid) = owner_pid
                        && owner_last_dial.is_none_or(|at| at.elapsed() >= OWNER_REDIAL)
                    {
                        // Nothing left to the owner: keep trying its known
                        // addresses (gossip never redials by itself).
                        owner_last_dial = Some(Instant::now());
                        let _ = swarm.dial(DialOpts::peer_id(pid).allocate_new_port().build());
                    }
                    let net_settled = net_changed_at.is_none_or(|at| at.elapsed() > OWNER_GONE_TIMEOUT);
                    // A transfer can fill a slow line for a while; it has its own watchdog.
                    let silence = if download.is_some() || !fetches.is_empty() {
                        DOWNLOAD_STALL_TIMEOUT
                    } else {
                        OWNER_SILENT_TIMEOUT
                    };
                    if owner_present
                        && owner_heard.elapsed() > silence
                        && let Some(pid) = owner_pid
                    {
                        eprintln!("[reamesh] nothing from the owner anymore; dropping the connection");
                        owner_heard = Instant::now();
                        let _ = swarm.disconnect_peer_id(pid);
                    }
                    if owner_present {
                        last_owner_seen = Instant::now();
                        owner_last_dial = None;
                    } else if last_owner_seen.elapsed() > OWNER_GONE_TIMEOUT
                        || (!owner_connected
                            && net_settled
                            && last_owner_seen.elapsed() > OWNER_UNREACHABLE_TIMEOUT)
                    {
                        let st = shared.status.lock().unwrap().state.clone();
                        if st == "ready" || st == "downloading" {
                            eprintln!("[reamesh] the owner disappeared; ending the session");
                            download_cleanup(&mut download);
                            drop_held_commit(&shared);
                            set_status(&shared, |s| {
                                s.state = "ended".into();
                                s.message = Some("lost the connection to the host".into());
                                s.end_reason = Some("host_lost".into());
                            });
                        }
                    }
                }
                // Owner: announce the session on the lobby every ~1s. The
                // profile half is stamped on per publish so a name/color change
                // mid-session reaches the lobby without a re-host.
                if let (Some(base), true) = (&announce_base, tick_count % 2 == 0) {
                    let mut v = announce_now(base, hosting.as_ref());
                    if !lobby_secret.is_empty() {
                        v["open_secret"] = json!(lobby_secret);
                    }
                    let _ = swarm
                        .behaviour_mut()
                        .lobby
                        .inner_mut()
                        .publish(lobby.clone(), v.to_string().into_bytes());
                }
                // Host: keep every relay reservation up (see RelaySlot), and
                // start over on all of them when our network changed.
                if !relay_slots.is_empty() {
                    if tick_count % 10 == 0 {
                        let ifaces = interface_ips();
                        if ifaces != last_ifaces {
                            eprintln!("[reamesh] network changed; re-reserving on the relays");
                            last_ifaces = ifaces;
                            relay_on_network_change(&mut swarm, &mut relay_slots);
                        }
                    }
                    relay_tick(&mut swarm, &mut relay_slots);
                    publish_relay_status(&relay_slots);
                    let announce = announce_base.as_ref().map(|b| announce_now(b, hosting.as_ref()));
                    relay_list_tick(&mut swarm, &identity, &mut relay_slots, announce.as_ref(), hosting.as_ref());
                }
                // (The presence beacon has its own timer below: it needs a
                // finer cadence than this tick while someone follows us.)
                // Owner: the editing-lock table's heartbeat (changes also go out
                // the moment an edit is admitted, see `publish_locks`).
                if hosting.is_some() && let Some(t) = sess_topic.clone() {
                    publish_locks(&mut swarm, &shared, &t, &mut lock_resend, true);
                }
                // Owner: full-state anti-entropy.
                if need_full_sync
                    && last_full_sync.is_none_or(|t| t.elapsed() >= FULL_SYNC_MIN_GAP)
                    && !shared.session_peers.lock().unwrap().is_empty()
                {
                    if let Some(t) = sess_topic.clone() {
                        let mut data = vec![TAG_AUTHORITATIVE];
                        {
                            let ds = shared.doc.lock().unwrap();
                            data.extend_from_slice(
                                &ds.doc.transact().encode_state_as_update_v1(&StateVector::default()),
                            );
                        }
                        if publish_session(&mut swarm, &shared, &t, &data) {
                            need_full_sync = false;
                            last_full_sync = Some(Instant::now());
                        }
                    }
                }
                // Retry queued session publishes (proposals from before the
                // mesh was up).
                if !retry_pubs.is_empty() {
                    if let Some(t) = sess_topic.clone() {
                        flush_retries(&mut swarm, &shared, &t, &mut retry_pubs);
                    }
                }
                // Nudge stalled mid-session file fetches.
                let stalled: Vec<String> = fetches
                    .values()
                    // Generous: a 4 MiB chunk over a VPN can legitimately take
                    // seconds, and a retry that overtakes it is only wasted
                    // bandwidth now (responses are keyed to the live request).
                    .filter(|f| f.last_activity.elapsed() > Duration::from_secs(10))
                    .map(|f| f.rel.clone())
                    .collect();
                for rel in stalled {
                    let mut fetch = fetches.remove(&rel).unwrap();
                    fetch.attempts += 1;
                    if fetch.attempts > 5 {
                        // Restart on the next candidate from scratch.
                        fetch.idx += 1;
                        fetch.out = None;
                        fetch.written = 0;
                        fetch.attempts = 0;
                        let _ = fs::remove_file(&fetch.tmp);
                    }
                    if fetch.peer().is_some() && fetch_send(&mut swarm, &mut fetch_reqs, &mut fetch) {
                        fetches.insert(rel, fetch);
                    } else {
                        let _ = fs::remove_file(&fetch.tmp);
                    }
                }
                if fetch_reqs.len() > 1024 {
                    fetch_reqs.retain(|_, rel| fetches.contains_key(rel));
                }
                publish_fetch_progress(&shared, &fetches);
                // Client: keep the download's request window full, fold in any
                // newly-arrived peers (swarming), and recover from stalls.
                download_tick(&mut swarm, &shared, &mut download);
            },
            event = swarm.select_next_some() => match event {
                SwarmEvent::NewListenAddr { address, .. } => {
                    eprintln!("[reamesh] listening on {address}");
                    // A relay reservation's circuit address: the relay's IP
                    // and port, not ours. It reaches the ticket through
                    // `TicketExtra::relays`, never as one of our endpoints.
                    if address.iter().any(|p| matches!(p, Protocol::P2pCircuit)) {
                        continue;
                    }
                    for proto in address.iter() {
                        match proto {
                            Protocol::Ip4(ip) => { local_ips.insert(ip.into()); }
                            Protocol::Ip6(ip) => { local_ips.insert(ip.into()); }
                            _ => {}
                        }
                    }
                    shared.listen_addrs.lock().unwrap().push(address);
                }
                // Gone with its interface (another Wi-Fi, a VPN that dropped):
                // the invite link must not name it any more.
                SwarmEvent::ExpiredListenAddr { address, .. } => {
                    eprintln!("[reamesh] no longer listening on {address}");
                    let mut addrs = shared.listen_addrs.lock().unwrap();
                    addrs.retain(|a| *a != address);
                    local_ips = addrs.iter().filter_map(addr_ip).collect();
                }
                SwarmEvent::ConnectionEstablished { peer_id, endpoint, connection_id, .. } => {
                    eprintln!("[reamesh] connection established with {peer_id} via {endpoint:?}");
                    links.up(peer_id, connection_id, Instant::now());
                    let relayed = endpoint_relayed(&endpoint);
                    {
                        let mut links = shared.links.lock().unwrap();
                        let l = links.entry(peer_id).or_default();
                        if relayed {
                            l.relayed += 1;
                            l.was_relayed = true;
                        } else {
                            l.direct += 1;
                        }
                    }
                    if relayed {
                        shared.relayed_conns.fetch_add(1, Ordering::Relaxed);
                    } else {
                        relay_on_connected(&mut swarm, &mut relay_slots, &peer_id, endpoint.get_remote_address());
                    }
                    if hint_conns.remove(&connection_id) {
                        add_explicit_both(&mut swarm, &peer_id);
                        if !hint_peers.contains(&peer_id) {
                            hint_peers.push_back(peer_id);
                        }
                        // Bounded: past HINT_PEERS_MAX the oldest hint peer
                        // that isn't connected (else the oldest that isn't a
                        // session member or the host we are joining) loses
                        // its explicit status, unless mDNS found it too.
                        while hint_peers.len() > limits::HINT_PEERS_MAX {
                            let session = shared.session_peers.lock().unwrap().clone();
                            let owner = shared.owner_peer.lock().unwrap().clone();
                            let keep = |p: &PeerId| {
                                session.contains(p)
                                    || p.to_string() == owner
                                    || pending_join.as_ref().is_some_and(|pj| pj.info.peer == *p)
                            };
                            let pos = hint_peers
                                .iter()
                                .position(|p| !swarm.is_connected(p) && !keep(p))
                                .or_else(|| hint_peers.iter().position(|p| !keep(p)));
                            let Some(pos) = pos else { break };
                            let old = hint_peers.remove(pos).unwrap();
                            if !mdns_peers.contains(&old) {
                                remove_explicit_both(&mut swarm, &old);
                            }
                        }
                    }
                    // A reachable ticket host: stop the fast-fail clock and let
                    // it have the full window to send its announce.
                    // Ask it for its announce straight away: over a relay, a
                    // VPN or a hole punch the LAN lobby never carries it.
                    if let Some(pj) = &mut pending_join
                        && peer_id == pj.info.peer {
                        if !pj.connected {
                            swarm.behaviour_mut().xfer.send_request(&peer_id, XferRequest::Announce);
                        }
                        pj.connected = true;
                    }
                }
                SwarmEvent::OutgoingConnectionError { peer_id, error, connection_id } => {
                    hint_conns.remove(&connection_id);
                    eprintln!("[reamesh] outgoing connection error (peer {peer_id:?}): {error}");
                }
                SwarmEvent::ConnectionClosed { peer_id, num_established, endpoint, connection_id, .. } => {
                    links.down(&peer_id, connection_id);
                    // What we sent may have gone into this one (see links.rs).
                    if num_established > 0
                        && hosting.is_some()
                        && shared.session_peers.lock().unwrap().contains(&peer_id)
                    {
                        need_full_sync = true;
                        queue_ban_table(&shared, &mut retry_pubs);
                    }
                    {
                        let mut links = shared.links.lock().unwrap();
                        if let Some(l) = links.get_mut(&peer_id) {
                            if endpoint_relayed(&endpoint) {
                                l.relayed = l.relayed.saturating_sub(1);
                            } else {
                                l.direct = l.direct.saturating_sub(1);
                            }
                        }
                        if num_established == 0 {
                            links.remove(&peer_id);
                        }
                    }
                    if num_established == 0 {
                        // Last connection to this peer gone: its round trip
                        // is no longer a fact about anything.
                        shared.peer_rtt.lock().unwrap().remove(&peer_id.to_string());
                        relay_on_disconnected(&mut swarm, &mut relay_slots, &peer_id);
                    }
                }
                SwarmEvent::ListenerClosed { listener_id, reason, .. } => {
                    if let Err(e) = &reason {
                        eprintln!("[reamesh] listener closed: {e}");
                    }
                    relay_on_listener_closed(&mut relay_slots, listener_id);
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelayClient(
                    libp2p::relay::client::Event::ReservationReqAccepted { relay_peer_id, .. },
                )) => {
                    relay_on_reserved(&mut relay_slots, &relay_peer_id);
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelayAuth(request_response::Event::Message {
                    message: request_response::Message::Response { request_id, response },
                    ..
                })) => {
                    relay_on_auth(&mut swarm, &mut relay_slots, request_id, Ok(response));
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelayAuth(request_response::Event::OutboundFailure {
                    request_id, error, ..
                })) => {
                    let reason = match error {
                        request_response::OutboundFailure::UnsupportedProtocols => "not_relay",
                        request_response::OutboundFailure::Timeout => "timeout",
                        _ => "lost",
                    };
                    relay_on_auth(&mut swarm, &mut relay_slots, request_id, Err(reason));
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelayInfo(request_response::Event::Message {
                    message: request_response::Message::Response { request_id, response },
                    ..
                })) => {
                    relay_on_info(&mut relay_slots, request_id, Ok(response));
                    publish_relay_status(&relay_slots);
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelayInfo(request_response::Event::OutboundFailure {
                    request_id, error, ..
                })) => {
                    // An older relay, which just doesn't say anything: not a failure.
                    let older = matches!(error, request_response::OutboundFailure::UnsupportedProtocols);
                    relay_on_info(&mut relay_slots, request_id, Err(older));
                    publish_relay_status(&relay_slots);
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelaySessions(request_response::Event::Message {
                    peer,
                    message: request_response::Message::Response { request_id, response },
                    ..
                })) => {
                    let me = swarm.local_peer_id().to_string();
                    for slot in relay_slots.iter_mut().filter(|s| s.listing.is_query(request_id)) {
                        slot.listing.on_query(peer, response.clone(), &me);
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelaySessions(request_response::Event::OutboundFailure {
                    peer, request_id, error, ..
                })) => {
                    let unsupported = matches!(error, request_response::OutboundFailure::UnsupportedProtocols);
                    for slot in relay_slots.iter_mut().filter(|s| s.listing.is_query(request_id)) {
                        slot.listing.on_query_failed(peer, unsupported);
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelayPublish(request_response::Event::Message {
                    message: request_response::Message::Response { request_id, response },
                    ..
                })) => {
                    for slot in relay_slots.iter_mut().filter(|s| s.listing.is_publish(request_id)) {
                        slot.listing.on_publish(Ok(response.clone()), Instant::now());
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::RelayPublish(request_response::Event::OutboundFailure {
                    request_id, ..
                })) => {
                    for slot in relay_slots.iter_mut().filter(|s| s.listing.is_publish(request_id)) {
                        slot.listing.on_publish(Err(()), Instant::now());
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Dcutr(libp2p::dcutr::Event { remote_peer_id, result })) => {
                    let failed = result.is_err();
                    match result {
                        Ok(_) => eprintln!("[reamesh] hole punch to {remote_peer_id}: direct"),
                        Err(e) => eprintln!("[reamesh] hole punch to {remote_peer_id} failed ({e}); staying on the relay"),
                    }
                    if let Some(l) = shared.links.lock().unwrap().get_mut(&remote_peer_id) {
                        l.punch_failed = failed;
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Ping(ping::Event { peer, connection, result })) => {
                    if result.is_ok() {
                        links.heard(&peer, connection, Instant::now());
                    }
                    let sample_ms = match result {
                        Ok(rtt) => {
                            if peer.to_string() == *shared.owner_peer.lock().unwrap() {
                                owner_heard = Instant::now();
                            }
                            for slot in relay_slots.iter_mut().filter(|s| s.peer() == peer) {
                                slot.ping_misses = 0;
                            }
                            Some(rtt.as_secs_f64() * 1000.0)
                        }
                        // A timed-out ping is a pessimistic sample, not a
                        // vanished peer (liveness is the topic's business).
                        Err(ping::Failure::Timeout) => {
                            // A relay that stops answering is dropped and
                            // re-reserved (a dead path after a network
                            // change can look alive to the OS for minutes).
                            for slot in relay_slots.iter_mut().filter(|s| s.peer() == peer) {
                                slot.ping_misses += 1;
                                if slot.ping_misses >= RELAY_PING_MISSES {
                                    slot.ping_misses = 0;
                                    let _ = swarm.disconnect_peer_id(peer);
                                }
                            }
                            Some(PING_TIMEOUT.as_secs_f64() * 1000.0)
                        }
                        // Unsupported / stream errors: nothing to learn.
                        Err(_) => None,
                    };
                    if let Some(ms) = sample_ms {
                        let mut rtts = shared.peer_rtt.lock().unwrap();
                        let e = rtts.entry(peer.to_string()).or_insert((ms, Instant::now()));
                        // EWMA so a single slow sample doesn't flash a notice and a
                        // single fast one doesn't clear a genuinely slow link.
                        e.0 = e.0 * 0.6 + ms * 0.4;
                        e.1 = Instant::now();
                    }
                }
                SwarmEvent::IncomingConnectionError { error, .. } => {
                    eprintln!("[reamesh] incoming connection error: {error}");
                }
                SwarmEvent::Behaviour(BehaviourEvent::Mdns(mdns::Event::Discovered(mut peers))) => {
                    lan_first(&mut peers, &local_subnets());
                    for (peer_id, addr) in peers {
                        eprintln!("[reamesh] mDNS discovered {peer_id} at {addr}");
                        mdns_peers.insert(peer_id);
                        add_explicit_both(&mut swarm, &peer_id);
                        // mDNS advertises LAN-interface addresses only. When the
                        // peer is another instance on this same machine (the
                        // documented dev setup), traffic to our own LAN IP can be
                        // dropped by firewalls/filters, so also try loopback.
                        let mut addresses = Vec::new();
                        if let Some(lo) = loopback_variant(&addr, &local_ips) {
                            swarm.add_peer_address(peer_id, lo.clone());
                            addresses.push(lo);
                        }
                        // Remember the address so request-response can dial too.
                        swarm.add_peer_address(peer_id, addr.clone());
                        addresses.push(addr);
                        // An ephemeral source port avoids the TCP simultaneous-open
                        // race when two peers that discover each other at the same
                        // moment dial from their (reused) listen ports.
                        let _ = swarm.dial(
                            DialOpts::peer_id(peer_id)
                                .addresses(addresses)
                                .allocate_new_port()
                                .build(),
                        );
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Mdns(mdns::Event::Expired(peers))) => {
                    for (peer_id, _) in peers {
                        mdns_peers.remove(&peer_id);
                        remove_explicit_both(&mut swarm, &peer_id);
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Gossipsub(gossipsub::Event::Subscribed { peer_id, topic: t })) => {
                    if sess_topic.as_ref().is_some_and(|st| t == st.hash()) {
                        eprintln!("[reamesh] peer {peer_id} joined the session");
                        left.remove(&peer_id);
                        swarm.behaviour_mut().gossipsub.add_explicit_peer(&peer_id);
                        // Late joiners missed earlier gossip; the owner sends
                        // everything.
                        if hosting.is_some() {
                            need_full_sync = true;
                            // A (re)joining peer keeps its proposal floor
                            // (`proposal_seqs`): proposals captured before it
                            // left must not become admissible again. Its
                            // sequence is wall-clock anchored, so its new
                            // proposals are newer anyway.
                            // It also gets the current ban table, so it
                            // refuses the same peers everyone else does.
                            queue_ban_table(&shared, &mut retry_pubs);
                        }
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Gossipsub(gossipsub::Event::Unsubscribed { peer_id, topic: t })) => {
                    if sess_topic.as_ref().is_some_and(|st| t == st.hash()) {
                        eprintln!("[reamesh] peer {peer_id} left the session");
                        // The tick only drops a peer it saw on the topic, which
                        // one that comes and goes between two ticks never was.
                        shared.peers_info.lock().unwrap().remove(&peer_id.to_string());
                        left.insert(peer_id, Instant::now());
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Gossipsub(gossipsub::Event::SlowPeer { peer_id, .. })) => {
                    // Something for this peer was dropped after all.
                    if hosting.is_some() && shared.session_peers.lock().unwrap().contains(&peer_id) {
                        eprintln!("[reamesh] {peer_id} missed messages, sending it everything");
                        need_full_sync = true;
                        queue_ban_table(&shared, &mut retry_pubs);
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Lobby(gossipsub::Event::Message { message, .. })) => {
                    if message.topic == lobby.hash() && cfg.role == Role::Client {
                        ingest_announce(&shared, &mut superseded, &message.data, message.source, false);
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Gossipsub(gossipsub::Event::Message { message, .. })) => {
                    if sess_topic.as_ref().is_some_and(|st| message.topic == st.hash()) {
                        // All session gossip is signed (MessageAuthenticity::
                        // Signed), so every legitimate message carries its
                        // authenticated author; one without a source can't be
                        // checked against anything below: drop it.
                        let Some(src) = message.source else { continue };
                        // A banned peer's gossip is nothing to anyone (the
                        // gossipsub blacklist drops most of it before it gets
                        // here; this covers the tick between ban and mirror).
                        if shared.banned.lock().unwrap().contains(&src.to_string()) {
                            continue;
                        }
                        // Confidentiality gate: in a passphrase-protected
                        // session every message must arrive sealed (and open
                        // against the sender's peer id). Drop plaintext from a
                        // peer without the passphrase and sealed data sent to
                        // an open session before dispatch.
                        let plain: Vec<u8> = match (
                            gossip_key(&shared.auth_token.lock().unwrap()),
                            message.data.first(),
                        ) {
                            (Some(key), Some(&TAG_SEALED)) => {
                                match open_session_msg(&key, &message.data, &src.to_string()) {
                                    Some(pt) => pt,
                                    None => {
                                        eprintln!(
                                            "[reamesh] dropped sealed session message from {src}: did not verify"
                                        );
                                        continue;
                                    }
                                }
                            }
                            (Some(_), _) => {
                                eprintln!(
                                    "[reamesh] dropped unsealed session message from {src} (protected session)"
                                );
                                continue;
                            }
                            (None, Some(&TAG_SEALED)) => continue, // sealed, but we have no key
                            (None, _) => message.data.clone(),
                        };
                        // Unwrap a compressed envelope (sealing wraps it, so
                        // it only shows once the gate opened the message);
                        // everything below sees the inner message exactly as
                        // if it had been sent bare.
                        let Some(plain) = inflate_session_msg(plain, MAX_INFLATED_GOSSIP) else {
                            eprintln!(
                                "[reamesh] dropped compressed session message from {src}: did not inflate"
                            );
                            continue;
                        };
                        if src.to_string() == *shared.owner_peer.lock().unwrap() {
                            owner_heard = Instant::now();
                        }
                        match (plain.first(), cfg.role) {
                            (Some(&TAG_PRESENCE), _) if left.contains_key(&src) => {}
                            (Some(&TAG_PRESENCE), _) => {
                                // A beacon is at most a few KB (sel is capped);
                                // a larger one isn't even parsed.
                                if plain.len() <= limits::BEACON_MAX_BYTES
                                    && let Ok(v) = serde_json::from_slice::<JsonValue>(&plain[1..])
                                {
                                    let get = |k: &str| {
                                        v.get(k).and_then(|x| x.as_str()).unwrap_or("").to_string()
                                    };
                                    // Only token holders may appear in the
                                    // roster: verify the beacon's MAC against
                                    // the sender's authenticated peer id.
                                    let expected = presence_mac(
                                        &shared.auth_token.lock().unwrap().clone(),
                                        &src.to_string(),
                                    );
                                    if !ct_eq(get("mac").as_bytes(), expected.as_bytes()) {
                                        eprintln!(
                                            "[reamesh] dropped unauthenticated presence beacon from {src}"
                                        );
                                        continue;
                                    }
                                    let mut infos = shared.peers_info.lock().unwrap();
                                    let beacons =
                                        infos.get(&src.to_string()).map(|p| p.beacons).unwrap_or(0) + 1;
                                    // Bounded roster: the stalest entry makes
                                    // room for a new one past MAX_PEERS_INFO.
                                    limits::evict_for(
                                        &mut infos,
                                        &src.to_string(),
                                        limits::MAX_PEERS_INFO,
                                        |p| p.last_seen,
                                    );
                                    infos.insert(
                                        src.to_string(),
                                        PeerPresence {
                                            // Same bounds as our own profile
                                            // (set_profile); a GUID / peer id
                                            // fits easily in 64.
                                            name: limits::clip(&get("name"), 64),
                                            color: limits::clip(&get("color"), 16),
                                            focus: limits::clip(&get("focus"), 64),
                                            play: v.get("play").and_then(|x| x.as_f64()).unwrap_or(0.0),
                                            v0: v.get("v0").and_then(|x| x.as_f64()).unwrap_or(0.0),
                                            v1: v.get("v1").and_then(|x| x.as_f64()).unwrap_or(0.0),
                                            playing: v.get("playing").and_then(|x| x.as_bool()).unwrap_or(false),
                                            follow: limits::clip(&get("follow"), 64),
                                            sel: sanitize_sel(v.get("sel")),
                                            fx: sanitize_fx(v.get("fx")),
                                            frozen: v.get("frozen").and_then(|x| x.as_bool()).unwrap_or(false),
                                            view: v.get("view").and_then(|x| x.as_bool()).unwrap_or(false),
                                            rec: sanitize_rec(v.get("rec")),
                                            talk: v.get("talk").and_then(|x| x.as_u64()),
                                            notes: v.get("notes").and_then(|x| x.as_u64()) == Some(1),
                                            last_seen: Instant::now(),
                                            beacons,
                                        },
                                    );
                                }
                            }
                            (Some(&TAG_TALK), _) => talk_message(&shared, &src.to_string(), &plain[1..]),
                            (Some(&TAG_LIVE), _) => {
                                if plain.len() <= LIVE_MAX_BYTES
                                    && let Ok(v) = serde_json::from_slice::<JsonValue>(&plain[1..])
                                {
                                    let mac = v.get("mac").and_then(|x| x.as_str()).unwrap_or("");
                                    let expected = presence_mac(
                                        &shared.auth_token.lock().unwrap().clone(),
                                        &src.to_string(),
                                    );
                                    if !ct_eq(mac.as_bytes(), expected.as_bytes()) {
                                        continue;
                                    }
                                    let mut entry = sanitize_live(&v);
                                    if entry.as_object().is_some_and(|o| !o.is_empty()) {
                                        entry["by"] = json!(src.to_string());
                                        let mut inbox = shared.live_inbox.lock().unwrap();
                                        if inbox.len() >= 256 {
                                            inbox.remove(0);
                                        }
                                        inbox.push(entry);
                                    }
                                }
                            }
                            (Some(&TAG_CURSOR), _) => {
                                if plain.len() <= CURSOR_MAX_BYTES
                                    && let Ok(v) = serde_json::from_slice::<JsonValue>(&plain[1..])
                                {
                                    let mac = v.get("mac").and_then(|x| x.as_str()).unwrap_or("");
                                    let expected = presence_mac(
                                        &shared.auth_token.lock().unwrap().clone(),
                                        &src.to_string(),
                                    );
                                    if !ct_eq(mac.as_bytes(), expected.as_bytes()) {
                                        continue;
                                    }
                                    let by = src.to_string();
                                    let (name, color) = shared
                                        .peers_info
                                        .lock()
                                        .unwrap()
                                        .get(&by)
                                        .map(|p| (p.name.clone(), p.color.clone()))
                                        .unwrap_or_default();
                                    let num = |k: &str| {
                                        v.get(k).and_then(|x| x.as_f64()).filter(|x| x.is_finite()).unwrap_or(0.0)
                                    };
                                    let mut inbox = shared.cursor_inbox.lock().unwrap();
                                    if inbox.len() >= 256 {
                                        inbox.remove(0);
                                    }
                                    inbox.push(json!({
                                        "by": by,
                                        "name": name,
                                        "color": if color.is_empty() { default_color(&by) } else { color },
                                        "t": num("t"),
                                        "g": v.get("g").and_then(|x| x.as_str()).unwrap_or("").chars().take(64).collect::<String>(),
                                        "fy": num("fy").clamp(0.0, 1.0),
                                        "in": v.get("in").and_then(|x| x.as_bool()).unwrap_or(false),
                                        "click": v.get("click").and_then(|x| x.as_bool()).unwrap_or(false),
                                        "down": v.get("down").and_then(|x| x.as_bool()).unwrap_or(false),
                                        "drag": sanitize_cursor_drag(v.get("drag")),
                                        "trim": sanitize_cursor_trim(v.get("trim")),
                                        "razor": sanitize_cursor_razor(v.get("razor")),
                                        "k": sanitize_cursor_tool(v.get("k")),
                                    }));
                                }
                            }
                            (Some(&TAG_MARKER), _) => {
                                // A shared flag marker. Authenticated like a
                                // presence beacon: only token holders may drop
                                // markers into anyone's project.
                                if plain.len() <= limits::BEACON_MAX_BYTES
                                    && let Ok(v) = serde_json::from_slice::<JsonValue>(&plain[1..])
                                {
                                    let get = |k: &str| {
                                        v.get(k).and_then(|x| x.as_str()).unwrap_or("").to_string()
                                    };
                                    let expected = presence_mac(
                                        &shared.auth_token.lock().unwrap().clone(),
                                        &src.to_string(),
                                    );
                                    if !ct_eq(get("mac").as_bytes(), expected.as_bytes()) {
                                        eprintln!(
                                            "[reamesh] dropped unauthenticated shared marker from {src}"
                                        );
                                        continue;
                                    }
                                    // The note itself arrives here too.
                                    if v.get("note").is_some()
                                        && shared.talk_test.load(Ordering::Relaxed) & TALK_NONE == 0
                                    {
                                        continue;
                                    }
                                    let mut inbox = shared.marker_inbox.lock().unwrap();
                                    if inbox.len() < 64 {
                                        inbox.push(json!({
                                            "name": get("name").chars().take(256).collect::<String>(),
                                            "pos": v.get("pos").and_then(|x| x.as_f64()).unwrap_or(0.0),
                                            "by": get("by").chars().take(64).collect::<String>(),
                                            "color": get("color").chars().take(16).collect::<String>(),
                                            "from": src.to_string(),
                                        }));
                                    }
                                }
                            }
                            (Some(&TAG_AUTHORITATIVE), Role::Client) => {
                                // Authority is the owner's alone. gossipsub lets
                                // *any* topic member publish, so without this
                                // check a non-owner LAN peer (who only needs the
                                // publicly-announced session id, not the
                                // passphrase) could inject authoritative updates,
                                // including item or FX chunks that load arbitrary
                                // plugin code, into every client. Signed
                                // messages carry an authenticated source, so we
                                // accept 'A' only from the known owner peer.
                                let from_owner =
                                    src.to_string() == *shared.owner_peer.lock().unwrap();
                                if !from_owner {
                                    eprintln!(
                                        "[reamesh] dropped authoritative update from non-owner {src}"
                                    );
                                    continue;
                                }
                                // Bound the queue (by count and by total bytes) so
                                // a compromised owner can't pin unbounded memory by
                                // publishing faster than the host drains. yrs
                                // updates are idempotent and the owner re-sends full
                                // state on (re)subscribe, so dropping under a flood
                                // is safe.
                                let mut q = shared.inbound.lock().unwrap();
                                let queued_bytes: usize = q.iter().map(|u| u.len()).sum();
                                if q.len() < MAX_PENDING_UPDATES
                                    && queued_bytes + plain.len() <= MAX_PENDING_BYTES
                                {
                                    q.push(plain[1..].to_vec());
                                    shared.dirty.store(true, Ordering::SeqCst);
                                }
                            }
                            (Some(&TAG_SESSION_END), Role::Client) => {
                                // Only the owner may end the session (any topic
                                // member can publish; signed messages carry the
                                // authenticated source).
                                let from_owner =
                                    src.to_string() == *shared.owner_peer.lock().unwrap();
                                if from_owner {
                                    eprintln!("[reamesh] the owner ended the session");
                                    // A farewell can also land mid-download;
                                    // abort it rather than pumping requests at
                                    // a host that is gone.
                                    download_cleanup(&mut download);
                                    drop_held_commit(&shared);
                                    set_status(&shared, |s| {
                                        s.state = "ended".into();
                                        s.message = Some("the host ended the session".into());
                                        s.end_reason = Some("host_ended".into());
                                    });
                                }
                            }
                            (Some(&TAG_PROPOSAL), Role::Owner) => {
                                // The lock holder is the authenticated source.
                                let proposer = src.to_string();
                                if let Some(update) =
                                    admit_proposal(&shared, &plain[1..], &proposer)
                                {
                                    let mut data = vec![TAG_AUTHORITATIVE];
                                    data.extend_from_slice(&update);
                                    if let Some(t) = sess_topic.clone() {
                                        if !publish_session(&mut swarm, &shared, &t, &data) {
                                            need_full_sync = true;
                                        }
                                        // The proposer now holds what it touched:
                                        // tell everyone at once, not on the next tick.
                                        publish_locks(&mut swarm, &shared, &t, &mut lock_resend, false);
                                    }
                                }
                            }
                            (Some(&TAG_KICK), Role::Client) => {
                                // Only the owner moderates, and only its newest
                                // notice about a given peer counts.
                                let owner = shared.owner_peer.lock().unwrap().clone();
                                let me = swarm.local_peer_id().to_string();
                                if src.to_string() == owner
                                    && let Ok(v) = serde_json::from_slice::<JsonValue>(&plain[1..])
                                    && let Some(t) = sess_topic.clone()
                                    && ctl_msg_fresh(
                                        &me,
                                        &t,
                                        &owner,
                                        &format!("K:{}", v.get("peer").and_then(|x| x.as_str()).unwrap_or("")),
                                        &v,
                                    )
                                {
                                    let target = v.get("peer").and_then(|x| x.as_str()).unwrap_or("");
                                    let ban = v.get("ban").and_then(|x| x.as_bool()).unwrap_or(false);
                                    if target == me {
                                        eprintln!(
                                            "[reamesh] the host {} us",
                                            if ban { "banned" } else { "removed" }
                                        );
                                        download_cleanup(&mut download);
                                        drop_held_commit(&shared);
                                        // Leave the topic now (no more beacons,
                                        // off every roster at once) rather than
                                        // waiting for the extension's shutdown;
                                        // a later rejoin re-subscribes when its
                                        // manifest is accepted.
                                        if let Some(t) = sess_topic.take() {
                                            let _ = swarm.behaviour_mut().gossipsub.unsubscribe(&t);
                                        }
                                        set_status(&shared, |s| {
                                            s.state = "ended".into();
                                            s.message = Some(
                                                if ban { BANNED_MESSAGE } else { "removed from the session by the host" }
                                                    .into(),
                                            );
                                            s.end_reason = Some(if ban { "banned" } else { "kicked" }.into());
                                        });
                                    } else if !target.is_empty() {
                                        // Someone else: off our roster now,
                                        // not after the presence timeout.
                                        shared.peers_info.lock().unwrap().remove(target);
                                    }
                                }
                            }
                            (Some(&TAG_BANS), Role::Client) => {
                                let owner = shared.owner_peer.lock().unwrap().clone();
                                let me = swarm.local_peer_id().to_string();
                                if src.to_string() == owner
                                    && let Ok(v) = serde_json::from_slice::<JsonValue>(&plain[1..])
                                    && let Some(t) = sess_topic.clone()
                                    && ctl_msg_fresh(&me, &t, &owner, "B", &v)
                                {
                                    let live: HashSet<String> = v
                                        .get("bans")
                                        .and_then(|b| b.as_array())
                                        .map(|a| {
                                            a.iter()
                                                .filter_map(|x| x.as_str())
                                                .map(|s| s.to_string())
                                                .collect()
                                        })
                                        .unwrap_or_default();
                                    // Never let a table ban *us* out of the
                                    // roster maths: our own end comes via 'K'.
                                    let me = swarm.local_peer_id().to_string();
                                    let live: HashSet<String> =
                                        live.into_iter().filter(|id| *id != me).collect();
                                    let changed = {
                                        let mut cur = shared.banned.lock().unwrap();
                                        if *cur != live {
                                            *cur = live.clone();
                                            true
                                        } else {
                                            false
                                        }
                                    };
                                    if changed {
                                        // Messages are still passed on over a
                                        // connection that is open already, so
                                        // it goes too, like the host's.
                                        let at = Instant::now() + Duration::from_millis(1500);
                                        let new = live.iter().filter_map(|id| id.parse::<PeerId>().ok());
                                        ban_disconnects
                                            .extend(new.filter(|p| !blacklisted.contains(p)).map(|p| (p, at)));
                                        sync_blacklist(&mut swarm, &mut blacklisted, &live);
                                        shared.peers_info.lock().unwrap().retain(|id, _| !live.contains(id));
                                    }
                                }
                            }
                            (Some(&TAG_LOCKS), Role::Client) => {
                                // The owner is the sole lock arbiter; ignore any
                                // table from a non-owner topic member.
                                let owner = shared.owner_peer.lock().unwrap().clone();
                                let me = swarm.local_peer_id().to_string();
                                if src.to_string() == owner
                                    && let Ok(v) =
                                        serde_json::from_slice::<JsonValue>(&plain[1..])
                                    && let Some(t) = sess_topic.clone()
                                    && ctl_msg_fresh(&me, &t, &owner, "L", &v)
                                {
                                    *shared.peer_locks.lock().unwrap() = parse_lock_table(&v);
                                    // Stamp the arrival: reconciliation only
                                    // trusts a table newer than the proposal
                                    // it is judging (see `peer_locks_at`).
                                    *shared.peer_locks_at.lock().unwrap() = Some(Instant::now());
                                }
                            }
                            _ => {}
                        }
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Xfer(request_response::Event::Message { peer, connection_id, message })) => {
                    links.heard(&peer, connection_id, Instant::now());
                    let from_owner = peer.to_string() == *shared.owner_peer.lock().unwrap();
                    if from_owner {
                        owner_heard = Instant::now();
                    }
                    match message {
                        request_response::Message::Request { request: XferRequest::Announce, channel, .. } => {
                            // A ticket joiner asking what we host (see
                            // XferRequest::Announce). Never the link secret.
                            let resp = match &announce_base {
                                Some(base) if !banned_ids().contains(&peer.to_string()) => XferResponse::Announce {
                                    announce: announce_now(base, hosting.as_ref()).to_string(),
                                },
                                _ => XferResponse::Error { message: "no session announced here".into() },
                            };
                            let _ = swarm.behaviour_mut().xfer.send_response(channel, resp);
                        }
                        request_response::Message::Request { request_id, request, channel } => {
                            let serve_dir = shared.serve_dir.lock().unwrap().clone();
                            let token = shared.auth_token.lock().unwrap().clone();
                            // The owner judges by the live table itself: its
                            // `shared.banned` mirror refreshes on the tick, and
                            // a revoke followed at once by a rejoin must not
                            // be refused by a half-second-stale copy.
                            let banned = if hosting.is_some() {
                                banned_ids().contains(&peer.to_string())
                            } else {
                                shared.banned.lock().unwrap().contains(&peer.to_string())
                            };
                            // Only what the session uses is served: on the owner,
                            // files a manifest listed; on a client, what its
                            // manifest listed or it fetched since; on both, media
                            // a live item names (added since, or recorded by
                            // this guest and proposed). A guest's linked folder is
                            // the user's own and may hold anything: there, an item
                            // naming a file isn't enough, or a session member
                            // could pull out whatever it can guess the name of.
                            let may_serve = |p: &str| {
                                let key = path_key(p);
                                match hosting.as_ref() {
                                    Some(h) if h.ever_listed.contains(&key) => ServeScope::Listed,
                                    Some(h) if h.doc_admitted.contains(&key) => ServeScope::Contained,
                                    None if shared.servable.lock().unwrap().contains(&key) => ServeScope::Contained,
                                    None if shared.dest_join.load(Ordering::Relaxed) => {
                                        if shared.own_media.lock().unwrap().contains(&key) {
                                            ServeScope::Contained
                                        } else {
                                            ServeScope::No
                                        }
                                    }
                                    _ if session_references(&shared, p) => ServeScope::Contained,
                                    _ => ServeScope::No,
                                }
                            };
                            let resp = serve_xfer(
                                hosting.as_ref(),
                                serve_dir.as_deref(),
                                &token,
                                swarm.local_peer_id(),
                                &peer,
                                banned,
                                &request,
                                &may_serve,
                            );
                            // A joiner plans everything by this list: make sure it
                            // is current first.
                            let mut channel = channel;
                            if let (XferResponse::Manifest { .. }, Some(h)) = (&resp, hosting.as_ref()) {
                                match desk.hold(&h.looks, peer, request, channel) {
                                    Some(c) => channel = c,
                                    None => continue,
                                }
                                let _ = swarm.behaviour_mut().xfer.send_response(channel, resp);
                                continue;
                            }
                            // Remember an admitted path so its further pieces skip the doc scan.
                            if let (XferRequest::File { path, offset, .. }, XferResponse::FileChunk { size, .. }) = (&request, &resp) {
                                let key = path_key(path);
                                if from_owner
                                    && let Some(o) = shared.outgoing.lock().unwrap().get_mut(&key)
                                {
                                    o.sending += 1;
                                    let last = offset.saturating_add(CHUNK_SIZE) >= *size;
                                    outgoing_replies.insert(request_id, (key.clone(), last));
                                }
                                match hosting.as_mut() {
                                    Some(h) if !h.ever_listed.contains(&key) => {
                                        h.doc_admitted.insert(key);
                                    }
                                    Some(_) => {}
                                    None => {
                                        shared.servable.lock().unwrap().insert(key);
                                    }
                                }
                            }
                            let _ = swarm.behaviour_mut().xfer.send_response(channel, resp);
                        }
                        request_response::Message::Response { response: XferResponse::Announce { announce }, .. } => {
                            // Only the pinned host of a ticket in flight; its
                            // answer is checked like any lobby announce.
                            if cfg.role == Role::Client
                                && pending_join.as_ref().is_some_and(|pj| pj.info.peer == peer)
                            {
                                ingest_announce(&shared, &mut superseded, announce.as_bytes(), Some(peer), true);
                            }
                        }
                        request_response::Message::Response { request_id, response } => {
                            if probe.as_ref().is_some_and(|p| p.req == request_id) {
                                // A successful pre-check supplies the join preview without downloading
                                // files or subscribing. Errors distinguish a ban from a rejected token.
                                let p = probe.take().unwrap();
                                // A manifest from a host that can't prove the
                                // passphrase is a look-alike, whatever it says.
                                let me = *swarm.local_peer_id();
                                let genuine = peer == p.owner && host_proof_ok(&response, &p.token, &p.owner, &me);
                                let (ok, preview) = match &response {
                                    XferResponse::Manifest { .. } if !genuine => (false, JsonValue::Null),
                                    XferResponse::Manifest { files, project_file, meta, .. } => {
                                        let parsed_meta = serde_json::from_str::<JsonValue>(meta)
                                            .unwrap_or(JsonValue::Null);
                                        // Will it fit? Asked of this session's own
                                        // staging folder, so a rejoin counts only
                                        // what is still missing.
                                        let name = shared
                                            .sessions
                                            .lock()
                                            .unwrap()
                                            .get(&p.session_id)
                                            .map(|i| i.session_name.clone())
                                            .unwrap_or_default();
                                        let dir = staging_dir_for(cfg.staging_dir.as_deref(), &name, &p.session_id, &p.owner);
                                        let needed = bytes_needed(&dir, files);
                                        let project_hash = files
                                            .iter()
                                            .find(|f| &f.path == project_file)
                                            .map_or("", |f| f.hash.as_str());
                                        let mut preview = json!({
                                            "files": files.len() as u64,
                                            "bytes": files.iter().map(|f| f.size).sum::<u64>(),
                                            "project_file": project_file,
                                            "project_hash": project_hash,
                                            "meta": parsed_meta,
                                            "needed": needed,
                                        });
                                        if let Some(free) = available_space_near(&dir) {
                                            preview["free"] = json!(free);
                                            preview["enough"] = json!(needed.saturating_add(DISK_RESERVE) <= free);
                                        }
                                        // How the host is reached right now: "relay" when
                                        // only a circuit carries it, so the download
                                        // would cost the relay's traffic (a hole punch
                                        // may still find a direct path).
                                        let link = shared.links.lock().unwrap().get(&peer).map_or("", |l| l.label());
                                        preview["link"] = json!(link);
                                        (true, preview)
                                    }
                                    _ => (false, JsonValue::Null),
                                };
                                let reason = match &response {
                                    _ if ok => "",
                                    XferResponse::Manifest { .. } => "unverified",
                                    XferResponse::Error { message } if message == BANNED_MESSAGE => "banned",
                                    _ => "rejected",
                                };
                                *shared.probe_result.lock().unwrap() =
                                    Some((p.session_id, Some(ok), preview, reason));
                            } else if download.as_ref().is_some_and(|dl| dl.manifest_req == Some(request_id)) {
                                // Before anything else: the host must prove the
                                // passphrase. A look-alike session never gets us
                                // onto its topic or into the download.
                                let me = *swarm.local_peer_id();
                                let genuine = download.as_ref().is_some_and(|dl| {
                                    peer == dl.owner && host_proof_ok(&response, &dl.auth, &dl.owner, &me)
                                });
                                if !genuine {
                                    download_fail(&mut download, &shared, HOST_UNVERIFIED_MESSAGE.into());
                                    continue;
                                }
                                // A manifest only arrives once the owner accepted
                                // our session token: this is the moment we become
                                // a legitimate session member, so join the topic
                                // now (an Error response never subscribes; the
                                // wrong-passphrase peer stays invisible).
                                if let XferResponse::Manifest { meta, .. } = &response
                                    && sess_topic.is_none()
                                    && let Some(dl) = &download
                                {
                                    let t = session_topic(&dl.session_id);
                                    if let Err(e) = swarm.behaviour_mut().gossipsub.subscribe(&t) {
                                        eprintln!("[reamesh] subscribe to session topic failed: {e}");
                                    }
                                    sess_topic = Some(t);
                                    // Fresh anchor for the owner-gone fallback;
                                    // the pre-join idle time must not count.
                                    last_owner_seen = Instant::now();
                                    owner_heard = Instant::now();
                                    let mut talk = shared.talk.lock().unwrap();
                                    let session = talk_desk::join(
                                        &dl.session_id,
                                        &dl.session_name,
                                        &me.to_string(),
                                        &dl.owner.to_string(),
                                        project_id_of(meta).as_deref(),
                                        talk.take(),
                                    );
                                    *talk = Some(session);
                                }
                                handle_download_manifest(&mut swarm, &shared, &mut download, &plan_tx, response);
                            } else if download.as_ref().is_some_and(|dl| dl.inflight.contains_key(&request_id)) {
                                handle_download_piece(&mut swarm, &shared, &mut download, &verify_tx, request_id, Some((peer, response)));
                            } else if let Some(rel) = fetch_reqs.remove(&request_id) {
                                handle_fetch_response(&mut swarm, &shared, &mut fetches, &mut fetch_reqs, &rel, request_id, Some((peer, response)));
                                publish_fetch_progress(&shared, &fetches);
                            }
                        }
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Xfer(request_response::Event::ResponseSent { request_id, .. })) => {
                    if let Some((key, last)) = outgoing_replies.remove(&request_id) {
                        outgoing_piece_done(&shared, &key, last);
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Xfer(request_response::Event::InboundFailure { request_id, .. })) => {
                    if let Some((key, _)) = outgoing_replies.remove(&request_id) {
                        outgoing_piece_done(&shared, &key, false);
                    }
                }
                SwarmEvent::Behaviour(BehaviourEvent::Xfer(request_response::Event::OutboundFailure { peer, error, request_id, .. })) => {
                    eprintln!("[reamesh] transfer request to {peer} failed: {error}");
                    if probe.as_ref().is_some_and(|p| p.req == request_id) {
                        // Report an unreachable host separately from a rejected passphrase.
                        let p = probe.take().unwrap();
                        *shared.probe_result.lock().unwrap() =
                            Some((p.session_id, Some(false), JsonValue::Null, "unreachable"));
                    } else if download.as_ref().is_some_and(|dl| dl.manifest_req == Some(request_id)) {
                        // Manifest never arrived; re-request on the next tick.
                        if let Some(dl) = &mut download {
                            dl.manifest_req = None;
                            dl.last_activity = Instant::now() - Duration::from_secs(10);
                        }
                    } else if download.as_ref().is_some_and(|dl| dl.inflight.contains_key(&request_id)) {
                        handle_download_piece(&mut swarm, &shared, &mut download, &verify_tx, request_id, None);
                    } else if let Some(rel) = fetch_reqs.remove(&request_id) {
                        handle_fetch_response(&mut swarm, &shared, &mut fetches, &mut fetch_reqs, &rel, request_id, None);
                        publish_fetch_progress(&shared, &fetches);
                    }
                }
                _ => {}
            },
        }
    }
}

impl Download {
    /// Next serving peer in the round-robin (owner + other session peers).
    fn next_peer(&mut self) -> Option<PeerId> {
        if self.peers.is_empty() {
            return None;
        }
        let p = self.peers[self.next_peer % self.peers.len()];
        self.next_peer = self.next_peer.wrapping_add(1);
        Some(p)
    }

    fn adopt(&mut self, mut plan: DownloadPlan) {
        self.files = std::mem::take(&mut plan.files);
        self.queue = std::mem::take(&mut plan.queue);
        self.media = std::mem::take(&mut plan.media);
        self.total = plan.total;
        self.done = plan.done;
    }

    /// Take over the plan for files the host listed anew: each replaces the one
    /// it had under that path, or is added.
    fn merge(&mut self, mut plan: DownloadPlan) {
        let mut places = Vec::new();
        for mut f in std::mem::take(&mut plan.files) {
            let key = path_key(&f.meta.path);
            match self.files.iter().position(|o| path_key(&o.meta.path) == key) {
                Some(i) => {
                    // Other guests may still have the one from before.
                    f.owner_only = true;
                    f.renewed = self.files[i].renewed + 1;
                    self.total = self.total.saturating_sub(self.files[i].meta.size);
                    self.files[i] = f;
                    places.push(i);
                }
                None => {
                    self.files.push(f);
                    places.push(self.files.len() - 1);
                }
            }
        }
        self.total += plan.total;
        self.done += plan.done;
        let moved = |p: Piece| Piece { file: places[p.file], ..p };
        self.queue.extend(std::mem::take(&mut plan.queue).into_iter().map(moved));
        let media = std::mem::take(&mut plan.media).into_iter().map(moved);
        if self.media_released {
            self.queue.extend(media);
        } else {
            self.media.extend(media);
        }
    }

    /// Forget what came of a file and everything still under way for it.
    fn put_aside(&mut self, idx: usize) {
        let size = self.files[idx].meta.size;
        let mut left = 0;
        let mut gone = |p: &Piece| {
            if p.file == idx {
                left += CHUNK_SIZE.min(size.saturating_sub(p.offset));
            }
            p.file == idx
        };
        self.queue.retain(|p| !gone(p));
        self.media.retain(|p| !gone(p));
        self.inflight.retain(|_, (p, _)| !gone(p));
        self.done = self.done.saturating_sub(size.saturating_sub(left));
        let fd = &mut self.files[idx];
        fd.file = None;
        fd.remaining = file_pieces(idx, size).len().max(1) as u64;
    }

    /// What the host has of this file isn't what its list says.
    fn doubt(&mut self, idx: usize, got: String) {
        self.put_aside(idx);
        let fd = &mut self.files[idx];
        eprintln!("[reamesh] {} is not the file the host listed, asking for the list again", fd.meta.path);
        fd.stale = true;
        fd.doubted.get_or_insert_with(Instant::now);
        fd.got = got;
    }

    /// The project does without this file after all: as if it had never been listed.
    fn forget(&mut self, idx: usize) {
        self.put_aside(idx);
        let fd = self.files.remove(idx);
        self.total = self.total.saturating_sub(fd.meta.size);
        if fd.tmp != fd.dest {
            let _ = fs::remove_file(&fd.tmp);
        }
        let inflight = self.inflight.values_mut().map(|(p, _)| p);
        for p in self.queue.iter_mut().chain(&mut self.media).chain(inflight) {
            if p.file > idx {
                p.file -= 1;
            }
        }
    }

    /// Why this download can't be finished any more: the host's list never came to
    /// describe the file it has.
    fn given_up(&self) -> Option<String> {
        let f = self.files.iter().find(|f| {
            f.stale && (f.renewed >= RELIST_MAX || f.doubted.is_some_and(|t| t.elapsed() > RELIST_TIMEOUT))
        })?;
        Some(if f.got.is_empty() {
            "the download stalled".into()
        } else {
            format!("checksum mismatch for {}", f.meta.path)
        })
    }

    /// Fetch a file that was put aside once more, from the owner alone: another
    /// client may still be serving a copy the host has since rewritten in place.
    fn restart(&mut self, idx: usize) -> std::io::Result<()> {
        let fd = &mut self.files[idx];
        let f = fs::OpenOptions::new().read(true).write(true).create(true).truncate(true).open(&fd.tmp)?;
        f.set_len(fd.meta.size)?;
        let pieces = file_pieces(idx, fd.meta.size);
        fd.file = Some(f);
        fd.remaining = pieces.len() as u64;
        fd.owner_only = true;
        fd.stale = false;
        fd.doubted = None;
        self.queue.extend(pieces);
        Ok(())
    }

    /// A file is here and is what the host listed.
    fn finish_file(&mut self, idx: usize) -> std::io::Result<()> {
        let staged = self.dest.is_some();
        let fd = &mut self.files[idx];
        if !staged {
            fs::rename(&fd.tmp, &fd.dest)
                .map_err(|e| std::io::Error::other(format!("finalize {}: {e}", fd.dest.display())))?;
        }
        fd.remaining = 0;
        fd.stale = false;
        fd.complete = true;
        Ok(())
    }
}

fn publish_download_progress(shared: &Shared, dl: &Download) {
    let progress = if dl.total == 0 { 1.0 } else { dl.done as f64 / dl.total as f64 };
    let (done, total) = (dl.done, dl.total);
    let (fdone, ftotal) = (files_done(dl), dl.files.len() as u64);
    set_status(shared, |s| {
        s.progress = progress;
        s.done_bytes = done;
        s.total_bytes = total;
        s.files_done = fdone;
        s.files_total = ftotal;
    });
}

/// Existing files under the staging root, indexed by size (cheap: no
/// hashing). Same-size candidates are hashed lazily when a manifest entry
/// might match one, so a re-download reuses bytes already on disk.
fn build_reuse_index(root: &Path) -> HashMap<u64, Vec<PathBuf>> {
    let mut idx: HashMap<u64, Vec<PathBuf>> = HashMap::new();
    // A partial index (budget exhausted on a huge staging root) is still a
    // valid index: it just reuses less.
    walk_bounded(root, |entry, meta| {
        if meta.is_file() && !entry.file_name().to_string_lossy().starts_with(".reamesh-part-") {
            idx.entry(meta.len()).or_default().push(entry.path());
        }
    });
    idx
}

/// Files of this download already fully on disk (reused or completed).
fn files_done(dl: &Download) -> u64 {
    dl.files.iter().filter(|f| f.remaining == 0).count() as u64
}

/// Whether `path` already holds exactly the file `meta` describes.
///
/// A size match alone proves nothing: two takes of the same length, or a stem
/// re-rendered in place, collide constantly, so an entry the host has not
/// hashed yet is always re-downloaded rather than assumed identical. (Hashes
/// are empty only while the owner's first hashing pass is still running, or for
/// a file that changed under the walk; the dedup path below already refuses to
/// reuse bytes on an empty hash for the same reason.)
fn file_matches(path: &Path, meta: &FileMeta, cancel: &AtomicBool) -> bool {
    if meta.hash.is_empty() {
        return false;
    }
    match fs::metadata(path) {
        Ok(m) if m.is_file() && m.len() == meta.size => {
            blake3_file_until(path, &mut || cancel.load(Ordering::Relaxed)).ok().as_deref() == Some(meta.hash.as_str())
        }
        _ => false,
    }
}

/// Turn a manifest into the per-file download plan: skip files already present
/// byte-for-byte (resume), copy in identical files found elsewhere under the
/// staging root (dedup), and queue chunk requests for the rest.
///
/// The manifest is the host's word, so it is vetted before anything touches
/// the disk: an entry with an unsafe path (see `safe_relative_path`) or a
/// repeated one is skipped, a file over `MAX_FILE_BYTES` or a project over
/// `MAX_PROJECT_BYTES` fails the join (`TOO_LARGE_MESSAGE`), and so does a
/// project whose missing files won't fit on the disk (`DISK_SPACE_MESSAGE`).
///
/// Hashes and copies whole files, so it runs on a blocking task. `staged`: `dir`
/// is a linked folder (`Download::dest`). Stops with an error once `cancel` is
/// set.
fn plan_download(
    dir: &Path,
    staged: bool,
    reuse_root: &Path,
    files: Vec<FileMeta>,
    cancel: &AtomicBool,
) -> std::io::Result<DownloadPlan> {
    let stopped = || {
        if cancel.load(Ordering::Relaxed) { Err(std::io::Error::other("cancelled")) } else { Ok(()) }
    };
    let mut out = DownloadPlan::default();
    let mut seen: HashSet<String> = HashSet::new();
    let mut plan: Vec<(FileMeta, PathBuf, bool)> = Vec::new();
    let mut total: u64 = 0;
    let mut needed: u64 = 0;
    for meta in files {
        let Some(rel) = safe_relative_path(&meta.path) else {
            eprintln!("[reamesh] skipping unsafe path in manifest: {:?}", meta.path);
            continue;
        };
        // Nothing a real host lists (see `build_manifest`), and a copy's link and
        // backups are not for a host to write.
        if meta.path.split('/').any(skip_in_manifest) {
            eprintln!("[reamesh] skipping hidden path in manifest: {:?}", meta.path);
            continue;
        }
        if !seen.insert(path_key(&meta.path)) {
            eprintln!("[reamesh] skipping repeated path in manifest: {:?}", meta.path);
            continue;
        }
        total = total
            .checked_add(meta.size)
            .filter(|&t| meta.size <= MAX_FILE_BYTES && t <= MAX_PROJECT_BYTES)
            .ok_or_else(|| std::io::Error::other(TOO_LARGE_MESSAGE))?;
        let dest = dir.join(&rel);
        // Already on disk (a prior attempt)?
        let present = file_matches(&dest, &meta, cancel);
        stopped()?;
        if !present {
            needed += meta.size; // bounded by `total`
        }
        plan.push((meta, dest, present));
    }
    if !space_for(dir, needed) {
        return Err(std::io::Error::other(DISK_SPACE_MESSAGE));
    }
    if staged {
        for (_, dest, present) in &plan {
            if !present && dest.symlink_metadata().is_ok() {
                check_movable(dest).map_err(std::io::Error::other)?;
            }
        }
    }

    let reuse = build_reuse_index(reuse_root);
    for (meta, dest, present) in plan {
        stopped()?;
        let idx = out.files.len();
        out.total += meta.size;
        let tmp = dest.with_file_name(format!(
            ".reamesh-part-{}",
            dest.file_name().unwrap_or_default().to_string_lossy()
        ));

        // Or an identical copy elsewhere under the staging root (another
        // session's download of the same project)?
        let reused = present
            || (!meta.hash.is_empty()
                && reuse
                    .get(&meta.size)
                    .and_then(|cands| {
                        cands.iter().find(|p| {
                            p.as_path() != dest
                                && blake3_file_until(p, &mut || cancel.load(Ordering::Relaxed)).ok().as_deref() == Some(meta.hash.as_str())
                        })
                    })
                    .map(|src| {
                        let to = if staged { &tmp } else { &dest };
                        dest.parent().map(fs::create_dir_all).transpose().is_ok()
                            && fs::copy(src, to).is_ok()
                    })
                    .unwrap_or(false));
        stopped()?;
        let media = is_media_path(&meta.path);
        if reused {
            out.done += meta.size;
            // A copy for a linked folder still has to take its place.
            let tmp = if staged && !present { tmp } else { dest.clone() };
            out.files.push(FileDl::new(meta, tmp, dest, None, 0));
            continue;
        }

        // Need it: write chunks (possibly out of order) into a sparse temp.
        if let Some(parent) = dest.parent() {
            fs::create_dir_all(parent)?;
        }
        let f = fs::OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(true)
            .open(&tmp)?;
        f.set_len(meta.size)?;
        let pieces = file_pieces(idx, meta.size);
        let remaining = pieces.len() as u64;
        if remaining == 0 {
            drop(f); // empty file: complete immediately
            if !staged {
                fs::rename(&tmp, &dest)?;
            }
            out.files.push(FileDl::new(meta, tmp, dest, None, 0));
            continue;
        }
        // Media waits for the project file (release_media orders it by
        // timeline position); everything else goes first, so the project can
        // open as soon as the small stuff is here.
        for p in pieces {
            if media {
                out.media.push(p);
            } else {
                out.queue.push_back(p);
            }
        }
        out.files.push(FileDl::new(meta, tmp, dest, Some(f), remaining));
    }
    Ok(out)
}

/// `plan_download` and `adopt` in one step.
#[cfg(test)]
fn download_build(dl: &mut Download, files: Vec<FileMeta>) -> std::io::Result<()> {
    let plan = plan_download(&dl.dir, dl.dest.is_some(), &dl.reuse_root, files, &AtomicBool::new(false))?;
    dl.adopt(plan);
    Ok(())
}

#[cfg(test)]
mod transfer_safety_tests {
    use super::*;

    #[test]
    fn media_paths_outside_the_project_are_unsafe() {
        for ok in ["", "Audio/kick.wav", "Audio\\kick.wav", "kick.wav", "Sub/inner.rpp", "~kick.wav", "a b/c d.wav"] {
            assert!(!media_path_unsafe(ok), "{ok:?} should be fine");
        }
        for bad in [
            "/Users/x/Music/secret.wav",
            "\\\\host\\share\\x.wav",
            "//host/share/x.wav",
            "C:\\Users\\x\\a.wav",
            "C:a.wav",
            "Audio/../../secret.wav",
            "../secret.wav",
            "./kick.wav",
            "Audio//kick.wav",
            "Audio/",
            "~/Music/x.wav",
            "kick.wav:stream",
            "file:///etc/passwd",
            "say \"hi\".wav",
            "a\u{0}b.wav",
            "a\nb.wav",
        ] {
            assert!(media_path_unsafe(bad), "{bad:?} should be refused");
        }
    }

    #[test]
    fn unsafe_file_lines_are_found_at_any_depth_and_quoting() {
        let item = |file_line: &str| {
            format!("<ITEM\n  POSITION 0\n  <SOURCE SECTION\n    LENGTH 1\n    <SOURCE WAVE\n      {file_line}\n    >\n  >\n>\n")
        };
        assert!(!chunk_has_unsafe_file_path(&item("FILE \"Audio/kick.wav\"")));
        assert!(!chunk_has_unsafe_file_path(&item("FILE \"Audio/kick.wav\" 1")));
        assert!(chunk_has_unsafe_file_path(&item("FILE \"/etc/hosts\"")));
        assert!(chunk_has_unsafe_file_path(&item("FILE /etc/hosts")), "unquoted");
        assert!(chunk_has_unsafe_file_path(&item("file \"/etc/hosts\"")), "any case");
        assert!(chunk_has_unsafe_file_path(&item("\tFILE '/etc/hosts'")));
        assert!(chunk_has_unsafe_file_path(&item("FILE `say \"x\".wav`")), "a path with a double quote");
        assert!(chunk_has_unsafe_file_path(&item("FILE \"Audio/kick.wav")), "unterminated quote");
        assert!(chunk_has_unsafe_file_path(&item("FILE \"\\\\srv\\share\\a.wav\"")));
        // Other keywords and payload lines are not FILE lines.
        assert!(!chunk_has_unsafe_file_path("<ITEM\n  NAME \"FILE /etc/hosts\"\n  FILEX /etc/hosts\n>\n"));
        assert!(!chunk_has_unsafe_file_path("<VST \"VST: x\" x.vst 0\n  RklMRSAvZXRj\n>\n"));
    }

    #[test]
    fn unsafe_media_paths_drop_items_and_track_fields() {
        let mut cs = json!({
            "items": {
                "{OK}": { "present": true, "track": "{T}", "chunk": "<ITEM\n<SOURCE WAVE\nFILE \"Audio/a.wav\"\n>\n>\n" },
                "{BAD}": { "present": true, "track": "{T}", "chunk": "<ITEM\n<SOURCE WAVE\nFILE \"/Users/x/a.wav\"\n>\n>\n" },
            },
            "tracks": {
                "{T}": { "name": "FILE /not/a/chunk", "fxchain": "<FXCHAIN\nFILE \"C:\\\\x.wav\"\n>\n", "vol": 1.0 },
                "{U}": { "env": "<VOLENV2\nFILE \"../x\"\n>\n" },
            },
            "project": { "project": { "notes": "FILE /etc/hosts" } },
        });
        reject_unsafe_media_paths(&mut cs, "test");
        assert!(cs["items"].get("{OK}").is_some());
        assert!(cs["items"].get("{BAD}").is_none(), "the whole item goes, not just its chunk");
        assert!(cs["tracks"]["{T}"].get("fxchain").is_none());
        assert_eq!(cs["tracks"]["{T}"]["name"], "FILE /not/a/chunk", "scalar fields are not chunks");
        assert!(cs["tracks"].get("{U}").is_none(), "an emptied track entry is removed");
        assert_eq!(cs["project"]["project"]["notes"], "FILE /etc/hosts");

        let mut only_bad = json!({ "items": { "{BAD}": { "chunk": "FILE \"/x\"\n" } } });
        reject_unsafe_media_paths(&mut only_bad, "test");
        assert!(only_bad.get("items").is_none());
    }

    #[test]
    fn transfer_paths_refuse_device_names_streams_and_aliases() {
        assert_eq!(safe_relative_path("Audio/kick.wav"), Some(PathBuf::from("Audio").join("kick.wav")));
        assert!(safe_relative_path("Aux 1.wav").is_some());
        assert!(safe_relative_path("console.wav").is_some());
        assert!(safe_relative_path("COM10.wav").is_some());
        for bad in [
            "", "/abs.wav", "../x.wav", "a/../x.wav", "a//b.wav", "./a.wav", "a/", "C:/x.wav",
            "a\\b.wav", "kick.wav:Zone.Identifier", "kick.wav.", "kick.wav ", "Audio /k.wav",
            "CON", "con.wav", "Audio/NUL", "nul.tar.gz", "AUX .wav", "com1.wav", "LPT9", "COM¹.wav",
            "CONOUT$", "a\tb.wav",
        ] {
            assert!(safe_relative_path(bad).is_none(), "{bad:?} should be refused");
        }
    }

    #[test]
    fn staging_folders_are_bound_to_the_owner() {
        let (a, b) = (PeerId::random(), PeerId::random());
        let name = staging_dir_name("My Song", "18c2f9a0-abcd", &a, 0);
        assert!(name.starts_with("My Song-"));
        let tag = &name["My Song-".len()..];
        assert!(tag.len() == 16 && tag.chars().all(|c| c.is_ascii_hexdigit()), "{name}");
        assert_eq!(name, staging_dir_name("My Song", "18c2f9a0-abcd", &a, 0), "stable for a rejoin");
        assert_ne!(name, staging_dir_name("My Song", "18c2f9a0-abcd", &b, 0), "another host can't reuse it");
        let next = staging_dir_name("My Song", "18c2f9a0-abcd", &a, 1);
        assert_ne!(name, next, "a kept folder gets a neighbor");
        assert!(next.starts_with("My Song-") && next.len() == name.len(), "named like any other");
        assert_ne!(name, staging_dir_name("My Song", "18c2f9a0-abce", &a, 0));
    }

    fn test_download(dir: PathBuf) -> Download {
        Download {
            owner: PeerId::random(),
            session_id: "sid".into(),
            session_name: "Song".into(),
            reuse_root: dir.parent().unwrap_or(&dir).to_path_buf(),
            dir,
            dest: None,
            link: None,
            project_file: "Song.rpp".into(),
            auth: String::new(),
            got_manifest: true,
            manifest_req: None,
            files: Vec::new(),
            queue: VecDeque::new(),
            inflight: HashMap::new(),
            senders: HashMap::new(),
            window: DOWNLOAD_WINDOW_MIN,
            peers: Vec::new(),
            next_peer: 0,
            total: 0,
            done: 0,
            last_activity: Instant::now(),
            started: Instant::now(),
            last_progress: Instant::now(),
            verifying: 0,
            media: Vec::new(),
            media_released: false,
            early_ready: false,
            planning: None,
            relisted: None,
        }
    }

    fn meta(path: &str, size: u64, hash: &str) -> FileMeta {
        FileMeta { path: path.into(), size, hash: hash.into() }
    }

    #[test]
    fn join_preview_counts_what_is_still_missing() {
        let root = std::env::temp_dir().join(format!("reamesh-needed-{}", std::process::id()));
        let dir = root.join("Song-0123456789abcdef");
        let files = vec![
            meta("Song.rpp", 10, "h"),
            meta("audio/kick.wav", 100, "h"),
            meta("audio/snare.wav", 1000, "h"),
            meta("Audio/KICK.wav", 100, "h"),
            meta("../escape.wav", 5000, "h"),
        ];

        // Nothing there yet: everything usable counts, once each.
        assert_eq!(bytes_needed(&dir, &files), 1110);
        assert!(available_space(&dir).is_none() && available_space_near(&dir).is_some());

        // A rejoin: the same size counts as there, another size doesn't, and
        // the name outside the folder is never looked at.
        fs::create_dir_all(dir.join("audio")).unwrap();
        fs::write(dir.join("Song.rpp"), [0u8; 10]).unwrap();
        fs::write(dir.join("audio/kick.wav"), [0u8; 99]).unwrap();
        fs::write(root.join("escape.wav"), [0u8; 5000]).unwrap();
        assert_eq!(bytes_needed(&dir, &files), 1100);
        fs::write(dir.join("audio/kick.wav"), [0u8; 100]).unwrap();
        assert_eq!(bytes_needed(&dir, &files), 1000);

        // A hostile manifest can't wrap the sum.
        let huge = vec![meta("a.wav", u64::MAX, ""), meta("b.wav", u64::MAX, "")];
        assert_eq!(bytes_needed(&dir, &huge), u64::MAX);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn download_plan_vets_the_manifest() {
        let root = std::env::temp_dir().join(format!("reamesh-plan-{}", std::process::id()));
        let dir = root.join("Song-0123456789abcdef");
        fs::create_dir_all(&dir).unwrap();

        let mut dl = test_download(dir.clone());
        download_build(
            &mut dl,
            vec![
                meta("Song.rpp", 10, "h1"),
                meta("../escape.wav", 10, ""),
                meta("/abs.wav", 10, ""),
                meta("Audio/NUL.wav", 10, ""),
                meta("audio/Kick.wav", 5, ""),
                meta("Audio/kick.wav", 5, ""),
            ],
        )
        .unwrap();
        let planned: Vec<&str> = dl.files.iter().map(|f| f.meta.path.as_str()).collect();
        assert_eq!(planned, ["Song.rpp", "audio/Kick.wav"], "unsafe and repeated entries are skipped");
        assert!(!dl.files[0].owner_only, "a hashed file may come from any member");
        assert!(dl.files[1].owner_only, "an unhashed one only from the owner");
        assert!(!root.join("escape.wav").exists());
        download_cleanup(&mut Some(dl));

        let mut dl = test_download(dir.clone());
        let err = download_build(&mut dl, vec![meta("Song.rpp", MAX_FILE_BYTES + 1, "")]).unwrap_err();
        assert_eq!(err.to_string(), TOO_LARGE_MESSAGE);
        let mut dl = test_download(dir.clone());
        let err = download_build(&mut dl, vec![meta("a.wav", u64::MAX, ""), meta("b.wav", u64::MAX, "")]).unwrap_err();
        assert_eq!(err.to_string(), TOO_LARGE_MESSAGE, "sizes can't wrap the total");
        let many: Vec<FileMeta> = (0..5).map(|i| meta(&format!("f{i}.wav"), MAX_FILE_BYTES, "")).collect();
        let mut dl = test_download(dir.clone());
        assert_eq!(download_build(&mut dl, many).unwrap_err().to_string(), TOO_LARGE_MESSAGE);
        assert!(dl.files.is_empty() && !dir.join(".reamesh-part-f0.wav").exists(), "nothing touched the disk");

        // A plan that would need more than the disk has: just past free space
        // minus the reserve (with slack for the disk filling up meanwhile),
        // split into files under the per-file cap. The guard keeps the total
        // under the project cap, so only the disk check can refuse it.
        if let Some(free) = available_space(&dir)
            && free < MAX_PROJECT_BYTES - DISK_RESERVE
        {
            let mut dl = test_download(dir.clone());
            let mut left = free.saturating_sub(DISK_RESERVE) + (64 << 20);
            let mut files = Vec::new();
            while left > 0 {
                let size = left.min(MAX_FILE_BYTES);
                files.push(meta(&format!("big{}.wav", files.len()), size, ""));
                left -= size;
            }
            assert_eq!(download_build(&mut dl, files).unwrap_err().to_string(), DISK_SPACE_MESSAGE);
        }
        assert_eq!(file_pieces(0, 3 * CHUNK_SIZE + 1).len(), 4);
        let _ = fs::remove_dir_all(&root);
    }

    /// A scratch folder holding a project file, linked to `owner`.
    fn linked_folder(tag: &str, owner: &PeerId, body: &[u8]) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("reamesh-link-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("Song.rpp"), body).unwrap();
        let link = CopyLink {
            project: "p".repeat(32),
            owner: owner.to_string(),
            project_file: "Song.rpp".into(),
            name: "Song".into(),
            hash: blake3_file(&dir.join("Song.rpp")).unwrap(),
        };
        write_link(&dir, &link).unwrap();
        dir
    }

    #[test]
    fn a_link_matches_only_project_and_host_together() {
        let (owner, stranger) = (PeerId::random(), PeerId::random());
        let dir = linked_folder("match", &owner, b"base");
        let project = "p".repeat(32);
        let base = blake3_file(&dir.join("Song.rpp")).unwrap();
        let files = |hash: &str| vec![meta("Song.rpp", 4, hash)];
        let check = |id: Option<&str>, who: &PeerId, overwrite: bool, hash: &str| {
            check_dest(&dir, overwrite, id, who, "Song.rpp", &files(hash))
        };
        // Same as the base (an update), same as the host (nothing to do).
        assert_eq!(check(Some(&project), &owner, false, "other"), Ok(base.clone()));
        fs::write(dir.join("Song.rpp"), b"host").unwrap();
        let host = blake3_file(&dir.join("Song.rpp")).unwrap();
        assert_eq!(check(Some(&project), &owner, false, &host), Ok(base.clone()));
        // Neither: a local edit. Overwriting is the only way past that.
        assert_eq!(check(Some(&project), &owner, false, "other"), Err(LOCAL_CHANGED_MESSAGE.into()));
        assert_eq!(check(Some(&project), &owner, true, "other"), Ok(base.clone()));
        // Another host with a copied id, or another project: overwriting or not.
        for overwrite in [false, true] {
            assert_eq!(check(Some(&project), &stranger, overwrite, &host), Err(LINK_FOREIGN_MESSAGE.into()));
            assert_eq!(check(Some("q"), &owner, overwrite, &host), Err(LINK_FOREIGN_MESSAGE.into()));
            assert_eq!(check(None, &owner, overwrite, &host), Err(LINK_FOREIGN_MESSAGE.into()));
        }
        // A relative path means nothing to a user's folder.
        let relative = check_dest(Path::new("Song"), false, Some(&project), &owner, "Song.rpp", &files(&host));
        assert_eq!(relative, Err(LINK_MISSING_MESSAGE.into()));
        assert_eq!(
            project_id_of(r#"{"project":"0123456789abcdef0123456789abcdef"}"#).as_deref(),
            Some("0123456789abcdef0123456789abcdef")
        );
        for bad in ["", "{}", r#"{"project":"short"}"#, r#"{"project":"0123456789ABCDEF0123456789ABCDEF"}"#, r#"{"project":7}"#] {
            assert_eq!(project_id_of(bad), None, "{bad}");
        }
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_sweep_leaves_a_kept_copy_alone() {
        let root = std::env::temp_dir().join(format!("reamesh-prune-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        for name in ["Kept-1", "Stale-2"] {
            fs::create_dir_all(root.join(name)).unwrap();
            fs::write(root.join(name).join("Song.rpp"), b"x").unwrap();
        }
        fs::write(root.join("Kept-1").join(KEEP_FILE), b"").unwrap();
        std::thread::sleep(Duration::from_millis(20));
        prune_older_than(&root, &[], Duration::ZERO);
        assert!(root.join("Kept-1/Song.rpp").exists(), "kept, however old");
        assert!(!root.join("Stale-2").exists(), "old and not kept");
        let _ = fs::remove_dir_all(&root);
    }

    /// Going back into a session was cancelled at REAPER's question, or before.
    #[test]
    fn an_own_version_goes_back_when_nothing_was_opened() {
        let owner = PeerId::random();
        let dir = linked_folder("back", &owner, b"as the session left it");
        let file = dir.join("Song.rpp");
        let host = blake3::hash(b"the host's").to_hex().to_string();
        let backups = || fs::read_dir(dir.join(BACKUP_DIR)).map_or(0, |d| d.count());
        // `landed`: what is there by then, the host's version or nothing yet.
        let join = |landed: Option<&[u8]>| {
            fs::write(&file, b"my own").unwrap();
            let kept = keep_own_version(&dir, "Song.rpp", &[meta("Song.rpp", 10, &host)]).unwrap().expect("not kept");
            let mut l = read_link(&dir).unwrap();
            l.hash = host.clone();
            write_link(&dir, &l).unwrap();
            if let Some(bytes) = landed {
                fs::write(&file, bytes).unwrap();
            }
            kept
        };
        for landed in [None, Some(&b"the host's"[..])] {
            let kept = join(landed);
            assert!(put_own_version_back(&dir, &kept));
            assert_eq!((fs::read(&file).unwrap(), backups()), (b"my own".to_vec(), 0));
            assert!(!put_own_version_back(&dir, &kept), "once");
        }
        // Saved there in the meantime: that is newer, and both stay.
        let kept = join(Some(b"saved meanwhile"));
        assert!(!put_own_version_back(&dir, &kept));
        assert_eq!((fs::read(&file).unwrap(), fs::read(dir.join(&kept)).unwrap()), (b"saved meanwhile".to_vec(), b"my own".to_vec()));
        for wrong in ["", "Song.rpp", "Media/1/Song.rpp", BACKUP_DIR] {
            assert!(!put_own_version_back(&dir, wrong), "{wrong}");
        }
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_peer_is_dialed_in_the_lan_first() {
        let (a, b) = (PeerId::random(), PeerId::random());
        let at = |addr: &str| addr.parse::<Multiaddr>().unwrap();
        let mut found = vec![
            (a, at("/ip4/100.115.156.120/tcp/4001")),
            (b, at("/ip4/100.64.0.9/tcp/4001")),
            (a, at("/ip4/10.0.0.203/tcp/4001")),
            (a, at("/ip4/10.0.0.203/udp/4001/quic-v1")),
        ];
        let sorted = [found[2].clone(), found[3].clone(), found[0].clone(), found[1].clone()];
        lan_first(&mut found, &[]);
        assert_eq!(found, sorted);
    }

    #[test]
    fn hidden_folders_stay_out_of_every_manifest() {
        let root = std::env::temp_dir().join(format!("reamesh-hidden-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join(".reamesh-backup/170/Audio")).unwrap();
        fs::create_dir_all(root.join("Audio")).unwrap();
        fs::write(root.join(".reamesh-backup/170/Audio/old.wav"), b"old").unwrap();
        fs::write(root.join(".reamesh-link.json"), b"{}").unwrap();
        fs::write(root.join("Audio/new.wav"), b"new").unwrap();
        let listed: Vec<String> = build_manifest(&root).unwrap().into_iter().map(|f| f.path).collect();
        assert_eq!(listed, ["Audio/new.wav"]);
        for hidden in [".reamesh-backup/170/Audio/old.wav", "Audio/.x/old.wav", ".reamesh-link.json"] {
            assert!(hidden.split('/').any(skip_in_manifest), "{hidden}");
        }
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn linked_folders_are_in_the_manifest_and_cycles_end() {
        let root = std::env::temp_dir().join(format!("reamesh-linked-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let (dir, samples) = (root.join("Song"), root.join("Samples"));
        fs::create_dir_all(&dir).unwrap();
        fs::create_dir_all(samples.join("Drums")).unwrap();
        fs::write(samples.join("Drums/kick.wav"), b"kick").unwrap();
        #[cfg(unix)]
        let link = |target: &Path, at: PathBuf| std::os::unix::fs::symlink(target, at).unwrap();
        // A junction needs no privilege, unlike a symlink.
        #[cfg(windows)]
        let link = |target: &Path, at: PathBuf| {
            let made = std::process::Command::new("cmd").args(["/C", "mklink", "/J"]).arg(at).arg(target).output();
            assert!(made.unwrap().status.success());
        };
        link(&samples, dir.join("Media"));
        link(&samples, dir.join("Audio"));
        link(&samples, samples.join("Again"));
        link(&dir, samples.join("Back"));
        let listed: Vec<String> = build_manifest(&dir).unwrap().into_iter().map(|f| f.path).collect();
        assert_eq!(listed, ["Audio/Drums/kick.wav", "Media/Drums/kick.wav"]);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn a_cancelled_or_dropped_plan_leaves_no_temp_files() {
        let root = std::env::temp_dir().join(format!("reamesh-cancel-{}", std::process::id()));
        let dir = root.join("Song-0123456789abcdef");
        fs::create_dir_all(&dir).unwrap();
        let part = dir.join(".reamesh-part-a.wav");
        let files = || vec![meta("a.wav", 5, "h")];
        assert!(plan_download(&dir, false, &root, files(), &AtomicBool::new(true)).is_err());
        assert!(!part.exists());
        let plan = plan_download(&dir, false, &root, files(), &AtomicBool::new(false)).unwrap();
        assert!(part.exists());
        drop(plan);
        assert!(!part.exists());
        let _ = fs::remove_dir_all(&root);
    }

    /// Once the project is open, a download that breaks off ends the loading
    /// phase, not the session.
    #[test]
    fn a_failed_background_download_keeps_the_session_ready() {
        let mut s = StatusState { state: "ready".into(), background: true, ..Default::default() };
        note_download_failed(&mut s, true, "the download stalled".into());
        assert_eq!((s.state.as_str(), s.background), ("ready", false));
        let mut s = StatusState { state: "downloading".into(), ..Default::default() };
        note_download_failed(&mut s, false, "the download stalled".into());
        assert_eq!((s.state.as_str(), s.message.as_deref()), ("failed", Some("the download stalled")));
    }

    /// A folder the user can't open (on a desktop the project shares with
    /// everything else) is left out instead of failing the whole manifest.
    #[cfg(unix)]
    #[test]
    fn an_unreadable_subfolder_does_not_fail_the_manifest() {
        use std::os::unix::fs::PermissionsExt;
        let root = std::env::temp_dir().join(format!("reamesh-unreadable-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("Locked")).unwrap();
        fs::create_dir_all(root.join("Media")).unwrap();
        fs::write(root.join("Locked/secret.wav"), b"x").unwrap();
        fs::write(root.join("Media/take.wav"), b"y").unwrap();
        fs::write(root.join("Song.rpp"), b"<REAPER_PROJECT\n>").unwrap();
        fs::set_permissions(root.join("Locked"), fs::Permissions::from_mode(0o000)).unwrap();
        let listed: Vec<String> = build_manifest(&root).map(|v| v.into_iter().map(|f| f.path).collect()).unwrap();
        fs::set_permissions(root.join("Locked"), fs::Permissions::from_mode(0o755)).unwrap();
        assert!(listed.contains(&"Media/take.wav".to_string()));
        assert!(listed.contains(&"Song.rpp".to_string()));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn a_host_cannot_write_a_copys_link_or_backups() {
        let root = std::env::temp_dir().join(format!("reamesh-plant-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let dir = root.join("Song-0123456789abcdef");
        fs::create_dir_all(&dir).unwrap();
        let mut dl = test_download(dir);
        download_build(
            &mut dl,
            vec![
                meta(".reamesh-link.json", 2, "a"),
                meta(".reamesh-backup/1/x.wav", 2, "b"),
                meta("Audio/.hidden/x.wav", 2, "c"),
                meta("Song.rpp", 2, "d"),
            ],
        )
        .unwrap();
        let planned: Vec<&str> = dl.files.iter().map(|f| f.meta.path.as_str()).collect();
        assert_eq!(planned, ["Song.rpp"]);
        download_cleanup(&mut Some(dl));
        let _ = fs::remove_dir_all(&root);
    }

    /// A finished download of `Song.rpp` and `Audio/a.wav` over an older copy of
    /// both, waiting under temp names.
    fn finished_download(tag: &str, overwrite: bool) -> Download {
        let owner = PeerId::random();
        let dir = linked_folder(tag, &owner, b"old project");
        fs::create_dir_all(dir.join("Audio")).unwrap();
        fs::write(dir.join("Audio/a.wav"), b"old a").unwrap();
        let base = blake3_file(&dir.join("Song.rpp")).unwrap();
        let mut dl = test_download(dir.clone());
        dl.dest = Some(DestJoin { overwrite, base });
        for (path, body) in [("Audio/a.wav", &b"new a"[..]), ("Song.rpp", &b"new project"[..])] {
            let dest = dir.join(path);
            let name = dest.file_name().unwrap().to_string_lossy().into_owned();
            let tmp = dest.with_file_name(format!(".reamesh-part-{name}"));
            fs::write(&tmp, body).unwrap();
            dl.files.push(FileDl::new(meta(path, body.len() as u64, "h"), tmp, dest, None, 0));
        }
        dl
    }

    /// `Song.rpp` (one piece) and `Audio/a.wav` (two) on their way.
    fn running_download(tag: &str) -> Download {
        let root = std::env::temp_dir().join(format!("reamesh-dl-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("Song-sid")).unwrap();
        let mut dl = test_download(root.join("Song-sid"));
        download_build(&mut dl, vec![meta("Song.rpp", 10, "p1"), meta("Audio/a.wav", CHUNK_SIZE + 5, "a1")]).unwrap();
        dl
    }

    /// Let every piece of a file arrive.
    fn arrive(dl: &mut Download, idx: usize) {
        dl.queue.retain(|p| p.file != idx);
        dl.media.retain(|p| p.file != idx);
        dl.done += dl.files[idx].meta.size;
        dl.files[idx].remaining = 0;
        dl.files[idx].file = None;
    }

    fn plan_of(dl: &Download, files: Vec<FileMeta>) -> DownloadPlan {
        plan_download(&dl.dir, false, &dl.reuse_root, files, &AtomicBool::new(false)).unwrap()
    }

    #[test]
    fn a_file_listed_anew_replaces_the_one_on_its_way() {
        let mut dl = running_download("renewed");
        arrive(&mut dl, 0);
        dl.doubt(0, "p2".into());
        assert!(dl.files[0].stale && !dl.files[0].arrived());
        assert_eq!((dl.done, dl.total), (0, CHUNK_SIZE + 15), "what was dropped doesn't count any more");
        assert!(!dl.queue.iter().any(|p| p.file == 0), "nothing more of the old one is asked for");

        let plan = plan_of(&dl, vec![meta("Audio/new.wav", 3, "n"), meta("Song.rpp", 20, "p2")]);
        dl.merge(plan);
        assert_eq!(dl.files.len(), 3);
        assert_eq!((dl.files[0].meta.size, dl.files[0].renewed), (20, 1));
        assert!(!dl.files[0].stale && dl.files[0].owner_only, "only the host has the new one for sure");
        assert_eq!(dl.files[2].meta.path, "Audio/new.wav");
        assert_eq!(dl.total, CHUNK_SIZE + 5 + 20 + 3);
        assert_eq!(dl.queue.iter().map(|p| p.file).collect::<Vec<_>>(), [0]);
        let mut media: Vec<usize> = dl.media.iter().map(|p| p.file).collect();
        media.sort();
        assert_eq!(media, [1, 1, 2]);
        let root = dl.reuse_root.clone();
        download_cleanup(&mut Some(dl));
        let _ = fs::remove_dir_all(root);
    }

    #[tokio::test]
    async fn a_new_list_touches_only_what_is_still_to_come() {
        let (mut dl, named) = (running_download("relist"), Mutex::new(String::new()));
        let (plan_tx, mut plan_rx) = tokio::sync::mpsc::unbounded_channel::<PlanResult>();
        // The project is here: neither its successor nor what that uses is wanted.
        arrive(&mut dl, 0);
        dl.finish_file(0).unwrap();
        let list = |p: &str, a: &str| {
            vec![meta("Song.rpp", 10, p), meta("Audio/a.wav", CHUNK_SIZE + 5, a), meta("Audio/b.wav", 4, "b")]
        };
        adopt_new_list(&named, &mut dl, &plan_tx, list("p2", "a1"), "Song.rpp", "newer".into()).unwrap();
        assert!(dl.planning.is_none(), "nothing changed for this download");
        assert_eq!(dl.files[0].meta.hash, "p1");
        assert_eq!(named.lock().unwrap().as_str(), "", "those plugins are another file's");

        // The host's media is another take now, and it is already here whole.
        arrive(&mut dl, 1);
        dl.doubt(1, "a2".into());
        adopt_new_list(&named, &mut dl, &plan_tx, list("p2", ""), "Song.rpp", String::new()).unwrap();
        assert!(dl.planning.is_none() && dl.files[1].stale, "not hashed yet: no description to go by");
        assert_eq!(dl.files[1].tries, 0);
        adopt_new_list(&named, &mut dl, &plan_tx, list("p2", "a2"), "Song.rpp", String::new()).unwrap();
        assert!(dl.files[1].complete && dl.planning.is_none(), "the bytes are the ones on the new list");
        assert_eq!(dl.done, dl.total);
        assert!(plan_rx.try_recv().is_err());
        let root = dl.reuse_root.clone();
        let _ = fs::remove_dir_all(root);
    }

    #[tokio::test]
    async fn the_plugin_list_follows_the_project_file() {
        let (mut dl, named) = (running_download("relist-meta"), Mutex::new(String::new()));
        let (plan_tx, mut plan_rx) = tokio::sync::mpsc::unbounded_channel::<PlanResult>();
        dl.doubt(0, String::new());
        let unhashed = vec![meta("Song.rpp", 12, "")];
        adopt_new_list(&named, &mut dl, &plan_tx, unhashed, "Song.rpp", "early".into()).unwrap();
        assert_eq!(named.lock().unwrap().as_str(), "");
        assert_eq!(dl.files.len(), 2, "that may still be the project the list was made for");
        let list = vec![meta("Song.rpp", 12, "p2"), meta("Audio/b.wav", 4, "b")];
        adopt_new_list(&named, &mut dl, &plan_tx, list, "Song.rpp", "fitting".into()).unwrap();
        assert_eq!(named.lock().unwrap().as_str(), "fitting");
        assert!(dl.planning.is_some() && !download_idle(&dl));
        let (_, plan) = plan_rx.recv().await.unwrap();
        dl.planning = None;
        dl.merge(plan.unwrap());
        assert_eq!(dl.files[0].meta, meta("Song.rpp", 12, "p2"));
        assert_eq!(dl.files.len(), 2, "nobody asks for what only the old project used");
        assert_eq!(dl.files[1].meta.path, "Audio/b.wav", "the new project may use it");
        assert_eq!((dl.total, dl.done), (16, 0));
        assert!(dl.queue.iter().chain(&dl.media).all(|p| p.file < 2));
        let root = dl.reuse_root.clone();
        download_cleanup(&mut Some(dl));
        let _ = fs::remove_dir_all(root);
    }

    #[test]
    fn forgetting_a_file_leaves_the_others_as_they_are() {
        let mut dl = running_download("forget");
        let plan = plan_of(&dl, vec![meta("Audio/b.wav", CHUNK_SIZE + 7, "b1")]);
        dl.merge(plan);
        let tmp = dl.files[1].tmp.clone();
        assert!(tmp.exists());
        dl.forget(1);
        assert!(!tmp.exists());
        let left: Vec<(&str, usize)> = dl
            .files
            .iter()
            .enumerate()
            .map(|(i, f)| (f.meta.path.as_str(), dl.queue.iter().chain(&dl.media).filter(|p| p.file == i).count()))
            .collect();
        assert_eq!(left, [("Song.rpp", 1), ("Audio/b.wav", 2)]);
        assert_eq!((dl.done, dl.total), (0, 10 + CHUNK_SIZE + 7));
        let root = dl.reuse_root.clone();
        download_cleanup(&mut Some(dl));
        let _ = fs::remove_dir_all(root);
    }

    #[test]
    fn a_look_that_is_cut_short_knows_the_new_files() {
        let listed = [meta("Song.rpp", 10, "p1"), meta("Audio/a.wav", 5, "a1"), meta("Audio/b.wav", 5, "b1")];
        let walked = vec![meta("Song.rpp", 12, ""), meta("Audio/a.wav", 5, ""), meta("Audio/b.wav", 9, ""), meta("Audio/c.wav", 7, "")];
        assert_eq!(
            known_so_far(walked, &listed, "Song.rpp"),
            [meta("Song.rpp", 10, "p1"), meta("Audio/a.wav", 5, "a1"), meta("Audio/b.wav", 9, ""), meta("Audio/c.wav", 7, "")]
        );
    }

    #[tokio::test]
    async fn bytes_that_never_match_are_given_up() {
        let (mut dl, named) = (running_download("never-matches"), Mutex::new(String::new()));
        let (plan_tx, _plan_rx) = tokio::sync::mpsc::unbounded_channel::<PlanResult>();
        for round in 1..=5u32 {
            arrive(&mut dl, 0);
            dl.doubt(0, "wrong".into());
            adopt_new_list(&named, &mut dl, &plan_tx, vec![meta("Song.rpp", 10, "p1")], "Song.rpp", String::new())
                .unwrap();
            assert!(!dl.files[0].complete);
            assert_eq!(dl.files[0].stale, round > 3, "three more tries, then only asking");
            assert!(dl.given_up().is_none());
        }
        dl.files[0].doubted = Instant::now().checked_sub(RELIST_TIMEOUT + Duration::from_secs(1));
        assert_eq!(dl.given_up().as_deref(), Some("checksum mismatch for Song.rpp"));
        // A big file takes its time to come again: that is not the host's delay.
        dl.files[0].tries = 0;
        let list = vec![meta("Song.rpp", 10, "p1")];
        adopt_new_list(&named, &mut dl, &plan_tx, list, "Song.rpp", String::new()).unwrap();
        arrive(&mut dl, 0);
        dl.doubt(0, "wrong".into());
        assert!(dl.given_up().is_none());
        dl.files[0].renewed = RELIST_MAX;
        assert!(dl.given_up().is_some(), "a file that changes all the time isn't followed forever");
        let root = dl.reuse_root.clone();
        download_cleanup(&mut Some(dl));
        let _ = fs::remove_dir_all(root);
    }

    fn backup_roots(dir: &Path) -> Vec<PathBuf> {
        fs::read_dir(dir.join(BACKUP_DIR)).map(|rd| rd.map(|e| e.unwrap().path()).collect()).unwrap_or_default()
    }

    #[test]
    fn committing_a_plain_update_backs_up_everything_it_replaces() {
        let dl = finished_download("commit-plain", false);
        commit_dest(&dl, dl.dest.as_ref().unwrap()).unwrap();
        assert_eq!(fs::read(dl.dir.join("Song.rpp")).unwrap(), b"new project");
        assert_eq!(fs::read(dl.dir.join("Audio/a.wav")).unwrap(), b"new a");
        let roots = backup_roots(&dl.dir);
        assert_eq!(roots.len(), 1);
        assert_eq!(fs::read(roots[0].join("Audio/a.wav")).unwrap(), b"old a");
        assert_eq!(fs::read(roots[0].join("Song.rpp")).unwrap(), b"old project");
        let _ = fs::remove_dir_all(&dl.dir);
    }

    #[test]
    fn committing_an_overwrite_backs_up_everything() {
        let dl = finished_download("commit-overwrite", true);
        commit_dest(&dl, dl.dest.as_ref().unwrap()).unwrap();
        assert_eq!(fs::read(dl.dir.join("Song.rpp")).unwrap(), b"new project");
        let roots = backup_roots(&dl.dir);
        assert_eq!(fs::read(roots[0].join("Song.rpp")).unwrap(), b"old project");
        assert_eq!(fs::read(roots[0].join("Audio/a.wav")).unwrap(), b"old a");
        let _ = fs::remove_dir_all(&dl.dir);
    }

    #[test]
    fn a_save_during_the_download_stops_the_update() {
        let dl = finished_download("commit-saved", false);
        fs::write(dl.dir.join("Song.rpp"), b"saved in REAPER meanwhile").unwrap();
        let err = commit_dest(&dl, dl.dest.as_ref().unwrap()).unwrap_err();
        assert_eq!(err, LOCAL_CHANGED_MESSAGE);
        assert_eq!(fs::read(dl.dir.join("Song.rpp")).unwrap(), b"saved in REAPER meanwhile");
        assert_eq!(fs::read(dl.dir.join("Audio/a.wav")).unwrap(), b"old a");
        assert!(backup_roots(&dl.dir).is_empty());
        let _ = fs::remove_dir_all(&dl.dir);
    }

    /// The project file goes last, so everything before it has to come back when
    /// it can't land.
    #[cfg(windows)]
    #[test]
    fn a_commit_that_fails_puts_every_old_file_back() {
        use std::os::windows::fs::OpenOptionsExt;
        for overwrite in [false, true] {
            let dl = finished_download(if overwrite { "commit-busy-o" } else { "commit-busy-p" }, overwrite);
            let held = fs::OpenOptions::new().read(true).share_mode(1).open(dl.dir.join("Song.rpp")).unwrap();
            let err = commit_dest(&dl, dl.dest.as_ref().unwrap()).unwrap_err();
            assert!(err.starts_with(LINK_BUSY_MESSAGE) && err.ends_with("Song.rpp"), "{err}");
            drop(held);
            assert_eq!(fs::read(dl.dir.join("Song.rpp")).unwrap(), b"old project");
            assert_eq!(fs::read(dl.dir.join("Audio/a.wav")).unwrap(), b"old a");
            assert_eq!(fs::read(dl.dir.join("Audio/.reamesh-part-a.wav")).unwrap(), b"new a", "back under its temp name");
            assert!(backup_roots(&dl.dir).is_empty(), "no empty backup left behind");
            let _ = fs::remove_dir_all(&dl.dir);
        }
    }

    #[test]
    fn on_disk_path_finds_a_file_named_in_another_case() {
        let dir = std::env::temp_dir().join(format!("reamesh-case-{}", std::process::id()));
        fs::create_dir_all(dir.join("audio/Takes")).unwrap();
        fs::write(dir.join("audio/Takes/kick.wav"), b"kick").unwrap();
        fs::write(dir.join("audio/Übung.wav"), b"u").unwrap();

        // As written: no lookup.
        assert_eq!(on_disk_path(&dir, Path::new("audio/Takes/kick.wav")), dir.join("audio/Takes/kick.wav"));
        // Another case in every part still reaches the file, on any file system.
        let found = on_disk_path(&dir, Path::new("Audio/takes/Kick.WAV"));
        assert_eq!(fs::read(&found).unwrap(), b"kick");
        assert_eq!(fs::canonicalize(&found).unwrap(), fs::canonicalize(dir.join("audio/Takes/kick.wav")).unwrap());
        assert_eq!(fs::read(on_disk_path(&dir, Path::new("AUDIO/übung.wav"))).unwrap(), b"u");
        // A file that isn't there yet goes into the folder that is.
        let fresh = on_disk_path(&dir, Path::new("AUDIO/TAKES/New.wav"));
        assert!(!fresh.exists());
        assert_eq!(fresh.file_name().unwrap(), "New.wav");
        assert_eq!(
            fs::canonicalize(fresh.parent().unwrap()).unwrap(),
            fs::canonicalize(dir.join("audio/Takes")).unwrap()
        );
        // Nothing matches from the first part on: kept as written.
        assert_eq!(on_disk_path(&dir, Path::new("Samples/New/hit.wav")), dir.join("Samples/New/hit.wav"));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn serving_refuses_hidden_special_and_escaping_files() {
        let root = std::env::temp_dir().join(format!("reamesh-serve-{}", std::process::id()));
        let dir = root.join("proj");
        fs::create_dir_all(dir.join("Audio")).unwrap();
        fs::create_dir_all(root.join("outside")).unwrap();
        fs::write(dir.join("Audio/a.wav"), b"audio").unwrap();
        fs::write(dir.join(".hidden.wav"), b"x").unwrap();
        fs::write(dir.join(".reamesh-link.json"), b"{}").unwrap();
        fs::create_dir_all(dir.join(".reamesh-backup/170")).unwrap();
        fs::write(dir.join(".reamesh-backup/170/a.wav"), b"old").unwrap();
        fs::write(dir.join("Audio/a.wav.reapeaks"), b"x").unwrap();
        fs::write(root.join("outside/secret.wav"), b"secret").unwrap();
        #[cfg(unix)]
        {
            std::os::unix::fs::symlink(root.join("outside/secret.wav"), dir.join("Audio/link.wav")).unwrap();
            std::os::unix::fs::symlink(root.join("outside"), dir.join("Linked")).unwrap();
        }

        let (host, guest) = (PeerId::random(), PeerId::random());
        let tok = auth_token("salt", "pw");
        let hosting = Hosting {
            session_id: "sid".into(),
            session_name: "S".into(),
            project_file: "p.rpp".into(),
            files: vec![meta("Audio/a.wav", 5, "abc123")],
            salt: "salt".into(),
            auth: true,
            open_secret: String::new(),
            relays: Vec::new(),
            meta: String::new(),
            ever_listed: HashSet::new(),
            looks: std_mpsc::channel().0,
            doc_admitted: HashSet::new(),
        };
        let ask = |path: &str, scope: ServeScope| {
            let req = prove_request(
                XferRequest::File { path: path.into(), offset: 0, auth: String::new() },
                &tok,
                &guest,
                &host,
            );
            serve_xfer(Some(&hosting), Some(&dir), &tok, &host, &guest, false, &req, &|_| scope)
        };
        match ask("Audio/a.wav", ServeScope::Contained) {
            r @ XferResponse::FileChunk { .. } => {
                assert!(serve_proof_ok(&r, &tok, &host, &guest));
                assert!(!serve_proof_ok(&r, &tok, &guest, &host), "bound to the direction");
                assert!(!serve_proof_ok(&r, &auth_token("salt", "guess"), &host, &guest));
                let XferResponse::FileChunk { hash, data, .. } = r else { unreachable!() };
                assert_eq!(hash, "abc123", "the owner vouches with its manifest hash");
                assert_eq!(data, b"audio");
            }
            other => panic!("unexpected {other:?}"),
        }
        let refused = |r: XferResponse| matches!(r, XferResponse::Error { .. });
        assert!(refused(ask("Audio/a.wav", ServeScope::No)));
        assert!(refused(ask(".hidden.wav", ServeScope::Listed)));
        assert!(refused(ask("Audio/a.wav.reapeaks", ServeScope::Listed)));
        assert!(refused(ask(".reamesh-link.json", ServeScope::Listed)), "a copy's own record");
        assert!(refused(ask(".reamesh-backup/170/a.wav", ServeScope::Listed)), "what a join replaced");
        assert!(refused(ask("Audio", ServeScope::Listed)), "a folder is not a file");
        #[cfg(unix)]
        {
            assert!(refused(ask("Audio/link.wav", ServeScope::Contained)), "a link out of the folder");
            assert!(refused(ask("Linked/secret.wav", ServeScope::Contained)), "a linked folder");
            // The host's own walk followed its link: that one is the user's choice.
            assert!(!refused(ask("Linked/secret.wav", ServeScope::Listed)));
        }
        let _ = fs::remove_dir_all(&root);
    }
}

/// Fill the in-flight window: pull pending pieces and dispatch each to the
/// next serving peer in the rotation.
fn download_pump(swarm: &mut Swarm<Behaviour>, dl: &mut Download) {
    while dl.inflight.len() < dl.window {
        let Some(piece) = dl.queue.pop_front() else { break };
        // A file that failed verification is re-fetched from the owner alone:
        // another client may still be serving a copy the host has since
        // rewritten in place.
        let peer = if dl.files[piece.file].owner_only {
            dl.owner
        } else {
            match dl.next_peer() {
                Some(p) => p,
                None => {
                    dl.queue.push_front(piece);
                    break;
                }
            }
        };
        let me = *swarm.local_peer_id();
        let req = prove_request(dl.request(piece), &dl.auth, &me, &peer);
        let id = swarm.behaviour_mut().xfer.send_request(&peer, req);
        dl.inflight.insert(id, (piece, Instant::now()));
    }
}

/// Drop an in-progress download (if any), removing its partial temp files.
/// Status is the caller's business: this is shared by the failure path and
/// the session-ended paths.
fn download_cleanup(download: &mut Option<Download>) {
    if let Some(dl) = download {
        for f in &dl.files {
            if f.tmp != f.dest {
                let _ = fs::remove_file(&f.tmp);
            }
        }
    }
    *download = None;
}

fn download_fail(download: &mut Option<Download>, shared: &Shared, msg: String) {
    eprintln!("[reamesh] download failed: {msg}");
    let opened = download.as_ref().is_some_and(|dl| dl.early_ready);
    download_cleanup(download);
    set_status(shared, |s| note_download_failed(s, opened, msg));
}

/// `opened`: a progressive join already opened the project.
fn note_download_failed(s: &mut StatusState, opened: bool, msg: String) {
    s.current_file = String::new();
    if opened {
        // The session runs on, only its background download is over: what is
        // still missing is fetched file by file as the extension asks for it,
        // and reported there if it never comes.
        s.background = false;
        return;
    }
    s.state = "failed".into();
    s.message = Some(msg);
}

fn download_finalize(shared: &Shared, download: &mut Option<Download>) {
    let Some(dl) = download.take() else { return };
    if dl.dest.is_none() {
        return report_ready(shared, &dl);
    }
    // A linked folder changes only once the extension has had its say. What it
    // has to read until then is the new project file, wherever that is now.
    let verify = dl
        .files
        .iter()
        .find(|f| f.meta.path == dl.project_file)
        .map_or_else(|| dl.dir.join(&dl.project_file), |f| f.tmp.clone());
    let path = dl.dir.join(&dl.project_file);
    let (total, files) = (dl.total, dl.files.len() as u64);
    *shared.held_commit.lock().unwrap() = Some(dl);
    set_status(shared, |s| {
        s.state = "ready".into();
        s.progress = 1.0;
        s.done_bytes = total;
        s.total_bytes = total;
        s.files_done = files;
        s.files_total = files;
        s.current_file = String::new();
        s.background = false;
        s.project_path = Some(path.to_string_lossy().into_owned());
        s.commit_pending = true;
        s.verify_path = Some(verify.to_string_lossy().into_owned());
    });
}

/// The download is whole and in place.
fn report_ready(shared: &Shared, dl: &Download) {
    let path = dl.dir.join(&dl.project_file);
    eprintln!("[reamesh] download complete: {}", path.display());
    // This copy is now what we serve to (and fetch from) other peers.
    *shared.serve_dir.lock().unwrap() = Some(dl.dir.clone());
    let total = dl.total;
    let files = dl.files.len() as u64;
    set_status(shared, |s| {
        s.state = "ready".into();
        s.progress = 1.0;
        s.done_bytes = total;
        s.total_bytes = total;
        s.files_done = files;
        s.files_total = files;
        s.current_file = String::new();
        s.background = false;
        s.project_path = Some(path.to_string_lossy().into_owned());
        s.commit_pending = false;
        s.verify_path = None;
    });
}

/// See `Reamesh::commit_join`.
fn commit_held(shared: &Shared) -> bool {
    let mut held = shared.held_commit.lock().unwrap().take();
    let Some(dl) = held.as_ref() else { return false };
    if let Some(dest) = &dl.dest {
        if let Err(message) = commit_dest(dl, dest) {
            set_status(shared, |s| {
                s.commit_pending = false;
                s.verify_path = None;
            });
            download_fail(&mut held, shared, message);
            return false;
        }
        // The project file is in place: only now does the link move on.
        if let Some(link) = &dl.link {
            let mut link = link.clone();
            if link.hash.is_empty() {
                link.hash = blake3_file(&dl.dir.join(&dl.project_file)).unwrap_or_default();
            }
            if let Err(e) = write_link(&dl.dir, &link) {
                eprintln!("[reamesh] couldn't update {LINK_FILE}: {e}");
            }
        }
    }
    report_ready(shared, dl);
    true
}

/// Give up a download that is waiting for its commit, leaving the folder as it
/// was and no temp files in it.
fn drop_held_commit(shared: &Shared) {
    let mut held = shared.held_commit.lock().unwrap().take();
    if held.is_some() {
        download_cleanup(&mut held);
        set_status(shared, |s| {
            s.commit_pending = false;
            s.verify_path = None;
        });
    }
}

/// Audio/video by extension. Only decides *ordering* within the download
/// (project text and small files first, media behind them in timeline order)
/// and what counts toward the progressive-join threshold; an unknown extension
/// is simply treated as "small stuff" and downloaded up front.
fn is_media_path(path: &str) -> bool {
    let lower = path.to_ascii_lowercase();
    [
        ".wav", ".aif", ".aiff", ".aifc", ".flac", ".mp3", ".ogg", ".opus", ".m4a", ".aac",
        ".wv", ".w64", ".rf64", ".caf", ".mp4", ".mov", ".mkv", ".avi", ".webm", ".m4v",
        ".mpg", ".mpeg", ".wmv", ".wma", ".mid", ".midi",
    ]
    .iter()
    .any(|ext| lower.ends_with(ext))
}

/// Earliest timeline position each media file is used at, parsed from RPP
/// text: every `FILE "…"` line is attributed to the most recent `POSITION`
/// line (items serialize POSITION before their takes' sources). Paths come
/// back '/'-separated so they compare equal to manifest paths. Files not
/// referenced by any item (or referenced by absolute path) are absent.
fn media_order_from_rpp(text: &str) -> HashMap<String, f64> {
    let mut out: HashMap<String, f64> = HashMap::new();
    let mut position = f64::MAX;
    for line in text.lines() {
        let t = line.trim_start();
        if let Some(rest) = t.strip_prefix("POSITION ") {
            if let Ok(p) = rest.trim().parse::<f64>() {
                position = p;
            }
        } else if let Some(rest) = t.strip_prefix("FILE ") {
            let rest = rest.trim_start();
            let Some(q) = rest.chars().next().filter(|c| matches!(c, '"' | '\'' | '`')) else {
                continue;
            };
            let body = &rest[1..];
            let Some(end) = body.find(q) else { continue };
            let path = body[..end].replace('\\', "/");
            let path = path.strip_prefix("./").unwrap_or(&path).to_string();
            let e = out.entry(path).or_insert(f64::MAX);
            if position < *e {
                *e = position;
            }
        }
    }
    out
}

/// Queue the held-back media pieces once the project file is on disk, in the
/// order the timeline uses them (earliest first), so the arrangement fills in
/// from the left and the start of the song is playable soonest. Media a
/// manifest lists but no item references goes last.
fn release_media(dl: &mut Download) {
    if dl.media_released {
        return;
    }
    let project_idx = dl.files.iter().position(|f| f.meta.path == dl.project_file);
    if let Some(i) = project_idx {
        if !dl.files[i].complete {
            return; // wait for the project file
        }
    }
    dl.media_released = true;
    // In a linked folder the new project file is still under its temp name.
    let project_path = project_idx
        .filter(|_| dl.dest.is_some())
        .map_or_else(|| dl.dir.join(&dl.project_file), |i| dl.files[i].tmp.clone());
    let order = fs::read_to_string(project_path)
        .map(|t| media_order_from_rpp(&t))
        .unwrap_or_default();
    let mut media = std::mem::take(&mut dl.media);
    let key = |p: &Piece| {
        let pos = order.get(&dl.files[p.file].meta.path).copied().unwrap_or(f64::MAX);
        (pos, p.file, p.offset)
    };
    media.sort_by(|a, b| key(a).partial_cmp(&key(b)).unwrap_or(std::cmp::Ordering::Equal));
    dl.queue.extend(media);
}

/// Nothing left to request, receive or verify: the download can finalize.
fn download_idle(dl: &Download) -> bool {
    dl.media_released && dl.media.is_empty() && dl.queue.is_empty() && dl.inflight.is_empty()
        && dl.verifying == 0 && dl.planning.is_none() && !dl.files.iter().any(|f| f.stale)
}

/// Bookkeeping after a file became whole (or right after the plan was built):
/// release the media queue behind the project file, and report the
/// progressive-join `ready` once everything but a substantial amount of media
/// is in place. Idempotent.
fn download_progress_check(shared: &Shared, dl: &mut Download) {
    release_media(dl);
    // A linked folder takes its new files together, at the end: nothing to open
    // early, and the old project stays usable meanwhile.
    if dl.early_ready || !dl.media_released || dl.dest.is_some() {
        return;
    }
    let small_done = dl.files.iter().all(|f| f.media || f.complete);
    let media_left: u64 = dl.files.iter().filter(|f| f.media && !f.complete).map(|f| f.meta.size).sum();
    if !small_done || media_left < PROGRESSIVE_MIN_BYTES {
        return;
    }
    dl.early_ready = true;
    let path = dl.dir.join(&dl.project_file);
    eprintln!(
        "[reamesh] project ready, {} bytes of media still downloading: {}",
        media_left,
        path.display()
    );
    // Serve (and fetch into) this copy from now on; a missing file simply
    // isn't served yet, requesters fall through to the other peers.
    *shared.serve_dir.lock().unwrap() = Some(dl.dir.clone());
    set_status(shared, |s| {
        s.state = "ready".into();
        s.background = true;
        s.project_path = Some(path.to_string_lossy().into_owned());
    });
}

/// Per-tick download upkeep: refresh the serving-peer set (swarming), recover
/// from stalls by requeueing lost in-flight pieces, and keep the window full.
fn download_tick(swarm: &mut Swarm<Behaviour>, shared: &Shared, download: &mut Option<Download>) {
    let Some(dl) = download.as_mut() else { return };
    let mut peers = vec![dl.owner];
    for p in serving_peers(shared).iter() {
        if !peers.contains(p) {
            peers.push(*p);
        }
    }
    dl.peers = peers;

    if !dl.got_manifest {
        // The lobby announcement outlives its host by SESSION_STALE, so a
        // join can be aimed at an owner that just died: give up instead of
        // re-requesting the manifest forever.
        if dl.started.elapsed() > MANIFEST_TIMEOUT {
            return download_fail(download, shared, "the host did not respond".into());
        }
        if dl.manifest_req.is_none() {
            let me = *swarm.local_peer_id();
            let req = prove_request(XferRequest::Manifest { auth: String::new() }, &dl.auth, &me, &dl.owner);
            let id = swarm.behaviour_mut().xfer.send_request(&dl.owner, req);
            dl.manifest_req = Some(id);
            dl.last_activity = Instant::now();
        }
        return;
    }
    if dl.planning.is_some() {
        return;
    }
    if let Some(why) = dl.given_up() {
        return download_fail(download, shared, why);
    }
    ask_for_new_list(swarm, dl);
    // Forward-progress watchdog: requeue-and-retry must not loop forever
    // against peers that accept requests but never deliver.
    if dl.last_progress.elapsed() > DOWNLOAD_STALL_TIMEOUT {
        return download_fail(download, shared, "the download stalled".into());
    }
    // No blanket "nothing for 5s → requeue everything": on a link where the
    // whole window takes longer than that, it discarded every response as
    // stale and never progressed. A request that really dies comes back as an
    // OutboundFailure (timeout / connection closed) and is requeued there.
    download_pump(swarm, dl);
}

/// Client-side: ask the host for its list again when a file it sent isn't the one
/// on it, at most every `RELIST_EVERY`. The answer goes to `adopt_new_list`.
fn ask_for_new_list(swarm: &mut Swarm<Behaviour>, dl: &mut Download) {
    if dl.manifest_req.is_some()
        || dl.planning.is_some()
        || dl.relisted.is_some_and(|t| t.elapsed() < RELIST_EVERY)
        || !dl.files.iter().any(|f| f.stale)
    {
        return;
    }
    let me = *swarm.local_peer_id();
    let req = prove_request(XferRequest::Manifest { auth: String::new() }, &dl.auth, &me, &dl.owner);
    dl.manifest_req = Some(swarm.behaviour_mut().xfer.send_request(&dl.owner, req));
    dl.relisted = Some(Instant::now());
}

/// Client-side: the host's list again, in the middle of a download. Files that
/// are here stay as they are; what is still to come follows the new list. A list
/// that says nothing new about a file (the host hasn't noticed yet, or the bytes
/// were damaged on the way) gets it fetched again a few times, then only asked for.
fn adopt_new_list(
    session_meta: &Mutex<String>,
    dl: &mut Download,
    plan_tx: &PlanTx,
    files: Vec<FileMeta>,
    project_file: &str,
    meta: String,
) -> std::io::Result<()> {
    if project_file != dl.project_file {
        return Ok(());
    }
    let project = dl.files.iter().position(|f| f.meta.path == dl.project_file);
    let project_open = project.is_some_and(|i| !dl.files[i].arrived());
    // Whether the list says anything about the project file that is still to come.
    let project_named = project_open
        && files.iter().any(|m| {
            m.path == dl.project_file && (!m.hash.is_empty() || project.is_some_and(|i| *m == dl.files[i].meta))
        });
    let another_project = project_named
        && !files.iter().any(|m| project.is_some_and(|i| *m == dl.files[i].meta));
    let listed: HashSet<String> = files.iter().map(|m| path_key(&m.path)).collect();
    // Changed, but not hashed yet: the host is still at it, the next list has it.
    let unhashed: HashSet<String> =
        files.iter().filter(|m| m.hash.is_empty()).map(|m| path_key(&m.path)).collect();
    let mut anew: Vec<FileMeta> = Vec::new();
    for m in files {
        let key = path_key(&m.path);
        let Some(i) = dl.files.iter().position(|f| path_key(&f.meta.path) == key) else {
            // The project that is on its way may use it; the one that is here doesn't.
            if project_open {
                anew.push(m);
            }
            continue;
        };
        let fd = &dl.files[i];
        if fd.arrived() || m.hash.is_empty() || m == fd.meta {
            continue;
        }
        if fd.stale && fd.meta.size == m.size && fd.got == m.hash {
            dl.files[i].meta = m;
            dl.done += dl.files[i].meta.size;
            dl.finish_file(i)?;
            continue;
        }
        if !fd.stale {
            dl.put_aside(i);
            dl.files[i].stale = true;
        }
        anew.push(m);
    }
    // What only the project from before used, the host may not even have any more.
    if another_project {
        for i in (0..dl.files.len()).rev() {
            if !dl.files[i].arrived() && !listed.contains(&path_key(&dl.files[i].meta.path)) {
                dl.forget(i);
            }
        }
    }
    let project = dl.files.iter().position(|f| f.meta.path == dl.project_file);
    for i in 0..dl.files.len() {
        let fd = &mut dl.files[i];
        let key = path_key(&fd.meta.path);
        if !fd.stale || anew.iter().any(|m| path_key(&m.path) == key) {
            continue;
        }
        if unhashed.contains(&key) {
            fd.doubted = Some(Instant::now());
        } else if fd.tries < 3 {
            fd.tries += 1;
            dl.restart(i)?;
        }
    }
    // What the host says the project loads goes with the file it says it about.
    if project_named {
        *session_meta.lock().unwrap() = meta;
        let hash = anew
            .iter()
            .chain(project.map(|i| &dl.files[i].meta))
            .find(|m| m.path == dl.project_file)
            .map(|m| m.hash.clone())
            .unwrap_or_default();
        if let Some(link) = dl.link.as_mut().filter(|l| l.hash != hash) {
            link.hash = hash;
            if dl.dest.is_none()
                && let Err(e) = write_link(&dl.dir, link)
            {
                eprintln!("[reamesh] couldn't write {LINK_FILE}: {e}");
            }
        }
    }
    if !anew.is_empty() {
        let kept: u64 = dl.files.iter().filter(|f| !f.stale).map(|f| f.meta.size).sum();
        if anew.iter().try_fold(kept, |sum, m| sum.checked_add(m.size)).is_none_or(|t| t > MAX_PROJECT_BYTES) {
            return Err(std::io::Error::other(TOO_LARGE_MESSAGE));
        }
        start_plan(dl, plan_tx, anew);
    }
    Ok(())
}

/// Work out the plan for `files` on a blocking task (see `plan_download`).
fn start_plan(dl: &mut Download, plan_tx: &PlanTx, files: Vec<FileMeta>) {
    let id = Arc::new(AtomicBool::new(false));
    dl.planning = Some(PlanGuard(id.clone()));
    let (dir, staged, reuse_root) = (dl.dir.clone(), dl.dest.is_some(), dl.reuse_root.clone());
    let tx = plan_tx.clone();
    tokio::task::spawn_blocking(move || {
        // One at a time: a cancelled plan takes its temp files along, and
        // a rejoin into the same folder uses the same names.
        static PLANNING: Mutex<()> = Mutex::new(());
        let _planning = PLANNING.lock().unwrap_or_else(|e| e.into_inner());
        let plan = plan_download(&dir, staged, &reuse_root, files, &id);
        if !id.load(Ordering::Relaxed) {
            let _ = tx.send((id, plan));
        }
    });
}

/// Client-side: the manifest arrived. Plan the download off the event loop;
/// `handle_download_plan` starts it.
fn handle_download_manifest(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    download: &mut Option<Download>,
    plan_tx: &PlanTx,
    response: XferResponse,
) {
    let Some(dl) = download.as_mut() else { return };
    dl.manifest_req = None;
    dl.last_activity = Instant::now();
    match response {
        XferResponse::Manifest { files, project_file, meta, .. } => {
            if dl.planning.is_some() {
                return;
            }
            if dl.got_manifest {
                // Asked for again (or a retry raced the response, which changes nothing).
                if let Err(e) = adopt_new_list(&shared.session_meta, dl, plan_tx, files, &project_file, meta) {
                    return download_fail(download, shared, e.to_string());
                }
                publish_download_progress(shared, dl);
                download_progress_check(shared, dl);
                if download_idle(dl) {
                    return download_finalize(shared, download);
                }
                return download_pump(swarm, dl);
            }
            // The owner-supplied project file name is later joined onto the
            // staging dir and handed to Main_openProject; validate it like
            // every other manifest path so a malicious owner can't point the
            // open outside the staging directory.
            if safe_relative_path(&project_file).is_none() || project_file.split('/').any(skip_in_manifest) {
                return download_fail(
                    download,
                    shared,
                    format!("unsafe project file in manifest: {project_file}"),
                );
            }
            let project = project_id_of(&meta);
            if let Some(dest) = dl.dest.as_mut() {
                match check_dest(&dl.dir, dest.overwrite, project.as_deref(), &dl.owner, &project_file, &files) {
                    Ok(base) => dest.base = base,
                    Err(message) => return download_fail(download, shared, message),
                }
                // Still hashing (it has just started hosting): ask again.
                // `download_tick` does, while `manifest_req` is empty.
                if files.iter().any(|f| f.hash.is_empty()) && dl.started.elapsed() < DEST_HASH_WAIT {
                    return;
                }
            }
            // Remember what the host *claimed* the project loads; the
            // extension checks the received .rpp against this before
            // Main_openProject (a dishonest list must not survive).
            *shared.session_meta.lock().unwrap() = meta;
            if let Err(e) = fs::create_dir_all(&dl.dir) {
                return download_fail(download, shared, format!("create staging dir: {e}"));
            }
            dl.got_manifest = true;
            dl.last_progress = Instant::now();
            dl.link = project.map(|project| CopyLink {
                project,
                owner: dl.owner.to_string(),
                project_file: project_file.clone(),
                name: dl.session_name.clone(),
                hash: files
                    .iter()
                    .find(|f| f.path == project_file)
                    .map(|f| f.hash.clone())
                    .unwrap_or_default(),
            });
            if dl.dest.is_none() {
                match keep_own_version(&dl.dir, &project_file, &files) {
                    Ok(None) => {}
                    Ok(kept) => set_status(shared, |s| s.kept_copy = kept),
                    Err(message) => return download_fail(download, shared, message),
                }
            }
            // A staging folder gets its link now. A linked folder keeps the
            // one it has until the new project file is in place, so a broken
            // off update still reads as an update.
            if dl.dest.is_none()
                && let Some(link) = &dl.link
                && let Err(e) = write_link(&dl.dir, link)
            {
                eprintln!("[reamesh] couldn't write {LINK_FILE}: {e}");
            }
            dl.project_file = project_file;
            start_plan(dl, plan_tx, files);
        }
        XferResponse::Error { message } => {
            download_fail(download, shared, format!("owner refused: {message}"));
        }
        _ => {}
    }
}

/// Client-side: the download plan is ready (see `plan_download`). `id` tells
/// whether it is still this download's; a stale one is dropped, temp files and
/// all.
fn handle_download_plan(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    download: &mut Option<Download>,
    id: Arc<AtomicBool>,
    plan: std::io::Result<DownloadPlan>,
) {
    let Some(dl) = download.as_mut() else { return };
    if !dl.planning.as_ref().is_some_and(|p| Arc::ptr_eq(&p.0, &id)) {
        return;
    }
    dl.planning = None;
    dl.last_activity = Instant::now();
    dl.last_progress = Instant::now();
    match plan {
        Ok(plan) if dl.files.is_empty() => dl.adopt(plan),
        Ok(plan) => dl.merge(plan),
        Err(e) => return download_fail(download, shared, e.to_string()),
    }
    // This copy may serve exactly these files to later joiners.
    shared.servable.lock().unwrap().extend(dl.files.iter().map(|f| path_key(&f.meta.path)));
    eprintln!(
        "[reamesh] downloading into {} ({} of {} bytes already present)",
        dl.dir.display(),
        dl.done,
        dl.total
    );
    let progress = if dl.total == 0 { 1.0 } else { dl.done as f64 / dl.total as f64 };
    let (done, total) = (dl.done, dl.total);
    let (fdone, ftotal) = (files_done(dl), dl.files.len() as u64);
    let opened = dl.early_ready;
    set_status(shared, |s| {
        if !opened {
            s.state = "downloading".into();
        }
        s.progress = progress;
        s.done_bytes = done;
        s.total_bytes = total;
        s.files_done = fdone;
        s.files_total = ftotal;
    });
    // Everything may already have been present locally.
    download_progress_check(shared, dl);
    download_pump(swarm, dl);
    if download_idle(dl) {
        download_finalize(shared, download);
    }
}

/// Client-side: a chunk arrived (or a piece request failed: `response` None).
fn handle_download_piece(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    download: &mut Option<Download>,
    verify_tx: &VerifyTx,
    request_id: request_response::OutboundRequestId,
    response: Option<(PeerId, XferResponse)>,
) {
    let me = *swarm.local_peer_id();
    let Some(dl) = download.as_mut() else { return };
    let Some((piece, sent)) = dl.inflight.remove(&request_id) else { return };
    // A piece without the server's proof of the passphrase is as good as no
    // answer: requeued for another peer.
    let from = response.as_ref().map(|(peer, _)| *peer);
    let response = response.and_then(|(peer, r)| serve_proof_ok(&r, &dl.auth, &peer, &me).then_some(r));
    dl.last_activity = Instant::now();
    // Adapt the window to the link: a piece that came back quickly means there
    // is headroom for more in flight; a failed one (timeout, peer gone) means
    // the window may have been too wide for the link.
    if response.is_some() {
        if sent.elapsed() < Duration::from_secs(3) && dl.window < DOWNLOAD_WINDOW {
            dl.window += 1;
        }
    } else {
        dl.window = (dl.window / 2).max(DOWNLOAD_WINDOW_MIN);
    }

    // The file has another size where it comes from. Another guest's copy is just
    // an older one; the host's own means that its list is.
    if let Some(XferResponse::FileChunk { size, .. }) = &response
        && dl.files[piece.file].file.is_some()
        && *size != dl.files[piece.file].meta.size
    {
        if from == Some(dl.owner) {
            dl.doubt(piece.file, String::new());
            publish_download_progress(shared, dl);
            ask_for_new_list(swarm, dl);
        } else {
            dl.files[piece.file].owner_only = true;
            dl.queue.push_back(piece);
        }
        return download_pump(swarm, dl);
    }

    // Decode/validate. On anything wrong (peer can't serve it, corrupt,
    // stale), requeue the piece and keep the window full.
    let chunk: Option<Vec<u8>> = match response {
        Some(XferResponse::FileChunk { compressed, data, .. }) => {
            let bytes = if compressed {
                zstd_decode_bounded(&data, CHUNK_SIZE as usize).ok()
            } else {
                Some(data)
            };
            bytes.filter(|b| {
                let expected =
                    CHUNK_SIZE.min(dl.files[piece.file].meta.size.saturating_sub(piece.offset))
                        as usize;
                b.len() == expected
            })
        }
        _ => None,
    };
    let Some(chunk) = chunk else {
        dl.queue.push_back(piece);
        download_pump(swarm, dl);
        return;
    };

    let fd = &mut dl.files[piece.file];
    let wrote = fd.file.as_mut().map(|f| {
        f.seek(SeekFrom::Start(piece.offset))
            .and_then(|_| f.write_all(&chunk))
    });
    match wrote {
        Some(Ok(())) => {}
        Some(Err(e)) => {
            let dest = fd.dest.display().to_string();
            return download_fail(download, shared, format!("write {dest}: {e}"));
        }
        None => {
            // File already finished (a duplicate/late chunk); ignore.
            download_pump(swarm, dl);
            return;
        }
    }
    fd.remaining -= 1;
    let current = fd.meta.path.clone();
    if let Some(peer) = from {
        dl.senders.insert(peer, Instant::now());
    }
    dl.senders.retain(|_, at| at.elapsed() < DOWNLOAD_SOURCE_FRESH);
    // Sorted: the state frame is only sent when it changed, and a map's order isn't stable.
    let mut sources: Vec<String> = dl.senders.keys().map(|p| p.to_string()).collect();
    sources.sort();
    dl.done += chunk.len() as u64;
    dl.last_progress = Instant::now();
    let progress = if dl.total == 0 { 1.0 } else { dl.done as f64 / dl.total as f64 };
    let (done, total) = (dl.done, dl.total);
    let (fdone, ftotal) = (files_done(dl), dl.files.len() as u64);
    set_status(shared, |s| {
        s.progress = progress;
        s.done_bytes = done;
        s.total_bytes = total;
        s.files_done = fdone;
        s.files_total = ftotal;
        s.current_file = current;
        s.sources = sources;
    });

    if dl.files[piece.file].remaining == 0 {
        let fd = &mut dl.files[piece.file];
        fd.file = None; // close before verifying/renaming
        if fd.meta.hash.is_empty() {
            // No hash to check (host was still hashing when we joined).
            if let Err(e) = dl.finish_file(piece.file) {
                return download_fail(download, shared, e.to_string());
            }
            download_progress_check(shared, dl);
        } else {
            // Hash on a blocking task: a multi-GB file would otherwise stall
            // every in-flight response while the event loop grinds blake3.
            // The result comes back through verify_rx (handle_verify_result).
            dl.verifying += 1;
            let tmp = fd.tmp.clone();
            let tx = verify_tx.clone();
            tokio::task::spawn_blocking(move || {
                let got = blake3_file(&tmp).unwrap_or_else(|e| format!("unreadable: {e}"));
                let _ = tx.send((tmp, got));
            });
        }
    }

    if download_idle(dl) {
        return download_finalize(shared, download);
    }
    download_pump(swarm, dl);
}

/// Sender half of the download-verification channel: (temp path, its hash).
type VerifyTx = tokio::sync::mpsc::UnboundedSender<(PathBuf, String)>;

/// Handle a completed client-side blake3 check. Match by temporary path so a
/// result from an earlier download cannot finalize a file after auto-rejoin.
/// Stale failures may only requeue data that would be downloaded again anyway.
fn handle_verify_result(
    swarm: &mut Swarm<Behaviour>,
    shared: &Shared,
    download: &mut Option<Download>,
    tmp: PathBuf,
    got: String,
) {
    let Some(dl) = download.as_mut() else { return };
    if dl.verifying == 0 {
        return;
    }
    let Some(idx) = dl
        .files
        .iter()
        .position(|f| f.tmp == tmp && !f.complete && f.remaining == 0 && f.file.is_none())
    else {
        return;
    };
    dl.verifying -= 1;
    if got == dl.files[idx].meta.hash {
        if let Err(e) = dl.finish_file(idx) {
            return download_fail(download, shared, e.to_string());
        }
        download_progress_check(shared, dl);
    } else {
        // Damaged on the way, another guest's older copy, or saved by the host
        // since: its list tells.
        dl.doubt(idx, got);
        publish_download_progress(shared, dl);
        ask_for_new_list(swarm, dl);
    }

    if download_idle(dl) {
        return download_finalize(shared, download);
    }
    download_pump(swarm, dl);
}

/// A peer's addresses in this network before those of a VPN it is in as well. Only
/// the first one is dialed, the others are refused while that is under way, and a
/// connection over the VPN alone leaves the lobby empty (`relay::LanOnly`).
fn lan_first(found: &mut [(PeerId, Multiaddr)], subnets: &[(std::net::IpAddr, std::net::IpAddr)]) {
    found.sort_by_key(|(_, addr)| !addr_ip(addr).is_some_and(|ip| relay::lan_ip(ip, subnets)));
}

/// If `addr` points at one of this host's own non-loopback IPs (i.e. the peer
/// is another instance on this machine), return the same address rewritten to
/// loopback. Returns None for genuinely remote peers.
fn loopback_variant(
    addr: &Multiaddr,
    local_ips: &std::collections::HashSet<std::net::IpAddr>,
) -> Option<Multiaddr> {
    let mut rewrote = false;
    let rewritten: Multiaddr = addr
        .iter()
        .map(|p| match p {
            Protocol::Ip4(ip) if !ip.is_loopback() && local_ips.contains(&ip.into()) => {
                rewrote = true;
                Protocol::Ip4(std::net::Ipv4Addr::LOCALHOST)
            }
            Protocol::Ip6(ip) if !ip.is_loopback() && local_ips.contains(&ip.into()) => {
                rewrote = true;
                Protocol::Ip6(std::net::Ipv6Addr::LOCALHOST)
            }
            other => other,
        })
        .collect();
    rewrote.then_some(rewritten)
}

// ---------- doc <-> JSON helpers ----------

/// Read the full doc into plain JSON, normalizing all numbers to f64 so that
/// snapshot comparisons never flap on int-vs-float representation.
fn snapshot(doc: &Doc) -> StateMap {
    let roots: Vec<(&str, MapRef)> = SECTIONS
        .iter()
        .map(|s| (*s, doc.get_or_insert_map(*s)))
        .collect();
    let txn = doc.transact();
    let mut out = StateMap::new();
    for (section, root) in roots {
        let entities = out.entry(section.to_string()).or_default();
        for (id, value) in root.iter(&txn) {
            if let Out::YMap(entity) = value {
                let mut fields = Fields::new();
                for (key, v) in entity.iter(&txn) {
                    if let Out::Any(any) = v {
                        fields.insert(key.to_string(), any_to_json(&any));
                    }
                }
                entities.insert(id.to_string(), fields);
            }
        }
    }
    out
}

/// Diff two doc snapshots into changeset shape: `{section: {id: {changed
/// fields}}}`, omitting empty sections.
fn diff_states(old: &StateMap, new: &StateMap) -> JsonMap<String, JsonValue> {
    let empty = SectionState::new();
    let mut out = JsonMap::new();
    for section in SECTIONS {
        let old_s = old.get(section).unwrap_or(&empty);
        let new_s = new.get(section).unwrap_or(&empty);
        let mut sec_out = JsonMap::new();
        for (id, new_fields) in new_s {
            match old_s.get(id) {
                None => {
                    sec_out.insert(id.clone(), JsonValue::Object(new_fields.clone()));
                }
                Some(old_fields) => {
                    let mut changed = Fields::new();
                    for (key, value) in new_fields {
                        if old_fields.get(key) != Some(value) {
                            changed.insert(key.clone(), value.clone());
                        }
                    }
                    if !changed.is_empty() {
                        sec_out.insert(id.clone(), JsonValue::Object(changed));
                    }
                }
            }
        }
        // Entities are tombstoned (present:false), not removed, so this
        // branch is defensive only.
        for id in old_s.keys() {
            if !new_s.contains_key(id) {
                sec_out.insert(id.clone(), json!({ "present": false }));
            }
        }
        if !sec_out.is_empty() {
            out.insert(section.to_string(), JsonValue::Object(sec_out));
        }
    }
    out
}

fn json_to_any(v: &JsonValue) -> Any {
    match v {
        JsonValue::Null => Any::Null,
        JsonValue::Bool(b) => Any::Bool(*b),
        JsonValue::Number(n) => Any::Number(n.as_f64().unwrap_or(0.0)),
        JsonValue::String(s) => Any::String(s.as_str().into()),
        // Arrays/objects never appear as field values in the changeset schema.
        other => Any::String(other.to_string().into()),
    }
}

fn any_to_json(a: &Any) -> JsonValue {
    match a {
        Any::Null | Any::Undefined => JsonValue::Null,
        Any::Bool(b) => json!(*b),
        Any::Number(f) => json!(*f),
        Any::BigInt(i) => json!(*i as f64),
        Any::String(s) => json!(s.as_ref()),
        other => json!(other.to_string()),
    }
}

// ---------- C ABI ----------

fn cstr_arg(p: *const c_char) -> Option<String> {
    if p.is_null() {
        return None;
    }
    Some(unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned())
}

fn into_c_string(s: String) -> *mut c_char {
    CString::new(s)
        .unwrap_or_else(|_| CString::new("").unwrap())
        .into_raw()
}

/// Start hosting a session named `session_name` that shares the project at
/// `project_dir`/`project_file` (path + file name of the saved .rpp).
/// `passphrase` gates who may download and edit (empty/null = open session).
/// Returns null on failure. Release with `reamesh_shutdown`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_host(
    session_name: *const c_char,
    project_dir: *const c_char,
    project_file: *const c_char,
    passphrase: *const c_char,
) -> *mut Reamesh {
    let (Some(name), Some(dir), Some(file)) = (
        cstr_arg(session_name),
        cstr_arg(project_dir),
        cstr_arg(project_file),
    ) else {
        return std::ptr::null_mut();
    };
    // Null/absent passphrase = open session.
    let pass = cstr_arg(passphrase).unwrap_or_default();
    std::panic::catch_unwind(|| match Reamesh::host(&name, &dir, &file, &pass) {
        Ok(r) => Box::into_raw(r),
        Err(e) => {
            eprintln!("[reamesh] host failed: {e}");
            std::ptr::null_mut()
        }
    })
    .unwrap_or(std::ptr::null_mut())
}

/// Start browsing for sessions on the LAN. Downloaded projects are written
/// into fresh subdirectories of `staging_dir` (created as needed). Returns
/// null on failure. Release with `reamesh_shutdown`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_join(
    staging_dir: *const c_char,
    open_projects: *const c_char,
) -> *mut Reamesh {
    let Some(dir) = cstr_arg(staging_dir) else {
        return std::ptr::null_mut();
    };
    // Newline-separated project files open in this REAPER (may be null): the
    // staging sweep leaves any copy holding one of them alone.
    let keep: Vec<PathBuf> = cstr_arg(open_projects)
        .map(|s| s.lines().filter(|l| !l.is_empty()).map(PathBuf::from).collect())
        .unwrap_or_default();
    std::panic::catch_unwind(|| match Reamesh::join_keeping(&dir, &keep) {
        Ok(r) => Box::into_raw(r),
        Err(e) => {
            eprintln!("[reamesh] join failed: {e}");
            std::ptr::null_mut()
        }
    })
    .unwrap_or(std::ptr::null_mut())
}

/// Sessions currently announced on the LAN, as a JSON array of
/// `{"session_id","session_name","project_file","owner"}`. Free the result
/// with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_sessions(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        "[]".to_string()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.sessions_json()))
            .unwrap_or_else(|_| "[]".to_string())
    };
    into_c_string(out)
}

/// Join an announced session by id (client handles only), but only from `owner`,
/// the peer id that hosts it (empty/null: whoever announced it). `passphrase` must
/// match the host's if the session is protected (empty/null otherwise).
/// Returns true if the join was started; watch `reamesh_status` for progress
/// and the final project path.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_join_session(
    handle: *mut Reamesh,
    session_id: *const c_char,
    owner: *const c_char,
    passphrase: *const c_char,
) -> bool {
    let (false, Some(sid)) = (handle.is_null(), cstr_arg(session_id)) else {
        return false;
    };
    let owner = cstr_arg(owner).unwrap_or_default();
    let pass = cstr_arg(passphrase).unwrap_or_default();
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.join_session_of(&sid, &owner, &pass)))
        .unwrap_or(false)
}

/// Pre-check a passphrase against an announced session's owner without joining.
/// Returns true if the check was started; watch `reamesh_status`'s `probe`
/// field (`{session_id, ok|null}`) for the result. Used so a wrong passphrase
/// shows an inline error before the join animation / trust dialog.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_check_passphrase(
    handle: *mut Reamesh,
    session_id: *const c_char,
    passphrase: *const c_char,
) -> bool {
    let (false, Some(sid)) = (handle.is_null(), cstr_arg(session_id)) else {
        return false;
    };
    let pass = cstr_arg(passphrase).unwrap_or_default();
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.check_passphrase(&sid, &pass)))
        .unwrap_or(false)
}

/// Invite ticket for the session this owner handle is hosting: a copyable
/// `reamesh://` link a remote peer opens or pastes to join without LAN
/// discovery (works across
/// VPNs like Tailscale and on multicast-blocking networks). Empty until the
/// host's listen addresses are known, and always empty on client handles.
/// Valid only for this hosting run. Free the result with
/// `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_session_ticket(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        String::new()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.session_ticket()))
            .unwrap_or_default()
    };
    into_c_string(out)
}

/// Join a session through a pasted invite ticket (client handles only):
/// dials the ticket's addresses directly, then joins once the host's announce
/// arrives over that connection. `passphrase` as in `reamesh_join_session`.
/// Returns true if the attempt was started; watch `reamesh_status` for
/// connecting/downloading/ready/failed.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_join_ticket(
    handle: *mut Reamesh,
    ticket: *const c_char,
    passphrase: *const c_char,
) -> bool {
    let (false, Some(t)) = (handle.is_null(), cstr_arg(ticket)) else {
        return false;
    };
    let pass = cstr_arg(passphrase).unwrap_or_default();
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.join_ticket(&t, &pass)))
        .unwrap_or(false)
}

/// Have the next join on this handle go into `dest`, a folder holding a linked
/// copy of the project (null/empty = a staging folder, as usual). Without
/// `overwrite` the join is refused when the copy changed locally; with it, what
/// the join replaces is moved to `.reamesh-backup` inside that folder.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_set_join_dest(handle: *mut Reamesh, dest: *const c_char, overwrite: bool) {
    if handle.is_null() {
        return;
    }
    let dest = cstr_arg(dest).unwrap_or_default();
    let r = unsafe { &*handle };
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.set_join_dest(&dest, overwrite)));
}

/// Put a finished join (status `commit_pending`) into its linked folder, which
/// stays untouched until this call. False when there is nothing to commit or it
/// was refused; the status then reports `failed` with the reason.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_commit_join(handle: *mut Reamesh) -> bool {
    if handle.is_null() {
        return false;
    }
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.commit_join())).unwrap_or(false)
}

/// The session is over and the project file on disk holds what it ended with:
/// record that in the copy's link, if it has one.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_note_local_project(handle: *mut Reamesh) {
    if handle.is_null() {
        return;
    }
    let r = unsafe { &*handle };
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.note_local_project()));
}

/// The join is over and its project was never opened: the user's own version of the
/// copy, `kept_copy` in the status, goes back to its place in `dir`. Call it after
/// `reamesh_shutdown`. False = it stays where it is.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_put_back(dir: *const c_char, kept: *const c_char) -> bool {
    let (Some(dir), Some(kept)) = (cstr_arg(dir), cstr_arg(kept)) else {
        return false;
    };
    std::panic::catch_unwind(|| put_own_version_back(Path::new(&dir), &kept)).unwrap_or(false)
}

/// Dial a nearby host from an address hint (see `Reamesh::dial_hint`).
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_dial_hint(handle: *mut Reamesh, json: *const c_char) -> bool {
    let (false, Some(j)) = (handle.is_null(), cstr_arg(json)) else {
        return false;
    };
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.dial_hint(&j))).unwrap_or(false)
}

/// Pre-check a passphrase against a ticket's host without joining: the ticket
/// analogue of `reamesh_check_passphrase`, reporting through the same `probe`
/// status field. An unreachable host reports ok=false rather than hanging.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_check_ticket(
    handle: *mut Reamesh,
    ticket: *const c_char,
    passphrase: *const c_char,
) -> bool {
    let (false, Some(t)) = (handle.is_null(), cstr_arg(ticket)) else {
        return false;
    };
    let pass = cstr_arg(passphrase).unwrap_or_default();
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.check_ticket(&t, &pass)))
        .unwrap_or(false)
}

/// Current session status as JSON:
/// `{"state","progress","project_path","session_id","session_name","message"}`
/// where state is hosting|browsing|connecting|downloading|ready|failed.
/// Free the result with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_status(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        "{}".to_string()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.status_json()))
            .unwrap_or_else(|_| "{}".to_string())
    };
    into_c_string(out)
}

/// Feed a locally-observed changeset (JSON, see schema in README) into the
/// session. On the owner this is authoritative; on clients it is a proposal
/// the owner may reject. Non-blocking; never calls back into the host.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_push_local(handle: *mut Reamesh, changeset_json: *const c_char) {
    if handle.is_null() || changeset_json.is_null() {
        return;
    }
    let r = unsafe { &*handle };
    let json = unsafe { CStr::from_ptr(changeset_json) }.to_string_lossy();
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.push_local(&json)));
}

/// Return changesets the host must apply, as a JSON array ("[]" when none):
/// authoritative remote changes, plus (on clients) reverts of rejected
/// proposals. Free the result with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_drain_remote(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        "[]".to_string()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.drain_remote()))
            .unwrap_or_else(|_| "[]".to_string())
    };
    into_c_string(out)
}

/// Request a project-relative file ('/'-separated) from the session peers.
/// Non-blocking and idempotent: safe to call every tick while the file is
/// missing. The file appears at its final path only once fully transferred,
/// so "the path exists" is the completion signal.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_fetch_file(handle: *mut Reamesh, rel_path: *const c_char) -> bool {
    let (false, Some(rel)) = (handle.is_null(), cstr_arg(rel_path)) else {
        return false;
    };
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.fetch_file(&rel))).unwrap_or(false)
}

/// Number of peers currently in this session (for status display).
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_peer_count(handle: *mut Reamesh) -> u32 {
    if handle.is_null() {
        return 0;
    }
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.connected_peers() as u32))
        .unwrap_or(0)
}

/// Everyone visibly in the session, self first, as a JSON array of
/// `{"id","name","color","is_self","is_owner"}`. Names and colors come from
/// the presence beacons peers broadcast; a peer without a profile has an
/// empty name and a color derived from its peer id. Free the result with
/// `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_peers(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        "[]".to_string()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.peers_json()))
            .unwrap_or_else(|_| "[]".to_string())
    };
    into_c_string(out)
}

/// Live editing locks held by a peer *other than us*, as a JSON array of
/// `{"section","id","field","holder"}`: the entities someone else is actively
/// editing right now (pruned to `LOCK_HOLD`; our own held fields excluded). The
/// extension tints locked media items locally from this; the tint is a pure
/// view hint and is never captured, proposed, synced or written to the project.
/// Free the result with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_locked_entities(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        "[]".to_string()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.locked_entities_json()))
            .unwrap_or_else(|_| "[]".to_string())
    };
    into_c_string(out)
}

/// Set the process-wide display profile (name + color hex) included in this
/// peer's presence beacons. Survives host/join/leave; usually set by the
/// app through the control server rather than called directly.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_set_profile(name: *const c_char, color: *const c_char) {
    let _ = std::panic::catch_unwind(|| {
        set_profile(
            &cstr_arg(name).unwrap_or_default(),
            &cstr_arg(color).unwrap_or_default(),
        )
    });
}

/// Set the local user's currently-focused track GUID, gossiped on the presence
/// beacon so session peers can show which track this user is on. Pass an empty
/// string to clear it. Called by the extension each tick.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_set_focus(guid: *const c_char) {
    let _ = std::panic::catch_unwind(|| set_focus(&cstr_arg(guid).unwrap_or_default()));
}

/// Set the local user's live presence from a JSON blob `{"focus","play"}`,
/// gossiped on the presence beacon so peers can show where each person is (their
/// focused track for the roster, and timeline position for click-to-follow).
/// Supersedes `reamesh_set_focus`; the extension calls it each tick. Missing
/// fields reset to empty/zero.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_set_presence(json: *const c_char) {
    let _ = std::panic::catch_unwind(|| set_presence(&cstr_arg(json).unwrap_or_default()));
}

/// While `asking`, the main thread waits for an answer to a question of our own,
/// so its silence isn't reported to the others as a REAPER that hangs.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_set_asking(asking: bool) {
    let _ = std::panic::catch_unwind(|| set_asking(asking));
}

/// Register the file this install's network identity is persisted in (usually
/// `<REAPER resource>/reamesh-identity.key`). Once set, every session start
/// reuses the same keypair: the peer id becomes a lasting, per-install
/// identity (remembered hosts, tickets that survive a restart). Without this
/// call every session start generates a fresh ephemeral identity (the old
/// behavior, kept for tests). Call once at plugin load, before any session.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_identity_init(path: *const c_char) {
    let Some(p) = cstr_arg(path) else { return };
    let _ = std::panic::catch_unwind(|| set_identity_path(&p));
}

/// Set the session-meta blob (JSON: track count + plugin list) the hosted
/// session's manifest carries, so joiners can see what a join loads before
/// downloading. Owner handles only (a no-op elsewhere beyond local storage).
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_set_session_meta(handle: *mut Reamesh, meta_json: *const c_char) {
    let (false, Some(meta)) = (handle.is_null(), cstr_arg(meta_json)) else {
        return;
    };
    let r = unsafe { &*handle };
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.set_session_meta(&meta)));
}

/// The current session's meta blob: what this owner set via
/// `reamesh_set_session_meta`, or (on a client) what the owner's manifest
/// claimed. "" when none is known. Free with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_session_meta(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        String::new()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.session_meta_json()))
            .unwrap_or_default()
    };
    into_c_string(out)
}

/// Share a flag marker (`{"name","pos"}`) with every session peer. Receivers
/// drop it into their project as a local, non-synced marker; the caller
/// inserts its own copy itself. Returns whether the share was queued.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_share_marker(handle: *mut Reamesh, marker_json: *const c_char) -> bool {
    let (false, Some(m)) = (handle.is_null(), cstr_arg(marker_json)) else {
        return false;
    };
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.share_marker(&m))).unwrap_or(false)
}

/// Shared markers received from peers since the last call, as a JSON array of
/// `{"name","pos","by","color","from"}` ("[]" when none). Free with
/// `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_drain_markers(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        "[]".to_string()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.drain_markers()))
            .unwrap_or_else(|_| "[]".to_string())
    };
    into_c_string(out)
}

/// Publish live gesture values (`TAG_LIVE`) to every session peer. Returns
/// whether anything was queued.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_send_live(handle: *mut Reamesh, live_json: *const c_char) -> bool {
    let (false, Some(c)) = (handle.is_null(), cstr_arg(live_json)) else {
        return false;
    };
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.send_live(&c))).unwrap_or(false)
}

/// Live gesture values received since the last call, oldest first, as a JSON
/// array of `{"by","tracks","fx"}`. Free with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_drain_live(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        "[]".to_string()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.drain_live()))
            .unwrap_or_else(|_| "[]".to_string())
    };
    into_c_string(out)
}

/// Publish the local arrange cursor (`{"t","g","fy","in","click"}`) to every
/// session peer. Returns whether it was queued.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_send_cursor(handle: *mut Reamesh, cursor_json: *const c_char) -> bool {
    let (false, Some(c)) = (handle.is_null(), cstr_arg(cursor_json)) else {
        return false;
    };
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.send_cursor(&c))).unwrap_or(false)
}

/// Cursor updates received from peers since the last call, oldest first, as
/// a JSON array of `{"by","name","color","t","g","fy","in","click"}`. Free
/// with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_drain_cursors(handle: *mut Reamesh) -> *mut c_char {
    let out = if handle.is_null() {
        "[]".to_string()
    } else {
        let r = unsafe { &*handle };
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.drain_cursors()))
            .unwrap_or_else(|_| "[]".to_string())
    };
    into_c_string(out)
}

/// The open project's notes and saved chat, as they are in its ext state:
/// `{"key","pid","notes":{"<key>":"<value>"},"chat":{"<key>":"<value>"}}`.
/// `handle` null = outside a session: they replace what was there, and
/// `reamesh_host` takes them over. With a session's handle only the project's
/// key is taken.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_notes_load(handle: *mut Reamesh, json: *const c_char) -> bool {
    let Some(v) = cstr_arg(json).and_then(|j| serde_json::from_str::<JsonValue>(&j).ok()) else {
        return false;
    };
    let r = unsafe { handle.as_ref() };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        talk_desk::load(r.and_then(|r| r.talk_session()).as_ref(), &v)
    }))
    .is_ok()
}

/// The notes to draw and everything to write into the project, or "" when
/// nothing changed since `rev`: `{"rev","key","complete","write","waiting",
/// "notes":[…],"store":{"notes","gone"},"chat":{"save","store","gone"}}`.
/// `waiting` = the host hasn't answered an own change yet. `save` = the user's
/// setting, for every project that is open; null while the app hasn't said it.
/// `handle` null = the open project without a session. Free with
/// `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_notes_poll(handle: *mut Reamesh, rev: u64) -> *mut c_char {
    let r = unsafe { handle.as_ref() };
    let out = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        talk_desk::poll(r.and_then(|r| r.talk_session()).as_ref(), rev)
    }))
    .unwrap_or_default();
    into_c_string(out)
}

/// One change to the notes made in REAPER: `{"op":"add","id","text","place"}`,
/// `{"op":"text","id","text"}`, `{"op":"done","id","done"}`,
/// `{"op":"move","id","place"}` or `{"op":"del","id"}`. `handle` null = the open
/// project without a session. False = refused at once. With `"closed":true` the
/// words of a note are only listed as not sent: its project isn't open any more.
/// `{"op":"gone","key","notes"}` tells that a project's tab was closed or something
/// else was opened in it, `notes` being the ones in its file (left out: nobody has
/// saved it since the session).
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_talk_cmd(handle: *mut Reamesh, json: *const c_char) -> bool {
    let Some(op) = cstr_arg(json).and_then(|j| serde_json::from_str::<JsonValue>(&j).ok()) else {
        return false;
    };
    let r = unsafe { handle.as_ref() };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        talk_desk::change(r.and_then(|r| r.talk_session()).as_ref(), op)
    }))
    .unwrap_or(false)
}

/// Where the notes are in the song right now, for the ReaMesh app:
/// `{"<id>":{"pos","label","free"}}`, always all of them.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_notes_places(_handle: *mut Reamesh, json: *const c_char) {
    let Some(v) = cstr_arg(json).and_then(|j| serde_json::from_str::<JsonValue>(&j).ok()) else {
        return;
    };
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| talk_desk::set_places(v)));
}

/// Owner-side moderation: make `peer_id` leave the session (`ban` false: a
/// kick, it may rejoin at once) or keep it out for 30 minutes (`ban` true).
/// Returns whether the request was accepted (owner only, not for self).
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_moderate(handle: *mut Reamesh, peer_id: *const c_char, ban: bool) -> bool {
    let (false, Some(p)) = (handle.is_null(), cstr_arg(peer_id)) else {
        return false;
    };
    let r = unsafe { &*handle };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| r.moderate(&p, ban))).unwrap_or(false)
}

/// Lift a ban early. Returns whether the peer was banned. Independent of any
/// session handle: the ban table is process-global (it outlives a re-host).
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_unban(peer_id: *const c_char) -> bool {
    let Some(p) = cstr_arg(peer_id) else { return false };
    std::panic::catch_unwind(|| unban(&p)).unwrap_or(false)
}

/// The live ban table as a JSON array of `{"id","name","color","expires_at"}`
/// (`expires_at` = unix ms), soonest to lapse first; "[]" when none. Free
/// with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_bans() -> *mut c_char {
    into_c_string(std::panic::catch_unwind(bans_json).unwrap_or_else(|_| "[]".to_string()))
}

/// Start the localhost control server the ReaMesh app connects to
/// (idempotent). Returns the bound port, 0 if no port was available.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_ctl_start() -> u16 {
    std::panic::catch_unwind(ctl::start).unwrap_or(0)
}

/// Next command sent by a connected ReaMesh app, as a JSON string, or null
/// when none is queued. The extension drains this on its timer tick and
/// dispatches the commands itself (the server never acts on the session).
/// Free non-null results with `reamesh_free_string`.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_ctl_poll() -> *mut c_char {
    match std::panic::catch_unwind(ctl::poll).unwrap_or(None) {
        Some(s) => into_c_string(s),
        None => std::ptr::null_mut(),
    }
}

/// Broadcast the extension's composed state JSON to every connected ReaMesh
/// app (and replay it to apps that connect later).
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_ctl_publish(state_json: *const c_char) {
    let Some(s) = cstr_arg(state_json) else { return };
    let _ = std::panic::catch_unwind(|| ctl::publish(&s));
}

/// Send a one-off JSON frame (an object with a `type`) to every connected
/// ReaMesh app; it is not replayed to apps that connect later. Returns how
/// many apps it reached (0 = none connected).
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_ctl_event(event_json: *const c_char) -> u32 {
    let Some(s) = cstr_arg(event_json) else { return 0 };
    std::panic::catch_unwind(|| ctl::event(&s) as u32).unwrap_or(0)
}

/// Mark the extension's main-thread timer alive. Call once per timer tick;
/// when the beats stop (a modal REAPER dialog, a long blocking call) the
/// control server tells connected apps the instance is busy.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_ctl_heartbeat() {
    let _ = std::panic::catch_unwind(ctl::heartbeat);
}

/// Free a string returned by any reamesh_* function.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_free_string(s: *mut c_char) {
    if !s.is_null() {
        unsafe { drop(CString::from_raw(s)) };
    }
}

/// Stop networking, drop the document, release the handle.
#[unsafe(no_mangle)]
pub extern "C" fn reamesh_shutdown(handle: *mut Reamesh) {
    if !handle.is_null() {
        let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {
            drop(Box::from_raw(handle))
        }));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_question_of_ours_is_not_a_hang() {
        let silent = || {
            let long_ago = Instant::now().checked_sub(MAIN_THREAD_STALE * 2).unwrap();
            *PRESENCE_TOUCH.lock().unwrap() = Some(long_ago);
        };
        silent();
        assert!(main_thread_stale());
        set_asking(true);
        assert!(!main_thread_stale());
        set_asking(false);
        assert!(!main_thread_stale(), "the answer itself is a sign of life");
        silent();
        assert!(main_thread_stale(), "a real hang after it still shows");
        *PRESENCE_TOUCH.lock().unwrap() = None;
    }

    #[test]
    fn hint_addrs_stay_in_our_subnets() {
        let ip = |s: &str| s.parse::<std::net::IpAddr>().unwrap();
        // A /16 guest network plus an IPv6 /64.
        let nets = vec![
            (ip("172.29.16.14"), ip("255.255.0.0")),
            (ip("fd00::1"), ip("ffff:ffff:ffff:ffff::")),
        ];
        let got = hint_addrs(
            r#"{"ips":["172.29.3.7","10.0.0.5","172.29.16.14","172.29.255.255","fd00::9","127.0.0.1","nope"],"tcp":4001,"quic":4002}"#,
            &nets,
        );
        let got: Vec<String> = got.iter().map(|a| a.to_string()).collect();
        assert_eq!(
            got,
            vec![
                "/ip4/172.29.3.7/tcp/4001",
                "/ip4/172.29.3.7/udp/4002/quic-v1",
                "/ip6/fd00::9/tcp/4001",
                "/ip6/fd00::9/udp/4002/quic-v1",
            ]
        );
        // Ports out of range or missing, and junk, give nothing to dial.
        assert!(hint_addrs(r#"{"ips":["172.29.3.7"],"tcp":0,"quic":70000}"#, &nets).is_empty());
        assert!(hint_addrs("not json", &nets).is_empty());
        // Bounded no matter how many addresses a hint names.
        let many: Vec<String> = (1..=50).map(|i| format!("\"172.29.0.{i}\"")).collect();
        let j = format!(r#"{{"ips":[{}],"tcp":1}}"#, many.join(","));
        assert_eq!(hint_addrs(&j, &nets).len(), HINT_MAX_ADDRS);
        // A host route is no shared subnet.
        assert!(hint_addrs(r#"{"ips":["100.64.0.2"],"tcp":1}"#, &[(ip("100.64.0.1"), ip("255.255.255.255"))]).is_empty());
    }

    #[test]
    fn xfer_proof_binds_token_direction_and_peers() {
        let (a, b, c) = (PeerId::random(), PeerId::random(), PeerId::random());
        let tok = auth_token("salt-1234", "hunter2");
        let p = xfer_proof(&tok, PROOF_REQUEST, &a, &b);
        assert_eq!(p, xfer_proof(&tok, PROOF_REQUEST, &a, &b));
        // Useless to anyone else: another server, the reverse direction, the
        // host role, or a host without the passphrase.
        assert_ne!(p, xfer_proof(&tok, PROOF_REQUEST, &a, &c));
        assert_ne!(p, xfer_proof(&tok, PROOF_REQUEST, &b, &a));
        assert_ne!(p, xfer_proof(&tok, PROOF_HOST, &a, &b));
        assert_ne!(p, xfer_proof(&auth_token("salt-1234", "guess"), PROOF_REQUEST, &a, &b));
        assert_ne!(p, tok, "the proof must not be the token itself");
    }

    #[test]
    fn serve_xfer_wants_a_proof_and_answers_with_one() {
        let (host, guest, other) = (PeerId::random(), PeerId::random(), PeerId::random());
        let tok = auth_token("salt-1234", "hunter2");
        let hosting = Hosting {
            session_id: "sid".into(),
            session_name: "S".into(),
            project_file: "p.rpp".into(),
            files: Vec::new(),
            salt: "salt-1234".into(),
            auth: true,
            open_secret: String::new(),
            relays: Vec::new(),
            meta: String::new(),
            ever_listed: HashSet::new(),
            looks: std_mpsc::channel().0,
            doc_admitted: HashSet::new(),
        };
        let serve = |req: &XferRequest, from: &PeerId| {
            serve_xfer(Some(&hosting), None, &tok, &host, from, false, req, &|_| ServeScope::Listed)
        };
        // The bare token is refused now; so is a proof meant for another server.
        assert!(matches!(serve(&XferRequest::Manifest { auth: tok.clone() }, &guest), XferResponse::Error { .. }));
        let for_other = prove_request(XferRequest::Manifest { auth: String::new() }, &tok, &guest, &other);
        assert!(matches!(serve(&for_other, &guest), XferResponse::Error { .. }));
        // ...or one replayed by a different requester.
        let good = prove_request(XferRequest::Manifest { auth: String::new() }, &tok, &guest, &host);
        assert!(matches!(serve(&good, &other), XferResponse::Error { .. }));
        let resp = serve(&good, &guest);
        assert!(matches!(resp, XferResponse::Manifest { .. }));
        assert!(host_proof_ok(&resp, &tok, &host, &guest));
        // A look-alike host with a different identity or no passphrase fails.
        assert!(!host_proof_ok(&resp, &tok, &other, &guest));
        assert!(!host_proof_ok(&resp, &auth_token("salt-1234", "guess"), &host, &guest));
    }

    fn metas(paths: &[&str]) -> Vec<FileMeta> {
        paths.iter().map(|p| FileMeta { path: p.to_string(), size: 1, hash: String::new() }).collect()
    }

    fn kept(files: Vec<FileMeta>) -> Vec<String> {
        files.into_iter().map(|f| f.path).collect()
    }

    fn b64(bytes: &[u8]) -> String {
        const A: &[u8] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        let mut out = String::new();
        for c in bytes.chunks(3) {
            let n = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32;
            for i in 0..4 {
                if i <= c.len() {
                    out.push(A[(n >> (18 - 6 * i) & 63) as usize] as char);
                } else {
                    out.push('=');
                }
            }
        }
        out
    }

    #[test]
    fn referenced_files_keeps_only_what_the_project_uses() {
        let dir = std::env::temp_dir().join(format!("reamesh-refs-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        // A sampler's state names its sample in base64; a sub-project brings its own media.
        let sampler = b64(b"\x00\x01C:\\Users\\me\\Song\\Samples\\Hit.WAV\x00");
        let rpp = format!(
            "<REAPER_PROJECT\n<TRACK\n  <FXCHAIN\n    <VST \"VSTi: ReaSamplOmatic5000\" rs5k.vst 0\n      {sampler}\n      AAAAAA==\n    >\n  >\n  <ITEM\n    <SOURCE WAVE\n      FILE \"Audio\\kick.wav\"\n    >\n  >\n  <ITEM\n    <SOURCE RPP_PROJECT\n      FILE \"Sub/inner.rpp\"\n    >\n  >\n>\n>\n"
        );
        fs::write(dir.join("Song.rpp"), rpp).unwrap();
        fs::create_dir_all(dir.join("Sub")).unwrap();
        fs::write(dir.join("Sub/inner.rpp"), "<REAPER_PROJECT\n  FILE \"/abs/elsewhere/Sub/Audio/vox.wav\"\n>\n").unwrap();
        let files = metas(&[
            "Song.rpp",
            "Audio/kick.wav",
            "Old/kick.wav",
            "Samples/hit.wav",
            "Sub/inner.rpp",
            "Sub/Audio/vox.wav",
            "Unused/outtake.wav",
            "notes.txt",
        ]);
        let got = kept(referenced_files(files.clone(), &dir, "Song.rpp", ""));
        assert_eq!(
            got,
            ["Song.rpp", "Audio/kick.wav", "Samples/hit.wav", "Sub/inner.rpp", "Sub/Audio/vox.wav"],
            "same-named files match by path, plugin state and sub-projects count"
        );
        // The live doc references media the saved project doesn't know yet.
        let live = "<ITEM\n  <SOURCE WAVE\n    FILE \"Unused/outtake.wav\"\n  >\n>\n";
        assert!(kept(referenced_files(files, &dir, "Song.rpp", live)).contains(&"Unused/outtake.wav".to_string()));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn notes_and_chat_never_share_a_file() {
        let dir = std::env::temp_dir().join(format!("reamesh-talk-refs-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        // Were the blocks searched, the long lines would even be decoded.
        let words = b64(b"listen to Private/mix.wav and Audio/kick.wav");
        for (notes, chat) in [("REAMESHNOTES", "REAMESHCHAT"), ("ReaMeshNotes", "ReaMeshChat")] {
            let rpp = format!(
                "<REAPER_PROJECT\n  <EXTSTATE\n    <{notes}\n      0A 1:Private/mix.wav\n      {words}\n    >\n    <{chat}\n      0B_0 Private/mix.wav\n    >\n    <OTHER\n      KEY Audio/loop.wav\n    >\n  >\n  <TRACK\n    <ITEM\n      <SOURCE WAVE\n        FILE \"Audio/kick.wav\"\n      >\n    >\n  >\n>\n"
            );
            fs::write(dir.join("Song.rpp"), rpp).unwrap();
            let files = metas(&["Song.rpp", "Audio/kick.wav", "Audio/loop.wav", "Private/mix.wav"]);
            assert_eq!(
                kept(referenced_files(files, &dir, "Song.rpp", "")),
                ["Song.rpp", "Audio/kick.wav", "Audio/loop.wav"]
            );
        }
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn doc_references_sees_live_item_media() {
        let mut ds = DocState {
            doc: Doc::new(),
            last_state: StateMap::new(),
            locks: HashMap::new(),
            pending: HashMap::new(),
            unsent: false,
        };
        apply_changeset_to_doc(
            &mut ds,
            &json!({ "items": {
                "{I1}": { "present": true, "chunk": "<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/snare.wav\"\n  >\n>\n" },
                "{I2}": { "present": false, "chunk": "<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/deleted.wav\"\n  >\n>\n" },
            }}),
        );
        let doc = &ds.doc;
        assert!(doc_references(doc, "Audio/snare.wav"));
        assert!(!doc_references(doc, "Audio/deleted.wav"), "a deleted item references nothing");
        assert!(!doc_references(doc, "Private/secret.txt"));
        // Exact project-relative paths only (case and separators aside): a
        // same-named file elsewhere in the folder is not what the item uses.
        assert!(doc_references(doc, "audio/SNARE.wav"));
        assert!(!doc_references(doc, "Old/Audio/snare.wav"));
        assert!(!doc_references(doc, "snare.wav"));
    }

    #[test]
    fn media_order_follows_item_positions() {
        let rpp = "<REAPER_PROJECT\n<TRACK\n  <ITEM\n    POSITION 12.5\n    <SOURCE WAVE\n      FILE \"Audio\\late.wav\"\n    >\n  >\n  <ITEM\n    POSITION 3\n    <SOURCE SECTION\n      <SOURCE WAVE\n        FILE 'Audio/early.wav'\n      >\n    >\n  >\n  <ITEM\n    POSITION 40\n    <SOURCE WAVE\n      FILE \"Audio/early.wav\"\n    >\n  >\n>\n>\n";
        let order = media_order_from_rpp(rpp);
        assert_eq!(order["Audio/early.wav"], 3.0); // earliest use wins
        assert_eq!(order["Audio/late.wav"], 12.5); // backslashes normalized
        assert!(!order.contains_key("Audio/unused.wav"));
    }

    #[test]
    fn media_blanking_is_refused_only_for_file_to_empty() {
        let wave = "<ITEM\n  POSITION 1\n  <SOURCE WAVE\n    FILE \"Audio/kick.wav\"\n  >\n>\n";
        let empty = "<ITEM\n  POSITION 1\n  <SOURCE EMPTY\n  >\n>\n";
        let midi = "<ITEM\n  POSITION 1\n  <SOURCE MIDI\n    E 0 90 3c 60\n  >\n>\n";
        let moved = "<ITEM\n  POSITION 2\n  <SOURCE WAVE\n    FILE \"Audio/kick.wav\"\n  >\n>\n";
        assert!(blanks_media_source(wave, empty));
        assert!(!blanks_media_source(wave, moved)); // ordinary edit
        assert!(!blanks_media_source(empty, wave)); // media arriving: the good direction
        assert!(!blanks_media_source(midi, empty)); // never had a file
        assert!(!blanks_media_source(empty, empty));
        // Several takes: one of them going empty is refused, the rest of the
        // item notwithstanding; losing a take without an empty one is an edit.
        let two = "<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/a.wav\"\n  >\n  TAKE\n  <SOURCE WAVE\n    FILE \"Audio/b.wav\"\n  >\n>\n";
        let half = "<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/a.wav\"\n  >\n  TAKE\n  <SOURCE EMPTY\n  >\n>\n";
        let one = "<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/a.wav\"\n  >\n>\n";
        assert!(blanks_media_source(two, half));
        assert!(!blanks_media_source(two, one));
        assert!(!blanks_media_source(half, two)); // the second take's media arriving
        assert!(!blanks_media_source(half, half));

        let mut cs = json!({
            "items": {
                "a": {"chunk": empty, "track": "t"},
                "b": {"chunk": moved},
                "c": {"chunk": empty}
            },
            "tracks": {"t": {"name": "Drums"}}
        });
        let current = |id: &str| match id {
            "a" | "b" => Some(JsonValue::String(wave.to_string())),
            "c" => Some(JsonValue::String(midi.to_string())),
            _ => None,
        };
        reject_media_blanking(&mut cs, current, "test");
        assert_eq!(cs["items"]["a"], json!({"track": "t"})); // chunk gone, move kept
        assert_eq!(cs["items"]["b"]["chunk"], moved);
        assert_eq!(cs["items"]["c"]["chunk"], empty); // MIDI → empty is not media blanking
        assert_eq!(cs["tracks"]["t"]["name"], "Drums");

        // A changeset that only carried the blanking collapses to nothing.
        let mut lone = json!({"items": {"a": {"chunk": empty}}});
        reject_media_blanking(&mut lone, current, "test");
        assert!(lone.get("items").is_none());
    }

    #[test]
    fn ct_eq_matches_only_identical_slices() {
        assert!(ct_eq(b"", b""));
        assert!(ct_eq(b"deadbeef", b"deadbeef"));
        assert!(!ct_eq(b"deadbeef", b"deadbee0"));
        assert!(!ct_eq(b"short", b"longer"));
    }

    #[test]
    fn auth_token_is_deterministic_and_passphrase_bound() {
        // Empty passphrase => open session => empty token.
        assert_eq!(auth_token("salt", ""), "");
        // Same (salt, passphrase) => same token (both peers must agree).
        let a = auth_token("salt-abc", "hunter2");
        let b = auth_token("salt-abc", "hunter2");
        assert_eq!(a, b);
        assert_eq!(a.len(), 64); // 32 bytes hex
        // A different passphrase or salt yields a different token.
        assert_ne!(a, auth_token("salt-abc", "hunter3"));
        assert_ne!(a, auth_token("salt-xyz", "hunter2"));
    }

    #[test]
    fn presence_mac_binds_token_and_peer() {
        let a = presence_mac("token-a", "12D3KooPeerOne");
        // Deterministic: both ends derive the same value.
        assert_eq!(a, presence_mac("token-a", "12D3KooPeerOne"));
        assert_eq!(a.len(), 64);
        // A different token or a different sender yields a different MAC: a
        // captured beacon can't be replayed under another identity, and a
        // peer without the token can't produce a verifying one.
        assert_ne!(a, presence_mac("token-b", "12D3KooPeerOne"));
        assert_ne!(a, presence_mac("token-a", "12D3KooPeerTwo"));
        // Open sessions (empty token) still MAC: deterministic too.
        assert_eq!(presence_mac("", "p"), presence_mac("", "p"));
    }

    #[test]
    fn presence_detail_is_bounded_and_typed() {
        // `sel`: only non-empty strings, GUID-sized, at most PRESENCE_SEL_MAX.
        let mut big: Vec<JsonValue> = (0..PRESENCE_SEL_MAX + 10)
            .map(|i| json!(format!("{{guid-{i}}}")))
            .collect();
        big.push(json!(7));
        big.push(json!(""));
        let sel = sanitize_sel(Some(&json!(big)));
        assert_eq!(sel.len(), PRESENCE_SEL_MAX);
        assert_eq!(sel[0], "{guid-0}");
        assert!(sanitize_sel(Some(&json!("not-an-array"))).is_empty());
        assert!(sanitize_sel(None).is_empty());

        // `fx`: a track FX keeps track/fx/float, a take FX adds item/take;
        // unknown keys are dropped, wrong types fall back, no track = Null.
        let track = sanitize_fx(Some(&json!({"track": "{t}", "fx": 3, "float": true, "junk": 1})));
        assert_eq!(track, json!({"track": "{t}", "fx": 3, "float": true}));
        let take = sanitize_fx(Some(&json!({"track": "{t}", "item": "{i}", "take": 1, "fx": "x"})));
        assert_eq!(take, json!({"track": "{t}", "item": "{i}", "take": 1, "fx": 0, "float": false}));
        assert_eq!(sanitize_fx(Some(&json!({"fx": 1}))), JsonValue::Null);
        assert_eq!(sanitize_fx(Some(&json!([1, 2]))), JsonValue::Null);
        assert_eq!(sanitize_fx(None), JsonValue::Null);
        // A negative index can't address anything: clamped to 0.
        assert_eq!(sanitize_fx(Some(&json!({"track": "{t}", "fx": -5})))["fx"], 0);
    }

    #[test]
    fn sealed_gossip_roundtrips_and_binds_key_and_sender() {
        let key = gossip_key("token-a").expect("protected session must derive a key");
        let msg = b"Ahello-world";
        let sealed = seal_session_msg(&key, msg, "12D3KooPeerOne").unwrap();
        assert_eq!(sealed[0], TAG_SEALED);
        assert!(sealed.len() > 1 + SEAL_NONCE_LEN + msg.len(), "must carry nonce + auth tag");
        // Round-trip against the same sender id.
        assert_eq!(open_session_msg(&key, &sealed, "12D3KooPeerOne").unwrap(), msg);
        // A replay under a different (transport-authenticated) peer id fails.
        assert!(open_session_msg(&key, &sealed, "12D3KooPeerTwo").is_none());
        // A different token (other passphrase / no passphrase) can't open it.
        let other = gossip_key("token-b").unwrap();
        assert!(open_session_msg(&other, &sealed, "12D3KooPeerOne").is_none());
        // Tampering is detected.
        let mut bad = sealed.clone();
        *bad.last_mut().unwrap() ^= 1;
        assert!(open_session_msg(&key, &bad, "12D3KooPeerOne").is_none());
        // Truncation is rejected, not panicked on.
        assert!(open_session_msg(&key, &sealed[..10], "12D3KooPeerOne").is_none());
        assert!(open_session_msg(&key, &[], "12D3KooPeerOne").is_none());
        // Fresh nonce per seal: the same message never seals identically.
        let sealed2 = seal_session_msg(&key, msg, "12D3KooPeerOne").unwrap();
        assert_ne!(sealed, sealed2);
        // Open sessions have no key at all: gossip stays plaintext.
        assert!(gossip_key("").is_none());
    }

    #[test]
    fn auth_and_sealing_bytes_are_wire_stable() {
        // Known answers from argon2 0.5.3 + chacha20poly1305 0.10.1. Peers on
        // different builds must derive the same token and open each other's
        // sealed gossip, so a dependency bump that changes either output is a
        // wire change and needs a PROTO bump.
        let token = auth_token("salt-abc", "hunter2");
        assert_eq!(token, "3b7578c63371470c2a87e10ddcbfc8afe1154d61649ff26ec47b97665c3bbdbb");
        let hex = "5824242424242424242424242424242424242424242424242461e21698d50c45\
                   1221db05239abb2ae4ea0183f5410b671ef07f64db";
        let sealed: Vec<u8> = (0..hex.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap())
            .collect();
        let key = gossip_key(&token).unwrap();
        assert_eq!(open_session_msg(&key, &sealed, "12D3KooPeerOne").unwrap(), b"Ahello-world");
    }

    #[test]
    fn percent_coding_roundtrips() {
        let s = "Late Night Mix & friends / 100% ünïcödé ~._-";
        let enc = percent_encode(s);
        assert!(enc.chars().all(|c| c.is_ascii_alphanumeric() || "%-._~".contains(c)));
        assert_eq!(percent_decode(&enc).unwrap(), s);
        // `+` is not a space here (URI, not a form body).
        assert_eq!(percent_decode("a+b").unwrap(), "a+b");
        // Malformed escapes and invalid UTF-8 are refused, not mangled.
        assert!(percent_decode("%").is_none());
        assert!(percent_decode("%2").is_none());
        assert!(percent_decode("%zz").is_none());
        assert!(percent_decode("%ff%fe").is_none());
    }

    #[test]
    fn ticket_endpoints_skip_undialable_addresses() {
        let listen: Vec<Multiaddr> = [
            "/ip4/127.0.0.1/tcp/54001",
            "/ip4/0.0.0.0/tcp/54001",
            "/ip4/169.254.3.4/tcp/54001",
            "/ip6/fe80::1/tcp/54001",
            "/ip6/::1/tcp/54001",
            "/ip4/192.168.1.7/tcp/54001",
            "/ip4/127.0.0.1/udp/54002/quic-v1",
            "/ip4/192.168.1.7/udp/54002/quic-v1",
            "/ip4/100.101.102.103/udp/54002/quic-v1",
        ]
        .iter()
        .map(|a| a.parse().unwrap())
        .collect();
        let (ips, tcp, quic) = ticket_endpoints(&listen);
        assert_eq!(ips, vec![IpAddr::from([192, 168, 1, 7]), IpAddr::from([100, 101, 102, 103])]);
        assert_eq!((tcp, quic), (54001, 54002));
        // Nothing dialable at all: no ticket.
        let lo: Vec<Multiaddr> = vec!["/ip4/127.0.0.1/tcp/1".parse().unwrap()];
        assert!(ticket_endpoints(&lo).0.is_empty());
    }

    #[test]
    fn ticket_roundtrips_and_rejects_garbage() {
        let peer_str = "12D3KooWQYhTNQdmr3ArTeUHRYzFg94BKyTkoWBDWez9kSCVe2Xo";
        let peer: PeerId = peer_str.parse().unwrap();
        let ips = [IpAddr::from([192, 168, 1, 7]), IpAddr::from([100, 101, 102, 103])];
        let protected = TicketExtra { auth: true, ..Default::default() };
        let ticket = encode_ticket("abc123-9f", "Late Night Mix & more", peer_str, &ips, 54001, 54002, &protected);
        assert!(ticket.starts_with("reamesh://join/abc123-9f?"), "{ticket}");
        assert!(ticket.contains("n=Late%20Night%20Mix%20%26%20more"), "{ticket}");
        assert!(ticket.contains("&s=1&"), "{ticket}");
        assert!(ticket.contains("&a=192.168.1.7,100.101.102.103&"), "{ticket}");
        assert!(!ticket.contains(char::is_whitespace));
        let info = parse_ticket(&ticket).expect("well-formed ticket must parse");
        assert_eq!(info.session_id, "abc123-9f");
        assert_eq!(info.session_name, "Late Night Mix & more");
        assert_eq!(info.peer, peer);
        // Every IP expands to one address per transport.
        assert_eq!(info.addrs.len(), 4);
        assert!(info.addrs.contains(&"/ip4/192.168.1.7/tcp/54001".parse().unwrap()));
        assert!(info.addrs.contains(&"/ip4/100.101.102.103/udp/54002/quic-v1".parse().unwrap()));
        // Surrounding whitespace from a sloppy paste, a capitalised scheme and
        // a trailing slash after the id are tolerated.
        assert!(parse_ticket(&format!("  {ticket}\n")).is_some());
        assert!(parse_ticket(&ticket.replacen("reamesh", "ReaMesh", 1)).is_some());
        assert!(parse_ticket(&ticket.replacen("abc123-9f?", "abc123-9f/?", 1)).is_some());
        // Open session, TCP only, no name: the optional parts are absent.
        let open = encode_ticket("abc", "", peer_str, &ips[..1], 54001, 0, &TicketExtra::default());
        assert!(!open.contains("n=") && !open.contains("s=") && !open.contains("q="), "{open}");
        assert_eq!(parse_ticket(&open).unwrap().addrs.len(), 1);
        // An unknown parameter (a future version) is ignored, not refused.
        assert!(parse_ticket(&format!("{ticket}&z=1")).is_some());
        // Garbage in all its forms is rejected.
        assert!(parse_ticket("").is_none());
        assert!(parse_ticket("reamesh://join/").is_none());
        assert!(parse_ticket("reamesh://join/abc").is_none()); // no peer, no address
        assert!(parse_ticket(&ticket.replacen("reamesh://join/", "https://join/", 1)).is_none());
        assert!(parse_ticket(&ticket.replacen("reamesh://join/", "reamesh://host/", 1)).is_none());
        assert!(parse_ticket(&format!("reamesh://join/{}", "x".repeat(TICKET_MAX_LEN))).is_none());
        assert!(parse_ticket("reamesh://join/é").is_none()); // non-ASCII never panics
        assert!(parse_ticket(&ticket.replace("abc123-9f", "../etc")).is_none()); // hostile id
        assert!(parse_ticket(&ticket.replace(peer_str, "not-a-peer-id")).is_none());
        assert!(parse_ticket(&ticket.replace("a=192.168.1.7,100.101.102.103", "a=nope")).is_none());
        assert!(parse_ticket(&ticket.replace("&t=54001&q=54002", "")).is_none()); // no port
        assert!(parse_ticket(&ticket.replace("t=54001", "t=70000")).is_none());
        assert!(parse_ticket(&ticket.replace("t=54001", "t=0")).is_none());
    }

    #[test]
    fn ticket_carries_relays_and_the_link_secret_but_never_a_key() {
        let peer_str = "12D3KooWQYhTNQdmr3ArTeUHRYzFg94BKyTkoWBDWez9kSCVe2Xo";
        let relay_peer = "12D3KooWDpJ7As7BWAwRMfu1VU2WCqNjvq387JEYKDBj4kx6nXTN";
        let code = relay::parse_relay_code(&format!(
            "reamesh://relay/{relay_peer}?a=203.0.113.5&d=relay.example.org&t=4001&q=4001&k={}",
            "ab".repeat(32)
        ))
        .unwrap();
        let extra = TicketExtra {
            auth: false,
            secret: "0123456789abcdef0123456789abcdef".into(),
            relays: vec![code.addr.clone()],
        };
        let ips = [IpAddr::from([192, 168, 1, 7])];
        let ticket = encode_ticket("abc", "Mix", peer_str, &ips, 54001, 54002, &extra);
        assert!(!ticket.contains(&"ab".repeat(32)), "{ticket}");
        assert!(ticket.contains("&x=0123456789abcdef0123456789abcdef"), "{ticket}");
        assert!(ticket.contains(&format!("&r={relay_peer}~203.0.113.5~4001~4001~relay.example.org")), "{ticket}");
        let info = parse_ticket(&ticket).unwrap();
        assert_eq!(info.secret, extra.secret);
        assert_eq!(info.relays, vec![code.addr.clone()]);
        assert_eq!(info.addrs.len(), 2);
        // Relay circuits: IP and DNS name, both transports.
        let circuits = info.circuit_addrs();
        assert_eq!(circuits.len(), 4);
        assert!(circuits.iter().all(|a| a.to_string().ends_with("/p2p-circuit")));
        // A link with only relays is still a link; one with neither is not.
        let relay_only = ticket.replace("&a=192.168.1.7&t=54001&q=54002", "");
        let info = parse_ticket(&relay_only).expect("relay-only ticket");
        assert!(info.addrs.is_empty());
        assert_eq!(info.relays.len(), 1);
        let bare = relay_only.replace(&format!("&r={}", relay::ticket_param(&code.addr)), "");
        assert!(parse_ticket(&bare).is_none(), "{bare}");
        // A malformed secret refuses the link; a malformed relay entry is skipped.
        assert!(parse_ticket(&ticket.replace("&x=0123456789abcdef0123456789abcdef", "&x=zz")).is_none());
        assert_eq!(parse_ticket(&format!("{ticket}&r=garbage")).unwrap().relays.len(), 1);
    }

    #[test]
    fn ticket_drops_local_and_non_host_addresses() {
        let peer_str = "12D3KooWQYhTNQdmr3ArTeUHRYzFg94BKyTkoWBDWez9kSCVe2Xo";
        let with = |a: &str| format!("reamesh://join/abc?p={peer_str}&a={a}&t=54001");
        for bad in [
            "127.0.0.1",
            "127.8.9.10",
            "0.0.0.0",
            "169.254.1.1",
            "224.0.0.251",
            "239.1.2.3",
            "255.255.255.255",
            "::1",
            "::",
            "fe80::1",
            "ff02::fb",
            "::ffff:127.0.0.1",
            "::ffff:169.254.1.1",
        ] {
            assert!(parse_ticket(&with(bad)).is_none(), "{bad} accepted");
        }
        // A bad address next to a good one is dropped, the good one kept.
        let info = parse_ticket(&with("127.0.0.1,192.168.1.7,ff02::1,fd00::5")).unwrap();
        assert_eq!(
            info.addrs,
            vec![
                "/ip4/192.168.1.7/tcp/54001".parse::<Multiaddr>().unwrap(),
                "/ip6/fd00::5/tcp/54001".parse::<Multiaddr>().unwrap(),
            ]
        );
    }

    #[test]
    fn concurrent_instances_claim_distinct_identity_slots() {
        let dir = std::env::temp_dir().join(format!(
            "reamesh-idslot-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let base = dir.join("reamesh-identity.key");
        // Two "instances" (two independent lock handles) get two slots…
        let (p1, l1) = claim_identity_slot(&base);
        let (p2, l2) = claim_identity_slot(&base);
        assert_eq!(p1, base);
        assert_eq!(p2, dir.join("reamesh-identity.2.key"));
        assert!(l1.is_some() && l2.is_some());
        // …with distinct keypairs, so they are distinct peers.
        let k1 = load_or_create_identity_at(&p1);
        let k2 = load_or_create_identity_at(&p2);
        assert_ne!(k1.public().to_peer_id(), k2.public().to_peer_id());
        assert_eq!(identities_at(&base), [k1, k2].map(|k| k.public().to_peer_id().to_string()));
        // Releasing the primary lock hands the primary identity to the next
        // instance (a restarted first REAPER keeps its old peer id).
        drop(l1);
        let (p3, _l3) = claim_identity_slot(&base);
        assert_eq!(p3, base);
        assert_eq!(
            load_or_create_identity_at(&p3).public().to_peer_id().to_string(),
            identities_at(&base)[0]
        );
        drop(l2);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn identity_persists_and_survives_corruption() {
        let dir = std::env::temp_dir().join(format!("reamesh-id-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let path = dir.join("identity.key");
        // First use mints and persists.
        let a = load_or_create_identity_at(&path);
        assert!(path.is_file(), "identity must be persisted");
        // Reusing the path must load the same identity.
        let b = load_or_create_identity_at(&path);
        assert_eq!(
            a.public().to_peer_id(),
            b.public().to_peer_id(),
            "the persisted identity must be stable across loads"
        );
        // A corrupt file is replaced, not crashed on.
        fs::write(&path, b"not a keypair").unwrap();
        let c = load_or_create_identity_at(&path);
        assert_ne!(a.public().to_peer_id(), c.public().to_peer_id());
        // Reset = delete: the next load mints fresh (per-install, revocable).
        fs::remove_file(&path).unwrap();
        let d = load_or_create_identity_at(&path);
        assert_ne!(c.public().to_peer_id(), d.public().to_peer_id());
        let _ = fs::remove_dir_all(&dir);
    }

    /// The name and colour a note gets when REAPER runs without the app.
    #[test]
    fn profile_is_remembered_across_starts() {
        let dir = std::env::temp_dir().join(format!("reamesh-profile-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let stored = || load_profile_at(&dir.join("reamesh-profile.json"));
        let start = || {
            *PROFILE.lock().unwrap() = Default::default();
            set_identity_path(dir.join("reamesh-identity.key").to_str().unwrap());
            PROFILE.lock().unwrap().clone()
        };
        let profile = |name: &str, color: &str| (name.to_string(), color.to_string());

        assert_eq!(start(), profile("", ""), "nothing is known before the app was there");
        set_profile("Lena \"L\" Ö", "#ec4899");
        assert_eq!(start(), profile("Lena \"L\" Ö", "#ec4899"));
        // The latest one, and what the app says beats the file.
        set_profile("Ben", "#22c55e");
        assert_eq!(stored(), Some(profile("Ben", "#22c55e")));
        set_profile("Sam", "#22c55e");
        set_identity_path(dir.join("reamesh-identity.key").to_str().unwrap());
        assert_eq!(*PROFILE.lock().unwrap(), profile("Sam", "#22c55e"));
        // An app without a name yet does not wipe the one that is known.
        set_profile("", "#22c55e");
        assert_eq!(start(), profile("Sam", "#22c55e"));
        // Limits hold for the file too, and a broken one is as good as none.
        let long = json!({ "name": "x".repeat(500), "color": 7 }).to_string();
        fs::write(dir.join("reamesh-profile.json"), long).unwrap();
        assert_eq!(start(), profile(&"x".repeat(64), ""));
        fs::write(dir.join("reamesh-profile.json"), b"{\"name\":").unwrap();
        assert_eq!(start(), profile("", ""));
        let left: Vec<_> = fs::read_dir(&dir).unwrap().map(|f| f.unwrap().file_name()).collect();
        assert!(left.iter().all(|f| !f.to_string_lossy().ends_with(".part")), "{left:?}");

        *PROFILE.lock().unwrap() = Default::default();
        *IDENTITY_LOCK.lock().unwrap() = None;
        *IDENTITY_PATH.lock().unwrap() = None;
        *IDENTITY_BASE.lock().unwrap() = None;
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn random_hex_is_unique_and_correct_length() {
        let a = random_hex(16);
        let b = random_hex(16);
        assert_eq!(a.len(), 32);
        assert_ne!(a, b, "two CSPRNG salts must not collide");
    }

    #[test]
    fn zstd_decode_bounded_accepts_normal_chunk() {
        let plain = vec![7u8; 4096];
        let comp = zstd::encode_all(&plain[..], 3).unwrap();
        let out = zstd_decode_bounded(&comp, CHUNK_SIZE as usize).unwrap();
        assert_eq!(out, plain);
    }

    #[test]
    fn zstd_decode_bounded_rejects_decompression_bomb() {
        // Highly compressible 8 MB payload -> tiny compressed stream that would
        // inflate well past the 1 MB chunk limit.
        let bomb_plain = vec![0u8; 8 * 1024 * 1024];
        let comp = zstd::encode_all(&bomb_plain[..], 3).unwrap();
        assert!(comp.len() < CHUNK_SIZE as usize, "test setup: bomb must be small compressed");
        assert!(
            zstd_decode_bounded(&comp, CHUNK_SIZE as usize).is_err(),
            "decompression past the limit must be rejected, not allocated"
        );
    }

    /// Plug-in state as REAPER stores it: binary encoded as base64 lines.
    /// `structured` mixes in runs of repeated bytes (parameter tables, padding)
    /// like a real sampler patch; otherwise the bytes are pseudo-random (an
    /// already-compressed state, the worst case).
    fn base64_state(bytes: usize, structured: bool) -> String {
        const ALPHA: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        let mut x: u64 = 0x9E37_79B9_7F4A_7C15;
        let mut raw = Vec::with_capacity(bytes);
        while raw.len() < bytes {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            if structured && x % 4 == 0 {
                raw.extend(std::iter::repeat_n((x >> 8) as u8 & 0x0f, 16 + (x >> 32) as usize % 48));
            } else {
                raw.extend_from_slice(&x.to_le_bytes());
            }
        }
        raw.truncate(bytes);
        let mut out = String::new();
        for (i, c) in raw.chunks(3).enumerate() {
            if i % 43 == 0 {
                out.push_str("\n      ");
            }
            let n = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32;
            for k in 0..4 {
                out.push(ALPHA[(n >> (18 - 6 * k)) as usize & 63] as char);
            }
        }
        out
    }

    #[test]
    fn compressed_gossip_roundtrips_and_shrinks_big_state() {
        for structured in [false, true] {
            let state = base64_state(500 * 1024, structured);
            let mut msg = vec![TAG_PROPOSAL];
            msg.extend_from_slice(
                json!({"tracks":{"{T}":{"fxchain": format!("<FXCHAIN\n<VST{state}\n>\n>\n")}}})
                    .to_string()
                    .as_bytes(),
            );
            let t0 = Instant::now();
            let packed = compress_session_msg(&msg);
            let took = t0.elapsed();
            assert_eq!(packed[0], TAG_COMPRESSED);
            assert!(packed.len() < msg.len() * 4 / 5, "base64 must shrink");
            eprintln!(
                "{} state: {} KiB -> {} KiB on the wire in {took:?}",
                if structured { "structured" } else { "random" },
                msg.len() / 1024,
                packed.len() / 1024
            );
            assert_eq!(inflate_session_msg(packed.into_owned(), MAX_INFLATED_GOSSIP).unwrap(), msg);
        }
    }

    #[test]
    fn small_or_incompressible_gossip_goes_out_bare() {
        // Below the threshold: untouched, not even copied.
        let small = b"N{\"name\":\"Ann\"}".to_vec();
        assert!(matches!(compress_session_msg(&small), std::borrow::Cow::Borrowed(_)));
        // Just below the threshold, however compressible: still bare.
        let mut edge = vec![TAG_AUTHORITATIVE];
        edge.resize(COMPRESS_MIN_BYTES - 1, b'a');
        assert_eq!(&*compress_session_msg(&edge), &edge[..]);
        // Big but incompressible: wrapping wouldn't save anything.
        let mut noise = vec![TAG_AUTHORITATIVE];
        let mut x: u64 = 1;
        while noise.len() < 64 * 1024 {
            x = x.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
            noise.push((x >> 56) as u8);
        }
        assert_eq!(&*compress_session_msg(&noise), &noise[..]);
        // A bare message passes the receive side unchanged.
        assert_eq!(inflate_session_msg(small.clone(), MAX_INFLATED_GOSSIP).unwrap(), small);
    }

    fn wrap_z(inner: &[u8]) -> Vec<u8> {
        let mut z = vec![TAG_COMPRESSED];
        z.extend_from_slice(&zstd::bulk::compress(inner, 3).unwrap());
        z
    }

    #[test]
    fn compressed_gossip_refuses_nesting_and_garbage() {
        let mut big = vec![TAG_AUTHORITATIVE];
        big.resize(16 * 1024, b'q');
        let once = compress_session_msg(&big).into_owned();
        assert_eq!(once[0], TAG_COMPRESSED);
        // A 'Z' inside a 'Z' is never produced: refused.
        assert!(inflate_session_msg(wrap_z(&once), MAX_INFLATED_GOSSIP).is_none());
        // Nor is an 'X' inside a 'Z' (sealing always wraps compression).
        let key = gossip_key("tok").unwrap();
        let sealed = seal_session_msg(&key, &big, "12D3KooPeerOne").unwrap();
        assert!(inflate_session_msg(wrap_z(&sealed), MAX_INFLATED_GOSSIP).is_none());
        // Empty inner message, truncated frame, plain garbage.
        assert!(inflate_session_msg(wrap_z(b""), MAX_INFLATED_GOSSIP).is_none());
        assert!(inflate_session_msg(once[..once.len() / 2].to_vec(), MAX_INFLATED_GOSSIP).is_none());
        assert!(inflate_session_msg(b"Znot zstd at all".to_vec(), MAX_INFLATED_GOSSIP).is_none());
        assert!(inflate_session_msg(vec![TAG_COMPRESSED], MAX_INFLATED_GOSSIP).is_none());
        // Compress-then-seal round trip, the protected session's wire form.
        let wire = seal_session_msg(&key, &once, "12D3KooPeerOne").unwrap();
        let opened = open_session_msg(&key, &wire, "12D3KooPeerOne").unwrap();
        assert_eq!(inflate_session_msg(opened, MAX_INFLATED_GOSSIP).unwrap(), big);
    }

    #[test]
    fn compressed_gossip_refuses_bombs() {
        // Declared size past the limit: refused from the frame header alone.
        let mut bomb = vec![TAG_AUTHORITATIVE];
        bomb.resize(1024 * 1024 + 1, 0);
        let z = wrap_z(&bomb);
        assert!(z.len() < 1024, "test setup: bomb must be small compressed");
        assert!(inflate_session_msg(z.clone(), 1024 * 1024).is_none());
        assert_eq!(inflate_session_msg(z, 2 * 1024 * 1024).unwrap(), bomb);

        // A frame claiming more than the real cap, streamed so the test never
        // holds it inflated: refused before anything is allocated.
        let n = MAX_INFLATED_GOSSIP as u64 + 1;
        let mut enc = zstd::stream::Encoder::new(vec![TAG_COMPRESSED], 1).unwrap();
        enc.set_pledged_src_size(Some(n)).unwrap();
        std::io::copy(&mut std::io::repeat(b'A').take(n), &mut enc).unwrap();
        let huge = enc.finish().unwrap();
        assert!(huge.len() < MAX_GOSSIP_MESSAGE, "fits the wire cap");
        assert!(inflate_session_msg(huge, MAX_INFLATED_GOSSIP).is_none());

        // A frame that doesn't declare its size (ours always do): refused.
        let mut enc = zstd::stream::Encoder::new(vec![TAG_COMPRESSED], 1).unwrap();
        enc.include_contentsize(false).unwrap();
        enc.write_all(&bomb).unwrap();
        assert!(inflate_session_msg(enc.finish().unwrap(), MAX_INFLATED_GOSSIP).is_none());

        // Whatever compression allows, the inflated cap stays above the wire
        // cap (a full-state update that fits compressed must inflate) and
        // within the pending-update byte budget.
        assert!(MAX_INFLATED_GOSSIP > MAX_GOSSIP_MESSAGE);
        assert!(MAX_INFLATED_GOSSIP <= MAX_PENDING_BYTES);
    }
}
