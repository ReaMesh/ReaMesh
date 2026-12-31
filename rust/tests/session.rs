//! In-process owner/client session tests: two complete peers (two Tokio
//! runtimes, two swarms, one authoritative doc + one replica) over loopback.
//!
//! Requires real sockets (mDNS may be unavailable; the tests fall back to
//! dialing the peer's listen addresses directly).

use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use reamesh::Reamesh;
use serde_json::{Value, json};

const KICK_SIZE: usize = 2 * 1024 * 1024 + 12345; // >1 chunk, not chunk-aligned

/// Every test peer starts through these two: they keep the swarms on loopback
/// (no mDNS, no LAN-facing listener), so a freshly built test binary never
/// raises a firewall prompt on Windows. Peers find each other by explicit dial.
fn host(name: &str, dir: &str, file: &str, pass: &str) -> anyhow::Result<Box<Reamesh>> {
    reamesh::set_loopback_only(true);
    Reamesh::host(name, dir, file, pass)
}

fn join(staging: &str) -> anyhow::Result<Box<Reamesh>> {
    reamesh::set_loopback_only(true);
    Reamesh::join(staging)
}

fn wait_until(timeout: Duration, mut f: impl FnMut() -> bool) -> bool {
    let deadline = Instant::now() + timeout;
    while Instant::now() < deadline {
        if f() {
            return true;
        }
        std::thread::sleep(Duration::from_millis(100));
    }
    false
}

fn temp_dir(tag: &str) -> PathBuf {
    let nanos = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let dir = std::env::temp_dir().join(format!(
        "reamesh-test-{tag}-{}-{nanos:x}",
        std::process::id()
    ));
    fs::create_dir_all(&dir).unwrap();
    dir
}

/// A small but realistic project directory: .rpp, a subdirectory with a
/// multi-chunk media file, an empty file, and files that must NOT transfer
/// (a backup, a dotfile, and media lying in the folder that the project
/// never uses).
fn make_project(dir: &Path) {
    fs::write(
        dir.join("Song.rpp"),
        "<REAPER_PROJECT 0.1\n<TRACK\n  <ITEM\n    POSITION 0\n    <SOURCE WAVE\n      FILE \"Audio/kick.wav\"\n    >\n  >\n>\n<NOTES 0 2\n  |see notes.txt\n>\n>\n",
    )
    .unwrap();
    fs::create_dir_all(dir.join("Unused")).unwrap();
    fs::write(dir.join("Unused/outtake.wav"), b"not part of the song").unwrap();
    fs::create_dir_all(dir.join("Audio")).unwrap();
    let kick: Vec<u8> = (0..KICK_SIZE).map(|i| (i % 251) as u8).collect();
    fs::write(dir.join("Audio/kick.wav"), kick).unwrap();
    fs::write(dir.join("notes.txt"), b"").unwrap();
    fs::write(dir.join("Song.rpp-bak"), b"backup").unwrap();
    fs::write(dir.join(".DS_Store"), b"junk").unwrap();
}

fn session_id_of(owner: &Reamesh) -> String {
    let status: Value = serde_json::from_str(&owner.status_json()).unwrap();
    status["session_id"].as_str().unwrap().to_string()
}

fn interconnect(a: &Reamesh, b: &Reamesh) {
    for addr in b.listen_addrs() {
        a.dial(&addr);
    }
    for addr in a.listen_addrs() {
        b.dial(&addr);
    }
}

/// Host a session over `project_dir`, join it from a client, and wait until
/// the download finished and both sides see each other on the session topic.
fn establish(session_name: &str, project_dir: &Path, staging: &Path) -> (Box<Reamesh>, Box<Reamesh>) {
    establish_pass(session_name, project_dir, staging, "")
}

/// Like `establish`, but the session is passphrase-protected; the client joins
/// with `pass`. Exercises the authenticated download and (token-gated) edit
/// paths end to end.
fn establish_pass(
    session_name: &str,
    project_dir: &Path,
    staging: &Path,
    pass: &str,
) -> (Box<Reamesh>, Box<Reamesh>) {
    let owner = host(session_name, project_dir.to_str().unwrap(), "Song.rpp", pass)
        .expect("host failed");
    let client = join(staging.to_str().unwrap()).expect("join failed");
    connect(&owner, &client, pass);
    (owner, client)
}

/// `client` joins `owner`'s session and both see each other in it.
fn connect(owner: &Reamesh, client: &Reamesh, pass: &str) {
    let sid = session_id_of(owner);

    // mDNS with explicit-dial fallback (sandboxed/multicast-less environments).
    let discovered = wait_until(Duration::from_secs(20), || {
        interconnect(owner, client);
        client.sessions_json().contains(&sid)
    });
    assert!(discovered, "client never saw the session announcement");

    assert!(client.join_session(&sid, pass), "join_session refused");
    let ready = wait_until(Duration::from_secs(30), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        assert_ne!(s["state"], "failed", "download failed: {}", s["message"]);
        s["state"] == "ready"
    });
    assert!(ready, "download never completed: {}", client.status_json());

    let meshed = wait_until(Duration::from_secs(15), || {
        owner.connected_peers() >= 1 && client.connected_peers() >= 1
    });
    assert!(meshed, "session topic mesh never formed");
}

/// Read tracks["<guid>"]["<field>"] out of a snapshot_json string.
fn field(snapshot_json: &str, guid: &str, field: &str) -> Value {
    let v: Value = serde_json::from_str(snapshot_json).unwrap();
    v["tracks"][guid][field].clone()
}

/// Apply every drained changeset to `state` (a tiny stand-in for REAPER) and
/// return whether anything arrived.
fn drain_into(peer: &Reamesh, state: &mut serde_json::Map<String, Value>) -> bool {
    let drained: Value = serde_json::from_str(&peer.drain_remote()).unwrap();
    let mut any = false;
    for cs in drained.as_array().unwrap() {
        for (guid, fields) in cs["tracks"].as_object().unwrap() {
            any = true;
            let entry = state
                .entry(guid.clone())
                .or_insert_with(|| Value::Object(Default::default()));
            for (k, v) in fields.as_object().unwrap() {
                entry[k] = v.clone();
            }
        }
    }
    any
}

#[test]
fn client_join_downloads_project_files() {
    let project = temp_dir("proj-files");
    let staging = temp_dir("staging-files");
    make_project(&project);

    let (owner, client) = establish("files-test", &project, &staging);

    let status: Value = serde_json::from_str(&client.status_json()).unwrap();
    let path = PathBuf::from(status["project_path"].as_str().unwrap());
    assert!(path.ends_with("Song.rpp"), "unexpected project path {path:?}");
    let dest = path.parent().unwrap();

    assert_eq!(
        fs::read(dest.join("Song.rpp")).unwrap(),
        fs::read(project.join("Song.rpp")).unwrap()
    );
    assert_eq!(
        fs::read(dest.join("Audio/kick.wav")).unwrap(),
        fs::read(project.join("Audio/kick.wav")).unwrap(),
        "media file corrupted in transfer"
    );
    assert_eq!(fs::read(dest.join("notes.txt")).unwrap(), b"");
    assert!(!dest.join("Song.rpp-bak").exists(), "backup file should not transfer");
    assert!(!dest.join(".DS_Store").exists(), "hidden file should not transfer");
    assert!(!dest.join("Unused/outtake.wav").exists(), "media the project doesn't use should not transfer");

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn ticket_join_works_without_lan_discovery() {
    let project = temp_dir("proj-ticket");
    let staging = temp_dir("staging-ticket");
    make_project(&project);

    // Passphrase-protected, so this also runs the sealed-gossip path.
    let owner = host("ticket-test", project.to_str().unwrap(), "Song.rpp", "hunter2")
        .expect("host failed");
    // The ticket appears once the host knows its listen addresses.
    let mut ticket = String::new();
    assert!(
        wait_until(Duration::from_secs(10), || {
            ticket = owner.session_ticket();
            !ticket.is_empty()
        }),
        "host never produced a ticket"
    );
    assert!(ticket.starts_with("reamesh://join/"), "unexpected ticket format: {ticket}");
    // A dialable IP and at least one port must be in there. The test swarms
    // listen on loopback only, which tickets then admit; that a real host's
    // loopback stays out is covered by `ticket_endpoints_skip_undialable_addresses`.
    assert!(ticket.contains("&a=") && (ticket.contains("&t=") || ticket.contains("&q=")), "{ticket}");

    let client = join(staging.to_str().unwrap()).expect("join failed");
    assert_eq!(client.session_ticket(), "", "clients must not mint tickets");
    // Garbage is refused outright.
    assert!(!client.join_ticket("reamesh://join/garbage!", "hunter2"));
    assert!(!client.join_ticket("", "hunter2"));

    // Deliberately no interconnect(): the ticket alone must reach the host.
    // First the passphrase pre-check through the ticket, wrong then right.
    assert!(client.check_ticket(&ticket, "wrong-pass"));
    let wrong = wait_until(Duration::from_secs(45), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["probe"]["ok"] == false
    });
    assert!(wrong, "wrong-passphrase ticket check never resolved");
    assert!(client.check_ticket(&ticket, "hunter2"));
    let right = wait_until(Duration::from_secs(45), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["probe"]["ok"] == true
    });
    assert!(right, "right-passphrase ticket check never resolved");

    assert!(client.join_ticket(&ticket, "hunter2"), "join_ticket refused");
    let ready = wait_until(Duration::from_secs(45), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        assert_ne!(s["state"], "failed", "ticket join failed: {}", s["message"]);
        s["state"] == "ready"
    });
    assert!(ready, "ticket join never completed: {}", client.status_json());

    let status: Value = serde_json::from_str(&client.status_json()).unwrap();
    let path = PathBuf::from(status["project_path"].as_str().unwrap());
    assert_eq!(
        fs::read(&path).unwrap(),
        fs::read(project.join("Song.rpp")).unwrap(),
        "project file corrupted over ticket join"
    );

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn ticket_join_against_dead_host_fails_instead_of_hanging() {
    // Joining with a ticket from a stopped host must fail within the timeout.
    let project = temp_dir("proj-deadticket");
    let staging = temp_dir("staging-deadticket");
    make_project(&project);

    let owner = host("dead-ticket", project.to_str().unwrap(), "Song.rpp", "hunter2")
        .expect("host failed");
    let mut ticket = String::new();
    assert!(
        wait_until(Duration::from_secs(10), || {
            ticket = owner.session_ticket();
            !ticket.is_empty()
        }),
        "host never produced a ticket"
    );
    // Stop hosting: the ticket's addresses are now dead.
    drop(owner);

    let client = join(staging.to_str().unwrap()).expect("join failed");
    assert!(client.join_ticket(&ticket, "hunter2"), "join_ticket refused");
    // It must resolve to "failed" within the ticket-join timeout (+ margin),
    // not sit on "connecting" forever.
    let failed = wait_until(Duration::from_secs(40), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["state"] == "failed"
    });
    assert!(
        failed,
        "join against a dead ticket never failed: {}",
        client.status_json()
    );

    // The passphrase pre-check against a dead ticket must likewise resolve
    // (to ok:false), not hang.
    assert!(client.check_ticket(&ticket, "hunter2"));
    let resolved = wait_until(Duration::from_secs(40), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["probe"]["ok"] == false
    });
    assert!(resolved, "check against a dead ticket never resolved");

    drop(client);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn owner_edit_propagates_to_client() {
    let project = temp_dir("proj-owneredit");
    let staging = temp_dir("staging-owneredit");
    make_project(&project);
    let (owner, client) = establish("owneredit-test", &project, &staging);

    owner.push_local(
        r#"{"tracks":{"{T1}":{"present":true,"index":0,"name":"Drums","vol":0.8,"pan":0.0,"mute":false,"solo":false}}}"#,
    );

    let mut applied = serde_json::Map::new();
    let arrived = wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut applied);
        applied.get("{T1}").map(|t| t["name"] == "Drums").unwrap_or(false)
    });
    assert!(arrived, "owner edit never reached the client");
    assert_eq!(field(&client.snapshot_json(), "{T1}", "vol"), 0.8);

    // No echo afterwards.
    std::thread::sleep(Duration::from_millis(700));
    assert_eq!(client.drain_remote(), "[]");
    assert_eq!(owner.drain_remote(), "[]");

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn client_edit_proposes_and_propagates() {
    let project = temp_dir("proj-clientedit");
    let staging = temp_dir("staging-clientedit");
    make_project(&project);
    let (owner, client) = establish("clientedit-test", &project, &staging);

    // Owner creates the track, client renames it once it sees it.
    owner.push_local(
        r#"{"tracks":{"{T2}":{"present":true,"index":0,"name":"Vox","vol":1.0,"pan":0.0,"mute":false,"solo":false}}}"#,
    );
    let mut client_state = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state.contains_key("{T2}")
    }));

    // Track creation locks every field for the owner. Wait for those locks
    // to expire before proposing the client edit.
    std::thread::sleep(Duration::from_millis(3200));
    client.push_local(r#"{"tracks":{"{T2}":{"name":"Lead Vox"}}}"#);

    // The proposal reaches the owner's REAPER via its drain...
    let mut owner_state = serde_json::Map::new();
    let on_owner = wait_until(Duration::from_secs(10), || {
        drain_into(&owner, &mut owner_state);
        owner_state.get("{T2}").map(|t| t["name"] == "Lead Vox").unwrap_or(false)
    });
    assert!(on_owner, "client proposal never surfaced on the owner");

    // ...and is confirmed into the client's replica without echoing a
    // self-apply back to the client's host.
    assert!(wait_until(Duration::from_secs(10), || {
        let _ = drain_into(&client, &mut client_state);
        field(&client.snapshot_json(), "{T2}", "name") == "Lead Vox"
    }));
    assert_eq!(
        client_state["{T2}"]["name"], "Vox",
        "confirmed proposal must not echo back to the proposing client"
    );

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// The owner admits only known fields in the shape capture produces: a
/// malformed chunk part, an unknown field and a new action marker are dropped
/// from a proposal, the rest of it lands.
#[test]
fn owner_drops_malformed_proposal_fields() {
    let project = temp_dir("proj-shape");
    let staging = temp_dir("staging-shape");
    make_project(&project);
    let (owner, client) = establish("shape-test", &project, &staging);

    owner.push_local(r#"{"tracks":{"{T21}":{"present":true,"index":0,"name":"Vox"}}}"#);
    let mut client_state = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state.contains_key("{T21}")
    }));
    std::thread::sleep(Duration::from_millis(3200));
    client.push_local(
        r#"{"tracks":{"{T21}":{"name":"Lead Vox","lock":"LOCK 1\n<FXCHAIN\n>\n","evil":"x"}},
            "project":{"project":{"markers":"M\t1\t0\t0\t0\t0\t!40044\n","title":"Song"}}}"#,
    );
    // The admitted part lands in the owner's doc...
    assert!(wait_until(Duration::from_secs(10), || {
        let snap: Value = serde_json::from_str(&owner.snapshot_json()).unwrap();
        snap["tracks"]["{T21}"]["name"] == "Lead Vox" && snap["project"]["project"]["title"] == "Song"
    }));
    // ...the rest never does.
    let snap: Value = serde_json::from_str(&owner.snapshot_json()).unwrap();
    assert_eq!(snap["tracks"]["{T21}"]["lock"], Value::Null);
    assert_eq!(snap["tracks"]["{T21}"]["evil"], Value::Null);
    assert_eq!(snap["project"]["project"]["markers"], Value::Null);

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn authenticated_client_proposal_propagates() {
    // Proposals are gated on the session token (only token-holders may write
    // the doc); a correctly-joined client must still be able to propose. This
    // exercises the authenticated envelope round-trip end to end.
    let project = temp_dir("proj-authprop");
    let staging = temp_dir("staging-authprop");
    make_project(&project);
    let (owner, client) = establish_pass("authprop-test", &project, &staging, "hunter2");

    owner.push_local(
        r#"{"tracks":{"{T9}":{"present":true,"index":0,"name":"Vox","vol":1.0,"pan":0.0,"mute":false,"solo":false}}}"#,
    );
    let mut client_state = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state.contains_key("{T9}")
    }));

    // Wait for the locks acquired during track creation to expire.
    std::thread::sleep(Duration::from_millis(3200));
    client.push_local(r#"{"tracks":{"{T9}":{"name":"Lead Vox"}}}"#);

    let mut owner_state = serde_json::Map::new();
    let on_owner = wait_until(Duration::from_secs(10), || {
        drain_into(&owner, &mut owner_state);
        owner_state.get("{T9}").map(|t| t["name"] == "Lead Vox").unwrap_or(false)
    });
    assert!(on_owner, "authenticated client proposal never surfaced on the owner");

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// The extension captures (push_local) BEFORE it drains (drain_remote) on every
/// tick, so a client proposal the owner admitted in between lands in the doc
/// while the owner's own edit is still on its way in. The owner's push must
/// not re-baseline that admitted edit away: its REAPER would then never apply
/// it while every other peer (and the doc) has it: a silent split brain.
#[test]
fn admitted_proposal_survives_owner_push_before_drain() {
    let project = temp_dir("proj-pushdrain");
    let staging = temp_dir("staging-pushdrain");
    make_project(&project);
    let (owner, client) = establish("pushdrain-test", &project, &staging);

    owner.push_local(
        r#"{"tracks":{"{T12}":{"present":true,"index":0,"name":"Gtr","vol":1.0,"pan":0.0}}}"#,
    );
    let mut client_state = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state.contains_key("{T12}")
    }));
    // Creating the track locked every field for the owner; wait that out.
    std::thread::sleep(Duration::from_millis(3200));

    // The client renames the track. Wait until the owner's DOC holds the
    // admitted value: deliberately WITHOUT draining the owner, whose REAPER
    // has not ticked yet.
    client.push_local(r#"{"tracks":{"{T12}":{"name":"Lead Gtr"}}}"#);
    assert!(
        wait_until(Duration::from_secs(10), || {
            field(&owner.snapshot_json(), "{T12}", "name") == "Lead Gtr"
        }),
        "the client's proposal never reached the owner's doc"
    );

    // The owner's next tick: capture a local edit to a DIFFERENT field first
    // (the lock on `name` is the client's; `pan` is free)...
    owner.push_local(r#"{"tracks":{"{T12}":{"pan":0.25}}}"#);
    // ...then drain. The admitted rename must be in what the owner applies.
    let mut owner_state = serde_json::Map::new();
    drain_into(&owner, &mut owner_state);
    assert_eq!(
        owner_state.get("{T12}").map(|t| t["name"].clone()),
        Some(serde_json::json!("Lead Gtr")),
        "the owner's own push swallowed the admitted client edit"
    );
    // The owner's own pan edit is re-baselined and must not echo back.
    assert_ne!(
        owner_state.get("{T12}").map(|t| t["pan"].clone()),
        Some(serde_json::json!(0.25)),
        "the owner's own edit echoed back from drain_remote"
    );

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn owner_wins_live_conflict() {
    let project = temp_dir("proj-conflict");
    let staging = temp_dir("staging-conflict");
    make_project(&project);
    let (owner, client) = establish("conflict-test", &project, &staging);

    // Baseline track on both sides.
    owner.push_local(
        r#"{"tracks":{"{T3}":{"present":true,"index":0,"name":"Bass","vol":0.5,"pan":0.0,"mute":false,"solo":false}}}"#,
    );
    let mut client_state = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state.contains_key("{T3}")
    }));

    // Conflict: owner sets vol=0.9, client proposes vol=0.1 right after.
    owner.push_local(r#"{"tracks":{"{T3}":{"vol":0.9}}}"#);
    client.push_local(r#"{"tracks":{"{T3}":{"vol":0.1}}}"#);

    // Collect what each host would apply for long enough to cover the
    // proposal timeout + revert.
    let mut owner_state = serde_json::Map::new();
    let deadline = Instant::now() + Duration::from_secs(8);
    while Instant::now() < deadline {
        drain_into(&owner, &mut owner_state);
        drain_into(&client, &mut client_state);
        std::thread::sleep(Duration::from_millis(100));
    }

    // The owner never applies the losing proposal...
    assert_ne!(
        owner_state.get("{T3}").map(|t| t["vol"].clone()),
        Some(serde_json::json!(0.1)),
        "owner applied a proposal it should have dropped"
    );
    // ...the override is counted so the UI can tell the user...
    let st: Value = serde_json::from_str(&client.status_json()).unwrap();
    assert!(
        st["reverts"].as_u64().unwrap_or(0) >= 1,
        "overridden proposal was not counted: {st}"
    );
    // ...the doc converges to the owner's value on both sides...
    assert_eq!(field(&owner.snapshot_json(), "{T3}", "vol"), 0.9);
    assert_eq!(field(&client.snapshot_json(), "{T3}", "vol"), 0.9);
    // ...and the client's host was told to revert to it.
    assert_eq!(
        client_state["{T3}"]["vol"],
        serde_json::json!(0.9),
        "client host never reverted to the owner's value"
    );

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// Lock lapse: once the owner's edit lock on a field expires (it stopped
/// touching it), a client editing that field becomes the new holder and its
/// proposal is admitted: collaboration hands the field over instead of the
/// owner statically winning forever.
#[test]
fn client_wins_after_owner_lock_lapses() {
    let project = temp_dir("proj-active");
    let staging = temp_dir("staging-active");
    make_project(&project);
    let (owner, client) = establish("active-test", &project, &staging);

    // Baseline, then an owner edit to vol the client receives.
    owner.push_local(
        r#"{"tracks":{"{T7}":{"present":true,"index":0,"name":"Keys","vol":0.5,"pan":0.0,"mute":false,"solo":false}}}"#,
    );
    owner.push_local(r#"{"tracks":{"{T7}":{"vol":0.9}}}"#);
    let mut client_state = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state.get("{T7}").map(|t| t["vol"].clone()) == Some(serde_json::json!(0.9))
    }));

    // Wait for the owner's lock on vol to lapse, as observed by the CLIENT,
    // not by a bare sleep, which a loaded machine can outrun. The sequence has
    // to be *held, then released*: polling only for "not held" is ambiguous,
    // because an empty table is also what the client has before the owner's
    // first lock broadcast ever arrives (and editing then races a lock that is
    // still very much alive).
    let vol_held_by_other = || {
        let locked: Value =
            serde_json::from_str(&client.locked_entities_json()).unwrap_or(Value::Null);
        locked
            .as_array()
            .is_some_and(|a| a.iter().any(|e| e["id"] == "{T7}" && e["field"] == "vol"))
    };
    assert!(
        wait_until(Duration::from_secs(10), vol_held_by_other),
        "the client never saw the owner hold the lock on vol"
    );
    assert!(
        wait_until(Duration::from_secs(10), || !vol_held_by_other()),
        "the owner's lock on vol never lapsed from the client's point of view"
    );
    client.push_local(r#"{"tracks":{"{T7}":{"vol":0.1}}}"#);

    let mut owner_state = serde_json::Map::new();
    let deadline = Instant::now() + Duration::from_secs(6);
    while Instant::now() < deadline {
        drain_into(&owner, &mut owner_state);
        drain_into(&client, &mut client_state);
        std::thread::sleep(Duration::from_millis(100));
    }

    // The owner admitted the client's edit on both sides...
    assert_eq!(field(&owner.snapshot_json(), "{T7}", "vol"), 0.1);
    assert_eq!(field(&client.snapshot_json(), "{T7}", "vol"), 0.1);
    assert_eq!(
        owner_state.get("{T7}").map(|t| t["vol"].clone()),
        Some(serde_json::json!(0.1)),
        "owner never applied the client's later edit"
    );
    // ...and the client was not snapped back.
    let st: Value = serde_json::from_str(&client.status_json()).unwrap();
    assert_eq!(
        st["reverts"].as_u64().unwrap_or(0),
        0,
        "client's later edit was wrongly snapped back: {st}"
    );

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// While a client holds a field's editing lock, an owner edit to the same
/// field must be rejected and reverted to the client's value.
#[test]
fn client_lock_protects_against_owner() {
    let project = temp_dir("proj-cl-lock");
    let staging = temp_dir("staging-cl-lock");
    make_project(&project);
    let (owner, client) = establish("cl-lock-test", &project, &staging);

    // Baseline from the owner; wait past LOCK_HOLD so the baseline's lock on
    // vol lapses and the client can take the field cleanly.
    owner.push_local(
        r#"{"tracks":{"{T5}":{"present":true,"index":0,"name":"Bass","vol":0.5,"pan":0.0,"mute":false,"solo":false}}}"#,
    );
    let mut client_state = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state.contains_key("{T5}")
    }));
    std::thread::sleep(Duration::from_millis(2400));

    // The client edits vol and the owner admits it -> the client now HOLDS vol.
    client.push_local(r#"{"tracks":{"{T5}":{"vol":0.2}}}"#);
    assert!(
        wait_until(Duration::from_secs(10), || {
            field(&owner.snapshot_json(), "{T5}", "vol") == 0.2
        }),
        "owner never admitted the client's edit (so the client never held the lock)"
    );

    // Immediately (well within LOCK_HOLD) the owner tries to grab the same
    // field. The client holds it, so the owner is rejected and snapped back.
    owner.push_local(r#"{"tracks":{"{T5}":{"vol":0.9}}}"#);

    let mut owner_state = serde_json::Map::new();
    let deadline = Instant::now() + Duration::from_secs(5);
    while Instant::now() < deadline {
        drain_into(&owner, &mut owner_state);
        drain_into(&client, &mut client_state);
        std::thread::sleep(Duration::from_millis(100));
    }

    // The client's value stands everywhere; the owner's 0.9 never took.
    assert_eq!(field(&owner.snapshot_json(), "{T5}", "vol"), 0.2);
    assert_eq!(field(&client.snapshot_json(), "{T5}", "vol"), 0.2);
    // The owner's own REAPER was snapped back to the client's value.
    assert_eq!(
        owner_state.get("{T5}").map(|t| t["vol"].clone()),
        Some(serde_json::json!(0.2)),
        "owner's REAPER never snapped back off its rejected edit"
    );
    // The client's edit was not snapped back (it won the field).
    let cst: Value = serde_json::from_str(&client.status_json()).unwrap();
    assert_eq!(
        cst["reverts"].as_u64().unwrap_or(0),
        0,
        "the holding client was wrongly snapped back: {cst}"
    );

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn items_section_propagates_and_client_items_propose() {
    let project = temp_dir("proj-items");
    let staging = temp_dir("staging-items");
    make_project(&project);
    let (owner, client) = establish("items-test", &project, &staging);

    // Owner creates an item (chunk-shaped payload, as the extension sends).
    owner.push_local(
        r#"{"items":{"{I1}":{"present":true,"track":"{T1}","chunk":"<ITEM\nPOSITION 1.0\n>"}}}"#,
    );
    let drained_has = |state: &serde_json::Map<String, Value>, id: &str| {
        state.contains_key(id)
    };
    let mut client_items = serde_json::Map::new();
    let arrived = wait_until(Duration::from_secs(10), || {
        let drained: Value = serde_json::from_str(&client.drain_remote()).unwrap();
        for cs in drained.as_array().unwrap() {
            if let Some(items) = cs.get("items").and_then(|v| v.as_object()) {
                for (id, fields) in items {
                    client_items.insert(id.clone(), fields.clone());
                }
            }
        }
        drained_has(&client_items, "{I1}")
    });
    assert!(arrived, "owner item never reached the client");
    assert_eq!(client_items["{I1}"]["track"], "{T1}");

    // Client proposes an item move after the creation lock expires.
    std::thread::sleep(Duration::from_millis(3200));
    client.push_local(r#"{"items":{"{I1}":{"chunk":"<ITEM\nPOSITION 2.0\n>"}}}"#);
    let on_owner = wait_until(Duration::from_secs(10), || {
        let v: Value = serde_json::from_str(&owner.snapshot_json()).unwrap();
        v["items"]["{I1}"]["chunk"]
            .as_str()
            .is_some_and(|c| c.contains("POSITION 2.0"))
    });
    assert!(on_owner, "client item proposal never admitted by the owner");

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

// The local item-tint lock signal rides on `locked_entities_json`: an item a
// *peer* is editing must show up (attributed to that peer) so the extension can
// grey it, while our OWN held items must never appear (we don't tint our own).
#[test]
fn locked_entities_reports_other_peers_item_holds_not_own() {
    let project = temp_dir("proj-locked-ent");
    let staging = temp_dir("staging-locked-ent");
    make_project(&project);
    let (owner, client) = establish("locked-ent-test", &project, &staging);

    // Owner creates an item; the client receives it.
    owner.push_local(
        r#"{"items":{"{I1}":{"present":true,"track":"{T1}","chunk":"<ITEM\nPOSITION 1.0\n>"}}}"#,
    );
    let mut client_items = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        let drained: Value = serde_json::from_str(&client.drain_remote()).unwrap();
        for cs in drained.as_array().unwrap() {
            if let Some(items) = cs.get("items").and_then(|v| v.as_object()) {
                for (id, fields) in items {
                    client_items.insert(id.clone(), fields.clone());
                }
            }
        }
        client_items.contains_key("{I1}")
    }));

    // Wait for the creation lock to expire. locked_entities_json excludes
    // our own locks, so the owner cannot observe its expiry through that API.
    std::thread::sleep(Duration::from_millis(3200));
    // Nobody is editing now -> neither peer reports another peer's hold.
    assert_eq!(owner.locked_entities_json(), "[]");
    assert_eq!(client.locked_entities_json(), "[]");

    // The client edits the item; the owner admits it, so the client now HOLDS
    // the item's chunk lock: exactly what the extension tints from.
    client.push_local(r#"{"items":{"{I1}":{"chunk":"<ITEM\nPOSITION 2.0\n>"}}}"#);
    assert!(
        wait_until(Duration::from_secs(10), || {
            let v: Value = serde_json::from_str(&owner.snapshot_json()).unwrap();
            v["items"]["{I1}"]["chunk"]
                .as_str()
                .is_some_and(|c| c.contains("POSITION 2.0"))
        }),
        "owner never admitted the client item edit"
    );

    let client_id = client.local_peer_id().to_string();
    let owner_id = owner.local_peer_id().to_string();
    assert!(
        wait_until(Duration::from_secs(3), || {
            let v: Value = serde_json::from_str(&owner.locked_entities_json()).unwrap();
            v.as_array().unwrap().iter().any(|e| {
                e["section"] == "items"
                    && e["id"] == "{I1}"
                    && e["holder"] == serde_json::json!(client_id)
                    && e["color"].as_str().is_some_and(|c| c.len() == 7 && c.starts_with('#'))
                    && e["name"].is_string()
            })
        }),
        "owner never saw the client's item lock: {}",
        owner.locked_entities_json()
    );
    // The owner never lists a field it holds itself (no self-tint).
    let ow: Value = serde_json::from_str(&owner.locked_entities_json()).unwrap();
    assert!(
        ow.as_array()
            .unwrap()
            .iter()
            .all(|e| e["holder"] != serde_json::json!(owner_id)),
        "owner listed a self-held field: {ow}"
    );
    // The holding client must not list its OWN hold either (it doesn't tint it).
    let cl: Value = serde_json::from_str(&client.locked_entities_json()).unwrap();
    assert!(
        cl.as_array().unwrap().iter().all(|e| e["id"] != "{I1}"),
        "client listed its own held item: {cl}"
    );

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn mid_session_media_fetch() {
    let project = temp_dir("proj-fetch");
    let staging = temp_dir("staging-fetch");
    make_project(&project);
    let (owner, client) = establish("fetch-test", &project, &staging);

    let client_dir = {
        let status: Value = serde_json::from_str(&client.status_json()).unwrap();
        PathBuf::from(status["project_path"].as_str().unwrap())
            .parent()
            .unwrap()
            .to_path_buf()
    };

    // New media appears on the owner *after* the initial transfer (recorded /
    // imported mid-session). Multi-chunk to exercise chunked fetch.
    let snare: Vec<u8> = (0..KICK_SIZE).map(|i| (i % 241) as u8).collect();
    fs::write(project.join("Audio/snare.wav"), &snare).unwrap();

    // A file in the host's folder that the session doesn't use is refused.
    assert!(client.fetch_file("Unused/outtake.wav"));
    std::thread::sleep(Duration::from_secs(2));
    client.fetch_file("Unused/outtake.wav");
    std::thread::sleep(Duration::from_secs(1));
    assert!(!client_dir.join("Unused/outtake.wav").exists(), "unused file was served");

    // The owner puts the new file on the timeline: now it is part of the session.
    owner.push_local(
        r#"{"items":{"{SNARE}":{"present":true,"track":"{T1}","chunk":"<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/snare.wav\"\n  >\n>\n"}}}"#,
    );

    // The client notices an item referencing it and fetches; idempotent calls
    // while missing must be safe.
    assert!(client.fetch_file("Audio/snare.wav"));
    let fetched = wait_until(Duration::from_secs(20), || {
        client.fetch_file("Audio/snare.wav");
        client_dir.join("Audio/snare.wav").exists()
    });
    assert!(fetched, "mid-session fetch never completed");
    assert_eq!(
        fs::read(client_dir.join("Audio/snare.wav")).unwrap(),
        snare,
        "fetched file corrupted"
    );

    // And the reverse direction: the client "records" a file, the owner
    // fetches it from the client. Not before the client put it on the
    // timeline, though: a guest's copy serves session files only.
    let vox: Vec<u8> = (0..123_456).map(|i| (i % 13) as u8).collect();
    fs::create_dir_all(client_dir.join("Audio")).unwrap();
    fs::write(client_dir.join("Audio/vox.wav"), &vox).unwrap();
    let leaked = wait_until(Duration::from_secs(3), || {
        owner.fetch_file("Audio/vox.wav");
        project.join("Audio/vox.wav").exists()
    });
    assert!(!leaked, "a guest's file nothing references was served");
    client.push_local(
        r#"{"items":{"{VOX}":{"present":true,"track":"{T1}","chunk":"<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/vox.wav\"\n  >\n>\n"}}}"#,
    );
    let sending = || {
        let status: Value = serde_json::from_str(&client.status_json()).unwrap();
        status["sending"].as_u64().unwrap()
    };
    assert_eq!(sending(), 1, "leaving now would take the take along");
    let fetched_back = wait_until(Duration::from_secs(20), || {
        owner.fetch_file("Audio/vox.wav");
        project.join("Audio/vox.wav").exists()
    });
    assert!(fetched_back, "owner never fetched the client's file");
    assert!(wait_until(Duration::from_secs(5), || sending() == 0), "the host has it by now");
    // Moving an item of the session around sends nothing.
    client.push_local(
        r#"{"items":{"{SNARE}":{"chunk":"<ITEM\n  POSITION 2\n  <SOURCE WAVE\n    FILE \"Audio/snare.wav\"\n  >\n>\n"}}}"#,
    );
    assert_eq!(sending(), 0);
    assert_eq!(fs::read(project.join("Audio/vox.wav")).unwrap(), vox);

    // An item naming a file outside the project never enters the session.
    client.push_local(
        r#"{"items":{"{LEAK}":{"present":true,"track":"{T1}","chunk":"<ITEM\n  <SOURCE WAVE\n    FILE \"/etc/hosts\"\n  >\n>\n"}}}"#,
    );
    std::thread::sleep(Duration::from_secs(2));
    let v: Value = serde_json::from_str(&owner.snapshot_json()).unwrap();
    assert!(v["items"].get("{LEAK}").is_none(), "an out-of-project media path was admitted");

    // Path traversal is refused outright.
    assert!(!client.fetch_file("../escape.wav"));
    assert!(!client.fetch_file("/abs/path.wav"));

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// While a fetch runs, the status counts its bytes; once nothing is left to
/// fetch, the counters are back at zero.
#[test]
fn mid_session_fetch_reports_bytes() {
    let project = temp_dir("proj-fetch-bytes");
    let staging = temp_dir("staging-fetch-bytes");
    make_project(&project);
    let (owner, client) = establish("fetch-bytes-test", &project, &staging);
    let client_dir = {
        let status: Value = serde_json::from_str(&client.status_json()).unwrap();
        PathBuf::from(status["project_path"].as_str().unwrap())
            .parent()
            .unwrap()
            .to_path_buf()
    };
    let counters = || {
        let v: Value = serde_json::from_str(&client.status_json()).unwrap();
        (v["fetch_done"].as_u64().unwrap(), v["fetch_total"].as_u64().unwrap())
    };
    assert_eq!(counters(), (0, 0));

    // Several pieces, so there are moments in between to see.
    let size = 6 * 4 * 1024 * 1024 + 12345;
    let long: Vec<u8> = (0..size).map(|i| (i % 239) as u8).collect();
    fs::write(project.join("Audio/long.wav"), &long).unwrap();
    owner.push_local(
        r#"{"items":{"{LONG}":{"present":true,"track":"{T1}","chunk":"<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/long.wav\"\n  >\n>\n"}}}"#,
    );

    let mut seen = (0, 0);
    let deadline = Instant::now() + Duration::from_secs(30);
    while !client_dir.join("Audio/long.wav").exists() && Instant::now() < deadline {
        client.fetch_file("Audio/long.wav");
        let (done, total) = counters();
        assert!(done <= total, "{done} of {total}");
        if done > 0 {
            seen = (done, total);
        }
        std::thread::sleep(Duration::from_millis(2));
    }
    assert!(client_dir.join("Audio/long.wav").exists(), "fetch never completed");
    assert!(seen.0 > 0, "the status never showed the fetch's bytes");
    assert_eq!(seen.1, size as u64, "the status had the wrong total");
    assert!(wait_until(Duration::from_secs(5), || counters() == (0, 0)), "counters stuck");

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// Progressive join: with enough media outstanding, the client reports `ready`
/// (with `background: true`) once the project file and the small files are on
/// disk, while the media keeps streaming; the flag drops when everything has
/// landed, verified. The extension opens the project at the first `ready`
/// with placeholder items and lets the deferred-item path fill them in.
#[test]
fn progressive_join_reports_ready_before_media() {
    let project = temp_dir("proj-progressive");
    let staging = temp_dir("staging-progressive");
    make_project(&project);
    // Well above PROGRESSIVE_MIN_BYTES (16 MiB), spread over three files (one
    // only a plugin uses), all of it held back behind the project file.
    const BIG: usize = 24 * 1024 * 1024;
    let stems: Vec<(String, Vec<u8>)> = (0..3u8)
        .map(|k| {
            let name = format!("Audio/stem{k}.wav");
            (name, (0..BIG).map(|i| ((i as u64 * (k as u64 + 3)) % 253) as u8).collect())
        })
        .collect();
    for (name, bytes) in &stems {
        fs::write(project.join(name), bytes).unwrap();
    }
    fs::write(
        project.join("Song.rpp"),
        // stem1 is loaded by a plugin (its state names it), not by an item.
        "<REAPER_PROJECT 0.1\n<TRACK\n  <FXCHAIN\n    <VST \"VSTi: Sampler\" s.vst 0\n      L1VzZXJzL21lL1NvbmcvQXVkaW8vc3RlbTEud2F2AA==\n    >\n  >\n  <ITEM\n    POSITION 30\n    <SOURCE WAVE\n      FILE \"Audio/stem0.wav\"\n    >\n  >\n  <ITEM\n    POSITION 10\n    <SOURCE WAVE\n      FILE \"Audio/stem2.wav\"\n    >\n  >\n>\n<NOTES 0 2\n  |notes.txt\n>\n>\n",
    )
    .unwrap();

    let owner = host("progressive-test", project.to_str().unwrap(), "Song.rpp", "")
        .expect("host failed");
    let client = join(staging.to_str().unwrap()).expect("join failed");
    let sid = session_id_of(&owner);
    let discovered = wait_until(Duration::from_secs(20), || {
        interconnect(&owner, &client);
        client.sessions_json().contains(&sid)
    });
    assert!(discovered, "client never saw the session announcement");
    assert!(client.join_session(&sid, ""), "join_session refused");

    // Poll tightly: the early `ready` must show up while media is still missing.
    let mut saw_early = false;
    let mut saw_media_missing = false;
    let mut client_dir: Option<PathBuf> = None;
    let deadline = Instant::now() + Duration::from_secs(60);
    loop {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        assert_ne!(s["state"], "failed", "download failed: {}", s["message"]);
        if s["state"] == "ready" {
            let dir = PathBuf::from(s["project_path"].as_str().unwrap()).parent().unwrap().to_path_buf();
            client_dir.get_or_insert(dir.clone());
            let present: Vec<&str> = stems
                .iter()
                .map(|(n, _)| n.as_str())
                .filter(|n| dir.join(n).exists())
                .collect();
            if s["background"] == true {
                saw_early = true;
                // Ready came with the project file + small files, media pending.
                assert!(dir.join("Song.rpp").exists());
                assert!(dir.join("notes.txt").exists());
                // The last file can land a moment before `background` drops,
                // so only some early report has to come with media missing.
                saw_media_missing |= present.len() < stems.len();
            } else {
                break; // finished
            }
        }
        assert!(Instant::now() < deadline, "download never finished: {}", client.status_json());
        std::thread::sleep(Duration::from_millis(2));
    }
    assert!(saw_early, "never observed ready with background=true");
    assert!(saw_media_missing, "ready+background only ever with all media present");
    let dir = client_dir.unwrap();
    for (name, bytes) in &stems {
        assert_eq!(&fs::read(dir.join(name)).unwrap(), bytes, "{name} corrupted");
    }
    // The media queue is sorted by timeline position (media_order_from_rpp has
    // its own unit test). Which file lands first is not asserted here: pieces
    // of several files are in flight at once, over more than one connection.
    // The final status is the ordinary completed one.
    let s: Value = serde_json::from_str(&client.status_json()).unwrap();
    assert_eq!(s["state"], "ready");
    assert_eq!(s["background"], false);
    assert_eq!(s["files_done"], s["files_total"]);

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// The passphrase pre-check verifies against the owner without joining: a wrong
/// one reports `ok=false`, the right one `ok=true`, both via `status.probe`.
/// This is what lets the app show an inline "wrong password" before any join.
#[test]
fn passphrase_precheck_reports_right_and_wrong() {
    let project = temp_dir("proj-probe");
    let staging = temp_dir("staging-probe");
    make_project(&project);

    let owner = host("probe-test", project.to_str().unwrap(), "Song.rpp", "hunter2")
        .expect("host failed");
    let client = join(staging.to_str().unwrap()).expect("join failed");
    let sid = session_id_of(&owner);
    assert!(wait_until(Duration::from_secs(20), || {
        interconnect(&owner, &client);
        client.sessions_json().contains(&sid)
    }));

    let probe_is = |ok: bool| {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["probe"]["session_id"] == sid && s["probe"]["ok"] == Value::Bool(ok)
    };

    // Wrong passphrase -> ok=false, and the client never transitions (still
    // browsing: no failed/downloading state from a mere pre-check).
    assert!(client.check_passphrase(&sid, "nope"));
    assert!(
        wait_until(Duration::from_secs(12), || probe_is(false)),
        "wrong passphrase wasn't reported false: {}",
        client.status_json()
    );

    // Right passphrase -> ok=true.
    assert!(client.check_passphrase(&sid, "hunter2"));
    assert!(
        wait_until(Duration::from_secs(12), || probe_is(true)),
        "right passphrase wasn't accepted: {}",
        client.status_json()
    );

    // The preview says what a join would still have to write, and whether it
    // fits; nothing is in this session's staging folder yet.
    let s: Value = serde_json::from_str(&client.status_json()).unwrap();
    let preview = &s["probe"]["preview"];
    assert!(preview["bytes"].as_u64().unwrap() > 0, "{preview}");
    assert_eq!(preview["needed"], preview["bytes"], "{preview}");
    assert!(preview["free"].as_u64().unwrap() > 0, "{preview}");
    assert_eq!(preview["enough"], true, "{preview}");

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn passphrase_gates_download() {
    let project = temp_dir("proj-pass");
    let staging_bad = temp_dir("staging-pass-bad");
    let staging_ok = temp_dir("staging-pass-ok");
    make_project(&project);

    let owner = host("pass-test", project.to_str().unwrap(), "Song.rpp", "hunter2")
        .expect("host failed");
    let sid = session_id_of(&owner);

    // Wrong passphrase: the owner refuses to serve the manifest, the download
    // fails rather than handing the project to an unauthorized peer.
    let wrong = join(staging_bad.to_str().unwrap()).expect("join failed");
    assert!(wait_until(Duration::from_secs(20), || {
        interconnect(&owner, &wrong);
        wrong.sessions_json().contains(&sid)
    }));
    // Find this session by id; other hosts may also appear in the LAN lobby.
    let listing: Value = serde_json::from_str(&wrong.sessions_json()).unwrap();
    let ours = listing
        .as_array()
        .unwrap()
        .iter()
        .find(|s| s["session_id"] == sid)
        .expect("our session in the listing");
    assert_eq!(ours["auth"], true);
    // The host's build rides the announce, so the lobby can grey out a
    // session from another PROTO before anyone tries to join it.
    assert_eq!(ours["proto"].as_u64(), Some(reamesh::PROTO as u64));
    assert_eq!(ours["version"], reamesh::VERSION);

    assert!(wrong.join_session(&sid, "wrong"));
    let failed = wait_until(Duration::from_secs(15), || {
        let s: Value = serde_json::from_str(&wrong.status_json()).unwrap();
        s["state"] == "failed"
    });
    assert!(failed, "download with wrong passphrase should fail");
    // The refused peer never joined the session topic, so it must never have
    // appeared in the owner's roster: no ghost "Guest" flashing up on the
    // host while an unauthorized join is being refused.
    assert_eq!(
        owner.connected_peers(),
        0,
        "wrong-passphrase peer reached the session topic"
    );
    let roster: Value = serde_json::from_str(&owner.peers_json()).unwrap();
    assert_eq!(
        roster.as_array().unwrap().len(),
        1,
        "owner roster should hold only the owner itself: {roster}"
    );
    drop(wrong);

    // Right passphrase: downloads normally.
    let good = join(staging_ok.to_str().unwrap()).expect("join failed");
    assert!(wait_until(Duration::from_secs(20), || {
        interconnect(&owner, &good);
        good.sessions_json().contains(&sid)
    }));
    assert!(good.join_session(&sid, "hunter2"));
    let ready = wait_until(Duration::from_secs(30), || {
        let s: Value = serde_json::from_str(&good.status_json()).unwrap();
        assert_ne!(s["state"], "failed", "correct passphrase should not fail");
        s["state"] == "ready"
    });
    assert!(ready, "download with correct passphrase never completed");

    drop(good);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging_bad);
    let _ = fs::remove_dir_all(staging_ok);
}

#[test]
fn track_delete_propagates_as_tombstone() {
    let project = temp_dir("proj-delete");
    let staging = temp_dir("staging-delete");
    make_project(&project);
    let (owner, client) = establish("delete-test", &project, &staging);

    owner.push_local(
        r#"{"tracks":{"{T4}":{"present":true,"index":0,"name":"Gtr","vol":1.0,"pan":0.0,"mute":false,"solo":false}}}"#,
    );
    let mut client_state = serde_json::Map::new();
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state.contains_key("{T4}")
    }));

    owner.push_local(r#"{"tracks":{"{T4}":{"present":false}}}"#);
    assert!(wait_until(Duration::from_secs(10), || {
        drain_into(&client, &mut client_state);
        client_state["{T4}"]["present"] == false
    }));
    // Tombstone, not removal: identity must survive in the doc.
    assert_eq!(field(&client.snapshot_json(), "{T4}", "present"), false);

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// Undoing a deletion changes nothing but `present` in the doc, and whoever has
/// deleted the track and the item along with it needs all of them again.
#[test]
fn a_deletion_taken_back_arrives_with_everything() {
    let project = temp_dir("proj-undelete");
    let staging = temp_dir("staging-undelete");
    make_project(&project);
    let (owner, client) = establish("undelete-test", &project, &staging);

    let all = r#"{"tracks":{"{T5}":{"present":true,"index":0,"name":"Gtr"}},
        "items":{"{I5}":{"present":true,"track":"{T5}","chunk":"<ITEM\nPOSITION 1\n>\n"}}}"#;
    let gone = r#"{"tracks":{"{T5}":{"present":false}},"items":{"{I5}":{"present":false}}}"#;
    // The track and the item as the next changeset with either of them has them.
    let next = |peer: &Reamesh, there: bool| -> Value {
        let mut got = json!({});
        let arrived = wait_until(Duration::from_secs(10), || {
            let list: Value = serde_json::from_str(&peer.drain_remote()).unwrap();
            for cs in list.as_array().unwrap() {
                for (section, id) in [("tracks", "{T5}"), ("items", "{I5}")] {
                    if cs[section][id]["present"] == there {
                        got[section] = cs[section][id].clone();
                    }
                }
            }
            got["tracks"].is_object() && got["items"].is_object()
        });
        assert!(arrived, "nothing about the track and the item: {got}");
        got
    };
    let whole = |got: &Value| {
        assert_eq!(got["tracks"]["name"], "Gtr", "{got}");
        assert_eq!(got["items"]["track"], "{T5}", "{got}");
        assert_eq!(got["items"]["chunk"], "<ITEM\nPOSITION 1\n>\n", "{got}");
    };

    owner.push_local(all);
    whole(&next(&client, true));
    owner.push_local(gone);
    next(&client, false);
    owner.push_local(all);
    whole(&next(&client, true));

    // The host still holds the lock, so the guest's deletion is refused.
    client.push_local(gone);
    whole(&next(&client, true));

    // The other way round, once the lock has lapsed.
    std::thread::sleep(Duration::from_millis(2300));
    client.push_local(gone);
    next(&owner, false);
    client.push_local(all);
    whole(&next(&owner, true));

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn owner_shutdown_ends_session_for_clients() {
    let project = temp_dir("proj-ended");
    let staging = temp_dir("staging-ended");
    make_project(&project);
    let (owner, client) = establish("ended-test", &project, &staging);

    // Stopping the host must reach the client as an explicit session end (the
    // farewell broadcast, or (had that been lost) the owner-gone fallback).
    drop(owner);
    let ended = wait_until(Duration::from_secs(25), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["state"] == "ended"
    });
    assert!(
        ended,
        "client never learned the session ended: {}",
        client.status_json()
    );

    drop(client);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn stopped_host_leaves_the_lobby_at_once() {
    let project = temp_dir("proj-withdraw");
    let staging = temp_dir("staging-withdraw");
    make_project(&project);
    let owner = host("withdraw-test", project.to_str().unwrap(), "Song.rpp", "").expect("host failed");
    let browser = join(staging.to_str().unwrap()).expect("join failed");
    let sid = session_id_of(&owner);
    let seen = wait_until(Duration::from_secs(20), || {
        interconnect(&owner, &browser);
        browser.sessions_json().contains(&sid)
    });
    assert!(seen, "browser never saw the session announcement");

    // The stopping host withdraws its card; waiting out the staleness window
    // (10s) would fail this.
    drop(owner);
    let gone = wait_until(Duration::from_secs(4), || !browser.sessions_json().contains(&sid));
    assert!(gone, "the stopped session stayed in the lobby: {}", browser.sessions_json());

    drop(browser);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn moderation_kick_ends_client_and_allows_rejoin() {
    let project = temp_dir("proj-kick");
    let staging = temp_dir("staging-kick");
    make_project(&project);
    let (owner, client) = establish("kick-test", &project, &staging);
    let sid = session_id_of(&owner);
    let victim = client.local_peer_id().to_string();

    // Nobody but the owner may moderate, and never itself.
    assert!(!client.moderate(owner.local_peer_id(), false));
    assert!(!owner.moderate(owner.local_peer_id(), false));

    assert!(owner.moderate(&victim, false), "owner kick refused");
    let ended = wait_until(Duration::from_secs(10), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["state"] == "ended" && s["end_reason"] == "kicked"
    });
    assert!(ended, "kicked client never ended: {}", client.status_json());
    // Off the host's roster (the kicked peer left the topic on its own).
    let gone = wait_until(Duration::from_secs(6), || {
        let roster: Value = serde_json::from_str(&owner.peers_json()).unwrap();
        owner.connected_peers() == 0 && roster.as_array().unwrap().len() == 1
    });
    assert!(gone, "kicked peer still on the roster: {}", owner.peers_json());
    // A kick is not a ban (the table is process-global, so judge by our peer
    // id rather than expecting it empty): the same device rejoins at once.
    assert!(!reamesh::bans_json().contains(&victim));
    // Only from the host it knows: the session id alone is public.
    assert!(!client.join_session_of(&sid, &victim, ""), "joined someone else's session");
    assert!(client.join_session_of(&sid, owner.local_peer_id(), ""), "rejoin refused");
    let back = wait_until(Duration::from_secs(30), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        assert_ne!(s["state"], "failed", "rejoin failed: {}", s["message"]);
        s["state"] == "ready"
    });
    assert!(back, "kicked client could not rejoin: {}", client.status_json());
    let meshed = wait_until(Duration::from_secs(15), || owner.connected_peers() >= 1);
    assert!(meshed, "rejoined client never reached the session topic");

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// Going back into a session replaces the project file in the temporary copy. One
/// the user changed on their own is kept beside it, one the session knows isn't.
#[test]
fn a_rejoin_keeps_what_only_the_guest_has() {
    let project = temp_dir("proj-own");
    let staging = temp_dir("staging-own");
    make_project(&project);
    let owner = host_linked(&project);
    let (client, sid) = discover(&owner, &staging);
    assert!(client.join_session(&sid, ""), "join_session refused");
    assert!(wait_until(Duration::from_secs(30), || status_of(&client)["state"] == "ready"));
    assert!(wait_until(Duration::from_secs(15), || owner.connected_peers() >= 1));
    let file = PathBuf::from(status_of(&client)["project_path"].as_str().unwrap());
    let rejoin = || {
        assert!(owner.moderate(client.local_peer_id(), false));
        assert!(wait_until(Duration::from_secs(10), || status_of(&client)["state"] == "ended"));
        assert!(client.join_session(&sid, ""), "rejoin refused");
        assert!(wait_until(Duration::from_secs(30), || status_of(&client)["state"] == "ready"));
        assert!(wait_until(Duration::from_secs(15), || owner.connected_peers() >= 1));
    };

    // The copy as the session left it: replaced without a word.
    fs::write(&file, b"<REAPER_PROJECT saved at the end\n>\n").unwrap();
    client.note_local_project();
    rejoin();
    assert!(status_of(&client)["kept_copy"].is_null(), "{}", client.status_json());

    // An edit the host never took: the file is the user's from then on.
    fs::write(&file, b"<REAPER_PROJECT with a take of my own\n>\n").unwrap();
    rejoin();
    let kept = status_of(&client)["kept_copy"].as_str().expect("nothing kept").to_string();
    let dir = file.parent().unwrap();
    assert_eq!(fs::read(dir.join(&kept)).unwrap(), b"<REAPER_PROJECT with a take of my own\n>\n");
    assert_eq!(fs::read(&file).unwrap(), fs::read(project.join("Song.rpp")).unwrap());

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn moderation_ban_refuses_rejoin_until_revoked() {
    let project = temp_dir("proj-ban");
    let staging = temp_dir("staging-ban");
    make_project(&project);
    reamesh::set_profile("Banned Bob", "#123456");
    let (owner, client) = establish("ban-test", &project, &staging);
    let sid = session_id_of(&owner);
    let victim = client.local_peer_id().to_string();
    // A second guest: the ban table must reach every member, not just the
    // banned peer, because every member serves files and shows a roster.
    let staging2 = temp_dir("staging-ban-bystander");
    let bystander = join(staging2.to_str().unwrap()).expect("join failed");
    assert!(wait_until(Duration::from_secs(20), || {
        interconnect(&owner, &bystander);
        interconnect(&client, &bystander);
        bystander.sessions_json().contains(&sid)
    }));
    assert!(bystander.join_session(&sid, ""));
    assert!(wait_until(Duration::from_secs(30), || {
        let s: Value = serde_json::from_str(&bystander.status_json()).unwrap();
        s["state"] == "ready"
    }));
    assert!(wait_until(Duration::from_secs(15), || owner.connected_peers() >= 2));
    // Let the owner learn the client's name so the ban list can show it.
    assert!(wait_until(Duration::from_secs(10), || {
        let o: Value = serde_json::from_str(&owner.peers_json()).unwrap();
        o.as_array().unwrap().iter().any(|p| p["id"] == victim.as_str() && p["name"] == "Banned Bob")
    }));

    assert!(bystander.linked_to(&victim));

    assert!(owner.moderate(&victim, true), "owner ban refused");
    let ended = wait_until(Duration::from_secs(10), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["state"] == "ended" && s["end_reason"] == "banned"
    });
    assert!(ended, "banned client never ended: {}", client.status_json());
    // Off the host's roster and out of its member count; the bystander stays.
    let gone = wait_until(Duration::from_secs(6), || {
        let roster: Value = serde_json::from_str(&owner.peers_json()).unwrap();
        owner.connected_peers() == 1
            && roster.as_array().unwrap().len() == 2
            && !roster.as_array().unwrap().iter().any(|p| p["id"] == victim.as_str())
    });
    assert!(gone, "banned peer still on the roster: {}", owner.peers_json());
    // The owner broadcast the table: the other guest applies it too.
    let learned = wait_until(Duration::from_secs(6), || {
        bystander.banned_peers() == vec![victim.clone()]
    });
    assert!(learned, "bystander never received the ban table: {:?}", bystander.banned_peers());
    assert_eq!(owner.banned_peers(), vec![victim.clone()]);
    // An open connection would go on passing the session's messages along.
    assert!(wait_until(Duration::from_secs(6), || !bystander.linked_to(&victim)), "still connected");

    // The ban table names the device, with the name it had.
    let bans: Value = serde_json::from_str(&reamesh::bans_json()).unwrap();
    let entry = bans
        .as_array()
        .unwrap()
        .iter()
        .find(|b| b["id"] == victim.as_str())
        .expect("banned peer listed");
    assert_eq!(entry["name"], "Banned Bob");
    assert_eq!(entry["color"], "#123456");
    assert!(entry["expires_at"].as_u64().unwrap() > 0);

    // A passphrase pre-check answers "banned", not "wrong password"...
    assert!(client.check_passphrase(&sid, ""));
    let probed = wait_until(Duration::from_secs(10), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["probe"]["ok"] == false && s["probe"]["reason"] == "banned"
    });
    assert!(probed, "probe from a banned peer: {}", client.status_json());
    // ...and a join is refused outright.
    assert!(client.join_session(&sid, ""));
    let refused = wait_until(Duration::from_secs(15), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["state"] == "failed" && s["message"].as_str().unwrap_or("").contains("banned")
    });
    assert!(refused, "banned peer was served: {}", client.status_json());
    assert_eq!(owner.connected_peers(), 1, "banned peer counted as a member");

    // Revoking the ban lets the same device straight back in.
    assert!(reamesh::unban(&victim));
    assert!(!reamesh::unban(&victim), "unban of an unbanned peer reported true");
    assert!(!reamesh::bans_json().contains(&victim));
    let forgotten = wait_until(Duration::from_secs(6), || bystander.banned_peers().is_empty());
    assert!(forgotten, "bystander kept a lifted ban: {:?}", bystander.banned_peers());
    assert!(client.join_session(&sid, ""), "rejoin refused");
    let back = wait_until(Duration::from_secs(30), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["state"] == "ready"
    });
    assert!(back, "unbanned client could not rejoin: {}", client.status_json());
    let meshed = wait_until(Duration::from_secs(15), || owner.connected_peers() >= 2);
    assert!(meshed, "unbanned client never reached the session topic");

    drop(bystander);
    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
    let _ = fs::remove_dir_all(staging2);
}

#[test]
fn client_leave_clears_owner_roster_quickly() {
    let project = temp_dir("proj-leave");
    let staging = temp_dir("staging-leave");
    make_project(&project);
    let (owner, client) = establish("leave-test", &project, &staging);

    // A leaving client unsubscribes before shutdown, so the owner removes it
    // within a few ticks instead of waiting for the presence timeout.
    drop(client);
    let gone = wait_until(Duration::from_secs(4), || {
        let roster: Value = serde_json::from_str(&owner.peers_json()).unwrap();
        owner.connected_peers() == 0 && roster.as_array().unwrap().len() == 1
    });
    assert!(
        gone,
        "client departure not noticed promptly: {}",
        owner.peers_json()
    );

    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn join_against_dead_owner_fails_instead_of_hanging() {
    let project = temp_dir("proj-deadowner");
    let staging = temp_dir("staging-deadowner");
    make_project(&project);

    let owner = host("deadowner-test", project.to_str().unwrap(), "Song.rpp", "")
        .expect("host failed");
    let sid = session_id_of(&owner);
    let client = join(staging.to_str().unwrap()).expect("join failed");
    assert!(wait_until(Duration::from_secs(20), || {
        interconnect(&owner, &client);
        client.sessions_json().contains(&sid)
    }));

    // The owner dies as the join starts (a stopping host withdraws its lobby
    // card, so the join is issued first): the manifest request goes nowhere
    // or the download loses its source. The join must fail or end rather
    // than re-request forever on a dead screen.
    assert!(client.join_session(&sid, ""));
    drop(owner);
    let resolved = wait_until(Duration::from_secs(30), || {
        let s: Value = serde_json::from_str(&client.status_json()).unwrap();
        s["state"] == "failed" || s["state"] == "ended"
    });
    assert!(
        resolved,
        "join against a dead owner never resolved: {}",
        client.status_json()
    );

    drop(client);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn presence_names_propagate() {
    let project = temp_dir("proj-presence");
    let staging = temp_dir("staging-presence");
    make_project(&project);
    // The profile is process-global, so both in-process peers beacon the same
    // name; what this verifies is the wire round trip: each side must learn
    // the *other's* name from its presence messages, not from local state.
    reamesh::set_profile("Tester", "#a1b2c3");
    let (owner, client) = establish("presence-test", &project, &staging);

    let seen = wait_until(Duration::from_secs(10), || {
        let o: Value = serde_json::from_str(&owner.peers_json()).unwrap();
        let c: Value = serde_json::from_str(&client.peers_json()).unwrap();
        let named = |v: &Value| {
            v.as_array().unwrap().iter().any(|p| {
                p["is_self"] == false && p["name"] == "Tester" && p["color"] == "#a1b2c3"
            })
        };
        named(&o) && named(&c)
    });
    assert!(seen, "presence beacons never arrived: {}", owner.peers_json());

    // Shape checks: self first, exactly one owner on each side.
    let o: Value = serde_json::from_str(&owner.peers_json()).unwrap();
    assert_eq!(o[0]["is_self"], true);
    assert_eq!(o[0]["is_owner"], true);
    let c: Value = serde_json::from_str(&client.peers_json()).unwrap();
    assert_eq!(c[0]["is_self"], true);
    assert_eq!(c[0]["is_owner"], false);
    assert!(c.as_array().unwrap().iter().any(|p| p["is_owner"] == true));

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// Wait for the first cursor update `to` receives and return it.
fn next_cursor(to: &Reamesh) -> Option<Value> {
    let mut got = None;
    wait_until(Duration::from_secs(10), || {
        let v: Value = serde_json::from_str(&to.drain_cursors()).unwrap();
        got = v.as_array().unwrap().first().cloned();
        got.is_some()
    });
    got
}

fn cursor_round_trip(pass: &str) {
    let project = temp_dir("proj-cursor");
    let staging = temp_dir("staging-cursor");
    make_project(&project);
    reamesh::set_profile("Tester", "#a1b2c3");
    let (owner, client) = establish_pass("cursor-test", &project, &staging, pass);
    let owner_id = owner.local_peer_id().to_string();
    let client_id = client.local_peer_id().to_string();

    // Out of range values are clamped and an overlong GUID is cut by the sender.
    let long_guid = format!("{{{}}}", "A".repeat(100));
    let sent = serde_json::json!({ "t": 12.5, "g": long_guid, "fy": 1.7, "in": true, "click": true, "down": true });
    // Gossip needs a moment after the mesh forms; resend until one lands.
    let mut c = None;
    for _ in 0..10 {
        assert!(owner.send_cursor(&sent.to_string()));
        c = next_cursor(&client);
        if c.is_some() {
            break;
        }
    }
    let c = c.expect("cursor never arrived");
    assert_eq!(c["by"], serde_json::json!(owner_id));
    assert_eq!(c["t"], 12.5);
    assert_eq!(c["fy"], 1.0);
    assert_eq!(c["in"], true);
    assert_eq!(c["click"], true);
    assert_eq!(c["down"], true);
    assert_eq!(c["g"].as_str().unwrap().chars().count(), 64);
    assert!(c["color"].as_str().unwrap().starts_with('#'));
    assert!(c.get("mac").is_none(), "the MAC is not handed to the extension");

    // And the other way, leaving the arrange.
    assert!(client.send_cursor(r#"{"t":1,"g":"{T1}","fy":0.5,"in":false}"#));
    let o = next_cursor(&owner).expect("client cursor never arrived");
    assert_eq!(o["by"], serde_json::json!(client_id));
    assert_eq!(o["in"], false);
    assert_eq!(o["click"], false);
    assert_eq!(o["down"], false);

    // A drag preview; empty drags and unknown fields are dropped.
    let items: Vec<String> = (0..20).map(|i| format!("{{I{i}}}")).collect();
    let rich = serde_json::json!({
        "t": 3, "g": "{T1}", "fy": 0.5, "in": false,
        "away": { "k": "midi", "g": "{T1}", "i": "{I1}", "l": "x".repeat(100) },
        "drag": { "dt": 1.5, "dtr": -2, "items": items },
    });
    assert!(owner.send_cursor(&rich.to_string()));
    let r = next_cursor(&client).expect("rich cursor never arrived");
    assert!(r.get("away").is_none());
    assert_eq!(r["drag"]["dt"], 1.5);
    assert_eq!(r["drag"]["dtr"], -2);
    assert_eq!(r["drag"]["items"].as_array().unwrap().len(), 16);
    assert!(owner.send_cursor(r#"{"in":true,"drag":{"items":[]}}"#));
    let r = next_cursor(&client).expect("plain cursor never arrived");
    assert!(r["drag"].is_null());
    assert!(r["trim"].is_null());
    assert_eq!(r["k"], "");

    // An item handle preview: each item's new values, at most 8 items; a
    // razor preview: well-formed areas only.
    let trim = serde_json::json!({
        "in": true,
        "trim": {
            "kind": "fade_in",
            "items": (0..12).map(|i| serde_json::json!({ "g": format!("{{I{i}}}"), "fi": 0.75, "ci": 3.0, "x": 1 })).collect::<Vec<_>>(),
        },
        "razor": { "kind": "razor_move", "areas": [[1.0, 2.0, "{T1}"], [3.0, 2.0, "{T1}"], [1.0, 2.0, ""]] },
        "drag": { "dt": 1.0, "items": ["{I1}"], "copy": true },
    });
    assert!(owner.send_cursor(&trim.to_string()));
    let r = next_cursor(&client).expect("trim preview never arrived");
    assert_eq!(r["trim"]["kind"], "fade_in");
    assert_eq!(r["trim"]["items"].as_array().unwrap().len(), 8);
    assert_eq!(r["trim"]["items"][0], serde_json::json!({ "g": "{I0}", "fi": 0.75, "ci": 1.0 }));
    assert_eq!(r["razor"]["areas"], serde_json::json!([[1.0, 2.0, "{T1}"]]));
    assert_eq!(r["drag"]["copy"], true);
    assert!(owner.send_cursor(r#"{"in":true,"trim":{"items":[{"p":1}]},"razor":{"areas":[]}}"#));
    let r = next_cursor(&client).expect("odd trim never arrived");
    assert!(r["trim"].is_null());
    assert!(r["razor"].is_null());

    // The glyph key travels; anything that isn't a short lowercase key is dropped.
    assert!(owner.send_cursor(r#"{"in":true,"k":"trim_l"}"#));
    let r = next_cursor(&client).expect("trim cursor never arrived");
    assert_eq!(r["k"], "trim_l");
    assert!(owner.send_cursor(r#"{"in":true,"k":"Trim<script>"}"#));
    let r = next_cursor(&client).expect("odd cursor never arrived");
    assert_eq!(r["k"], "");

    // Garbage is refused before it reaches the wire.
    assert!(!owner.send_cursor("not json"));

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn live_values_round_trip() {
    let project = temp_dir("proj-live");
    let staging = temp_dir("staging-live");
    make_project(&project);
    let (owner, client) = establish("live-test", &project, &staging);
    let owner_id = owner.local_peer_id().to_string();
    let sent = serde_json::json!({
        "tracks": { "{T1}": { "vol": 0.5, "pan": -3.0, "junk": 1 }, "{T2}": { "end": true }, "{T3}": {} },
        "fx": { "g": "{T1}", "fx": 1, "p": 4, "v": 0.25 },
    });
    let mut got = None;
    for _ in 0..10 {
        assert!(owner.send_live(&sent.to_string()));
        wait_until(Duration::from_secs(3), || {
            let v: Value = serde_json::from_str(&client.drain_live()).unwrap();
            got = v.as_array().unwrap().first().cloned();
            got.is_some()
        });
        if got.is_some() {
            break;
        }
    }
    let l = got.expect("live values never arrived");
    assert_eq!(l["by"], serde_json::json!(owner_id));
    assert_eq!(l["tracks"]["{T1}"]["vol"], 0.5);
    assert_eq!(l["tracks"]["{T1}"]["pan"], -1.0);
    assert!(l["tracks"]["{T1}"].get("junk").is_none());
    assert_eq!(l["tracks"]["{T2}"]["end"], true);
    assert!(l["tracks"].get("{T3}").is_none());
    assert_eq!(l["fx"]["v"], 0.25);
    assert!(l.get("mac").is_none());
    // Nothing usable: not sent at all.
    assert!(!owner.send_live(r#"{"tracks":{"{T1}":{}},"fx":{"g":"","fx":0,"p":0,"v":2}}"#));
    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn cursor_updates_round_trip() {
    cursor_round_trip("");
}

#[test]
fn cursor_updates_round_trip_sealed() {
    cursor_round_trip("hunter2");
}

#[test]
fn presence_selection_and_fx_propagate() {
    let project = temp_dir("proj-presence-detail");
    let staging = temp_dir("staging-presence-detail");
    make_project(&project);
    let (owner, client) = establish("presence-detail-test", &project, &staging);

    // Live presence is process-global, so both in-process peers beacon the
    // same detail; what matters is that each side learns the *other's*
    // selection + FX window from the wire, sanitized, not from local state.
    let fx = serde_json::json!({"track": "{T-1}", "item": "{I-1}", "take": 0, "fx": 2, "float": true});
    reamesh::set_presence(
        &serde_json::json!({
            "sel": ["{I-1}", "{I-2}"], "fx": fx, "focus": "{T-1}", "view": true,
            "rec": { "t0": 4.5, "tracks": ["{T-1}", "", 7], "junk": 1 },
        })
        .to_string(),
    );
    let seen = wait_until(Duration::from_secs(10), || {
        let check = |peer: &Reamesh| {
            let v: Value = serde_json::from_str(&peer.peers_json()).unwrap();
            v.as_array().unwrap().iter().any(|p| {
                p["is_self"] == false
                    && p["sel"] == serde_json::json!(["{I-1}", "{I-2}"])
                    && p["fx"] == fx
                    && p["view"] == true
                    && p["rec"] == serde_json::json!({ "t0": 4.5, "tracks": ["{T-1}"] })
            })
        };
        check(&owner) && check(&client)
    });
    assert!(seen, "selection/fx detail never arrived: {}", owner.peers_json());

    // Clearing the detail clears it on the other side too (a closed FX
    // window must not stay "open" in a follower).
    reamesh::set_presence(&serde_json::json!({ "focus": "{T-1}" }).to_string());
    let cleared = wait_until(Duration::from_secs(10), || {
        let v: Value = serde_json::from_str(&client.peers_json()).unwrap();
        v.as_array().unwrap().iter().any(|p| {
            p["is_self"] == false
                && p["sel"] == serde_json::json!([])
                && p["fx"].is_null()
                && p["view"] == false
                && p["rec"].is_null()
        })
    });
    assert!(cleared, "cleared detail never propagated: {}", client.peers_json());

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn followed_peer_beacons_fast() {
    let project = temp_dir("proj-followfast");
    let staging = temp_dir("staging-followfast");
    make_project(&project);
    let (owner, client) = establish("followfast-test", &project, &staging);

    let self_id = |peer: &Reamesh| -> String {
        let v: Value = serde_json::from_str(&peer.peers_json()).unwrap();
        v[0]["id"].as_str().unwrap().to_string()
    };
    let owner_id = self_id(&owner);
    let client_id = self_id(&client);
    assert!(wait_until(Duration::from_secs(10), || {
        owner.beacon_count(&client_id) > 0 && client.beacon_count(&owner_id) > 0
    }));

    // Nobody follows anybody: ~1 beacon per second each way.
    let count_in = |window: Duration, from: &Reamesh, of: &str| -> u64 {
        let before = from.beacon_count(of);
        std::thread::sleep(window);
        from.beacon_count(of) - before
    };
    let idle = count_in(Duration::from_secs(2), &client, &owner_id);
    assert!((1..=4).contains(&idle), "idle beacon rate off: {idle} in 2s");

    // The client follows the owner. Live presence is process-global, so the
    // owner's own beacon *also* says "follow <owner>", which nobody acts on:
    // following yourself isn't being followed. Only the owner, whose id the
    // client's beacon names, must switch to the fast cadence.
    reamesh::set_presence(&serde_json::json!({ "follow": owner_id }).to_string());
    assert!(wait_until(Duration::from_secs(5), || {
        let o: Value = serde_json::from_str(&owner.peers_json()).unwrap();
        o.as_array().unwrap().iter().any(|p| p["id"] == client_id && p["follow"] == owner_id)
    }));
    let fast = count_in(Duration::from_secs(2), &client, &owner_id);
    let other = count_in(Duration::from_secs(2), &owner, &client_id);
    assert!(fast >= 10, "followed owner did not beacon fast: {fast} in 2s");
    assert!(other <= 4, "the follower sped up too: {other} in 2s");

    // Stop following: once the client's beacon no longer names the owner, the
    // owner drops back to the idle cadence.
    reamesh::set_presence("{}");
    assert!(wait_until(Duration::from_secs(5), || {
        let o: Value = serde_json::from_str(&owner.peers_json()).unwrap();
        o.as_array().unwrap().iter().any(|p| p["id"] == client_id && p["follow"] == "")
    }));
    let slow = count_in(Duration::from_secs(2), &client, &owner_id);
    assert!(slow <= 4, "owner kept the fast cadence after unfollow: {slow} in 2s");

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// An FX chain the size of a big sampler patch: several hundred KiB of base64
/// lines inside one <VST block (pseudo-random symbols: an already-compressed
/// state, so only the base64 overhead comes off on the wire). `seed` makes
/// distinct states.
fn big_fxchain(seed: u64) -> String {
    const ALPHA: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut x = seed | 1;
    let mut out = String::from("<FXCHAIN\n  <VST \"VSTi: Sampler\" sampler.vst3 0 \"\" 0\n");
    for _ in 0..5000 {
        out.push_str("    ");
        for _ in 0..128 {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            out.push(ALPHA[(x >> 58) as usize] as char);
        }
        out.push('\n');
    }
    out.push_str("  >\n>\n");
    out
}

/// A large chunk field (compressed on the wire) syncs both ways: an owner
/// edit reaches the client, a client proposal reaches the owner.
fn big_field_round_trip(tag: &str, pass: &str) {
    let project = temp_dir(&format!("proj-{tag}"));
    let staging = temp_dir(&format!("staging-{tag}"));
    make_project(&project);
    let (owner, client) = establish_pass(&format!("{tag}-test"), &project, &staging, pass);

    let first = big_fxchain(0x1234_5678);
    assert!(first.len() > 600 * 1024);
    let cs = serde_json::json!({"tracks":{"{TB}":{"present":true,"index":0,"name":"Keys","fxchain":first}}});
    owner.push_local(&cs.to_string());
    let mut client_state = serde_json::Map::new();
    assert!(
        wait_until(Duration::from_secs(15), || {
            drain_into(&client, &mut client_state);
            client_state.get("{TB}").is_some_and(|t| t["fxchain"] == first.as_str())
        }),
        "large owner field never reached the client"
    );

    // Creation locked every field for the owner; let that lapse.
    std::thread::sleep(Duration::from_millis(3200));
    let second = big_fxchain(0x8765_4321);
    let cs = serde_json::json!({"tracks":{"{TB}":{"fxchain":second}}});
    client.push_local(&cs.to_string());
    let mut owner_state = serde_json::Map::new();
    assert!(
        wait_until(Duration::from_secs(15), || {
            drain_into(&owner, &mut owner_state);
            owner_state.get("{TB}").is_some_and(|t| t["fxchain"] == second.as_str())
        }),
        "large client proposal never surfaced on the owner"
    );
    assert!(wait_until(Duration::from_secs(10), || {
        let _ = drain_into(&client, &mut client_state);
        field(&client.snapshot_json(), "{TB}", "fxchain") == second.as_str()
    }));

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn large_field_syncs_compressed() {
    big_field_round_trip("bigfield", "");
}

#[test]
fn large_field_syncs_compressed_sealed() {
    big_field_round_trip("bigfield-sealed", "hunter2");
}

// ---------- linked copies ----------

const PROJECT_ID: &str = "0123456789abcdef0123456789abcdef";
const LINK_FILE: &str = ".reamesh-link.json";
const BACKUP_DIR: &str = ".reamesh-backup";

fn blake3_of(path: &Path) -> String {
    blake3::hash(&fs::read(path).unwrap()).to_hex().to_string()
}

fn status_of(peer: &Reamesh) -> Value {
    serde_json::from_str(&peer.status_json()).unwrap()
}

/// Hosts `project` with the lasting project id its meta carries.
fn host_linked(project: &Path) -> Box<Reamesh> {
    let owner = host("linked", project.to_str().unwrap(), "Song.rpp", "").expect("host failed");
    owner.set_session_meta(&format!(r#"{{"v":1,"project":"{PROJECT_ID}"}}"#));
    owner
}

/// A fresh client that sees `owner`'s session. Returns the session id too.
fn discover(owner: &Reamesh, staging: &Path) -> (Box<Reamesh>, String) {
    let client = join(staging.to_str().unwrap()).expect("join failed");
    let sid = session_id_of(owner);
    let found = wait_until(Duration::from_secs(20), || {
        interconnect(owner, &client);
        client.sessions_json().contains(&sid)
    });
    assert!(found, "client never saw the session announcement");
    (client, sid)
}

/// Waits for a join to end one way or the other, and returns the final status.
fn join_outcome(client: &Reamesh) -> Value {
    let mut last = Value::Null;
    let ended = wait_until(Duration::from_secs(40), || {
        last = status_of(client);
        last["state"] == "ready" || last["state"] == "failed"
    });
    assert!(ended, "join never ended: {last}");
    last
}

/// `join_outcome`, plus the step the extension takes for a join into a linked
/// folder once it accepts the download.
fn commit_outcome(client: &Reamesh) -> Value {
    let done = join_outcome(client);
    if done["commit_pending"] != true {
        return done;
    }
    let committed = client.commit_join();
    let done = status_of(client);
    assert_eq!(committed, done["state"] == "ready", "{done}");
    assert_eq!(done["commit_pending"], false, "{done}");
    done
}

/// Everything in a folder, dotfiles included, as (relative path, bytes).
fn snapshot_tree(dir: &Path) -> Vec<(String, Vec<u8>)> {
    let mut out = Vec::new();
    let mut stack = vec![dir.to_path_buf()];
    while let Some(d) = stack.pop() {
        for e in fs::read_dir(&d).unwrap() {
            let e = e.unwrap();
            if e.file_type().unwrap().is_dir() {
                stack.push(e.path());
            } else {
                let rel = e.path().strip_prefix(dir).unwrap().to_string_lossy().replace('\\', "/");
                out.push((rel, fs::read(e.path()).unwrap()));
            }
        }
    }
    out.sort();
    out
}

fn copy_tree(from: &Path, to: &Path) {
    fs::create_dir_all(to).unwrap();
    for (rel, bytes) in snapshot_tree(from) {
        let target = to.join(&rel);
        fs::create_dir_all(target.parent().unwrap()).unwrap();
        fs::write(target, bytes).unwrap();
    }
}

fn session_owner(client: &Reamesh, sid: &str) -> String {
    let sessions: Value = serde_json::from_str(&client.sessions_json()).unwrap();
    sessions
        .as_array()
        .unwrap()
        .iter()
        .find(|s| s["session_id"] == sid)
        .map(|s| s["owner"].as_str().unwrap().to_string())
        .unwrap()
}

/// A real first join into a staging folder and its "save as": the host's project,
/// a folder the guest owns with a copy of it, and the guest's own things next to it.
struct Linked {
    project: PathBuf,
    staging: PathBuf,
    saved: PathBuf,
    owner: Box<Reamesh>,
}

impl Linked {
    fn new(tag: &str) -> Self {
        let project = temp_dir(&format!("linked-proj-{tag}"));
        let staging = temp_dir(&format!("linked-staging-{tag}"));
        make_project(&project);
        let owner = host_linked(&project);
        let (client, sid) = discover(&owner, &staging);
        assert!(client.join_session(&sid, ""), "join_session refused");
        let done = join_outcome(&client);
        assert_eq!(done["state"], "ready", "first join: {done}");
        let dir = PathBuf::from(done["dir"].as_str().unwrap());

        // Every join leaves its link, naming the project, the host and the file.
        let link: Value = serde_json::from_slice(&fs::read(dir.join(LINK_FILE)).unwrap()).unwrap();
        assert_eq!(link["project"], PROJECT_ID);
        assert_eq!(link["owner"], session_owner(&client, &sid));
        assert_eq!(link["project_file"], "Song.rpp");
        assert_eq!(link["name"], "linked");
        assert_eq!(link["hash"], blake3_of(&project.join("Song.rpp")), "the manifest's project hash");
        drop(client);

        let saved = temp_dir(&format!("linked-saved-{tag}")).join("Song");
        copy_tree(&dir, &saved);
        fs::create_dir_all(saved.join("Private")).unwrap();
        fs::write(saved.join("Private/secret.txt"), b"mine").unwrap();
        Linked { project, staging, saved, owner }
    }

    /// The host changes its project and a media file on disk; returns once a
    /// manifest with the change is being served.
    fn host_changes(&self) -> String {
        fs::write(
            self.project.join("Song.rpp"),
            fs::read_to_string(self.project.join("Song.rpp")).unwrap() + "<!-- host edit -->\n",
        )
        .unwrap();
        fs::write(self.project.join("Audio/kick.wav"), b"a new kick").unwrap();
        self.name_plugins();
        self.served_hash(&blake3_of(&self.project.join("Song.rpp")))
    }

    /// The extension names the project's plugins again after every save.
    fn name_plugins(&self) {
        self.owner.set_session_meta(&format!(r#"{{"v":1,"project":"{PROJECT_ID}"}}"#));
    }

    fn served_hash(&self, want: &str) -> String {
        let (probe, sid) = discover(&self.owner, &self.staging);
        let served = wait_until(Duration::from_secs(20), || {
            probe.check_passphrase(&sid, "");
            wait_until(Duration::from_secs(8), || !status_of(&probe)["probe"]["ok"].is_null());
            status_of(&probe)["probe"]["preview"]["project_hash"] == want
        });
        assert!(served, "the new project hash was never served: {}", status_of(&probe)["probe"]);
        want.to_string()
    }

    fn join_dest(&self, overwrite: bool) -> (Box<Reamesh>, Value) {
        let (client, sid) = discover(&self.owner, &self.staging);
        client.set_join_dest(self.saved.to_str().unwrap(), overwrite);
        assert!(client.join_session(&sid, ""), "join_session refused");
        let done = commit_outcome(&client);
        (client, done)
    }

    /// A join into the linked folder up to the point where it waits for its commit.
    fn hold_update(&self) -> (Box<Reamesh>, Value) {
        let (client, sid) = discover(&self.owner, &self.staging);
        client.set_join_dest(self.saved.to_str().unwrap(), false);
        assert!(client.join_session(&sid, ""), "join_session refused");
        let done = join_outcome(&client);
        assert_eq!(done["state"], "ready", "{done}");
        assert_eq!(done["commit_pending"], true, "{done}");
        (client, done)
    }

    /// The folder without the temp files of a download waiting for its commit.
    fn saved_without_temp_files(&self) -> Vec<(String, Vec<u8>)> {
        let mut tree = snapshot_tree(&self.saved);
        tree.retain(|(rel, _)| !rel.contains(".reamesh-part-"));
        tree
    }

    fn backups(&self) -> Vec<PathBuf> {
        match fs::read_dir(self.saved.join(BACKUP_DIR)) {
            Ok(rd) => rd.map(|e| e.unwrap().path()).collect(),
            Err(_) => Vec::new(),
        }
    }

    fn link_hash(&self) -> String {
        let link: Value = serde_json::from_slice(&fs::read(self.saved.join(LINK_FILE)).unwrap()).unwrap();
        link["hash"].as_str().unwrap().to_string()
    }

    fn assert_no_temp_files(&self) {
        for (rel, _) in snapshot_tree(&self.saved) {
            assert!(!rel.contains(".reamesh-part-") && !rel.contains(".reamesh-moving-"), "left behind: {rel}");
        }
    }
}

impl Drop for Linked {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.project);
        let _ = fs::remove_dir_all(&self.staging);
        let _ = fs::remove_dir_all(self.saved.parent().unwrap());
    }
}

const KEEP_FILE: &str = ".reamesh-keep";

impl Linked {
    /// A join naming no folder: what the extension sends after a declined
    /// overwrite (`false`) or for a join without effects, which carries the
    /// dialog's overwrite along but no folder (`true`).
    fn join_plain(&self, overwrite: bool) -> (Box<Reamesh>, Value) {
        let (client, sid) = discover(&self.owner, &self.staging);
        client.set_join_dest("", overwrite);
        assert!(client.join_session(&sid, ""), "join_session refused");
        let done = join_outcome(&client);
        (client, done)
    }

    /// The session's own staging folder, kept. The session goes on: a rejoin from
    /// here is one of the same hosting run.
    fn kept_copy(&self) -> PathBuf {
        let (client, done) = self.join_plain(false);
        assert_eq!(done["state"], "ready", "{done}");
        drop(client);
        let kept = PathBuf::from(done["dir"].as_str().unwrap());
        fs::write(kept.join(KEEP_FILE), b"").unwrap();
        kept
    }

    fn assert_went_past(&self, kept: &Path, done: &Value) -> PathBuf {
        assert_eq!(done["state"], "ready", "{done}");
        assert_eq!(done["commit_pending"], false, "nothing to accept in a staging folder: {done}");
        let dir = PathBuf::from(done["dir"].as_str().unwrap());
        assert_ne!(dir, kept, "the kept folder took the download");
        assert_eq!(dir.parent(), kept.parent(), "beside it");
        assert!(!dir.join(KEEP_FILE).exists());
        let project = PathBuf::from(done["project_path"].as_str().unwrap());
        assert!(project.starts_with(&dir), "{done}");
        assert_eq!(fs::read(&project).unwrap(), fs::read(self.project.join("Song.rpp")).unwrap());
        dir
    }
}

#[test]
fn a_declined_overwrite_goes_past_a_kept_copy_and_keeps_every_byte() {
    let t = Linked::new("kept-declined");
    let kept = t.kept_copy();
    fs::write(kept.join("Song.rpp"), b"<REAPER_PROJECT my own edit\n>\n").unwrap();
    t.host_changes();
    let before = snapshot_tree(&kept);

    let (client, done) = t.join_plain(false);
    let beside = t.assert_went_past(&kept, &done);
    drop(client);
    assert_eq!(snapshot_tree(&kept), before);

    // The next rejoin finds that folder again instead of leaving another.
    let (client, done) = t.join_plain(false);
    assert_eq!(t.assert_went_past(&kept, &done), beside);
    drop(client);
    assert_eq!(snapshot_tree(&kept), before);

    // Until that one is kept too.
    fs::write(beside.join(KEEP_FILE), b"").unwrap();
    let before_beside = snapshot_tree(&beside);
    let (client, done) = t.join_plain(false);
    let third = t.assert_went_past(&kept, &done);
    assert_ne!(third, beside);
    drop(client);
    assert_eq!(snapshot_tree(&kept), before);
    assert_eq!(snapshot_tree(&beside), before_beside);
}

#[test]
fn a_join_without_effects_goes_past_a_kept_copy_and_keeps_every_byte() {
    let t = Linked::new("kept-nofx");
    let kept = t.kept_copy();
    let before = snapshot_tree(&kept);

    // The extension drops the stripped project beside `project_path`.
    let (client, done) = t.join_plain(true);
    t.assert_went_past(&kept, &done);
    drop(client);
    assert_eq!(snapshot_tree(&kept), before);
}

#[test]
fn the_way_back_into_a_kept_copy_goes_through_the_checks_of_a_linked_folder() {
    let t = Linked::new("kept-way-back");
    let kept = t.kept_copy();
    let original = fs::read(kept.join("Song.rpp")).unwrap();
    let way_back = || {
        let (client, sid) = discover(&t.owner, &t.staging);
        client.set_join_dest(kept.to_str().unwrap(), false);
        assert!(client.join_session(&sid, ""), "join_session refused");
        client
    };

    // A local change: refused, for the dialog to ask about.
    fs::write(kept.join("Song.rpp"), b"<REAPER_PROJECT my own edit\n>\n").unwrap();
    let before = snapshot_tree(&kept);
    let client = way_back();
    let done = commit_outcome(&client);
    assert_eq!(done["state"], "failed", "{done}");
    assert!(done["message"].as_str().unwrap().contains("your copy of the project has changed"), "{done}");
    drop(client);
    assert_eq!(snapshot_tree(&kept), before);

    // No change, and the host moved on: held back until accepted.
    fs::write(kept.join("Song.rpp"), &original).unwrap();
    let before = snapshot_tree(&kept);
    t.host_changes();
    let client = way_back();
    let done = join_outcome(&client);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(done["commit_pending"], true, "{done}");
    drop(client);
    let mut after = snapshot_tree(&kept);
    after.retain(|(rel, _)| !rel.contains(".reamesh-part-"));
    assert_eq!(after, before, "leaving before the commit changes nothing");

    // Accepted: the folder takes the update, and what it replaced is kept.
    let client = way_back();
    let done = commit_outcome(&client);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(PathBuf::from(done["dir"].as_str().unwrap()), kept);
    drop(client);
    assert_eq!(fs::read(kept.join("Song.rpp")).unwrap(), fs::read(t.project.join("Song.rpp")).unwrap());
    assert!(kept.join(KEEP_FILE).exists());
    let backups: Vec<_> = fs::read_dir(kept.join(BACKUP_DIR)).unwrap().map(|e| e.unwrap().path()).collect();
    assert_eq!(backups.len(), 1);
    assert_eq!(fs::read(backups[0].join("Song.rpp")).unwrap(), original);
}

#[test]
fn a_kept_copy_without_a_link_is_never_written_to() {
    let t = Linked::new("kept-no-link");
    let kept = t.kept_copy();
    fs::remove_file(kept.join(LINK_FILE)).unwrap();
    t.host_changes();
    let before = snapshot_tree(&kept);

    // What the extension sends for it.
    let (client, done) = t.join_plain(false);
    t.assert_went_past(&kept, &done);
    drop(client);
    assert_eq!(snapshot_tree(&kept), before);

    // And named as a folder after all, it isn't one the core can check.
    let (client, sid) = discover(&t.owner, &t.staging);
    client.set_join_dest(kept.to_str().unwrap(), false);
    assert!(client.join_session(&sid, ""), "join_session refused");
    let done = commit_outcome(&client);
    assert_eq!(done["state"], "failed", "{done}");
    assert!(done["message"].as_str().unwrap().contains("linked folder holds something else"), "{done}");
    drop(client);
    assert_eq!(snapshot_tree(&kept), before);
}

#[test]
fn an_update_lands_in_the_linked_folder() {
    let t = Linked::new("update");
    let old_kick = fs::read(t.saved.join("Audio/kick.wav")).unwrap();
    let mine = fs::read(t.saved.join("Private/secret.txt")).unwrap();
    let new_hash = t.host_changes();

    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(PathBuf::from(done["project_path"].as_str().unwrap()), t.saved.join("Song.rpp"));
    assert_eq!(blake3_of(&t.saved.join("Song.rpp")), new_hash);
    assert_eq!(fs::read(t.saved.join("Audio/kick.wav")).unwrap(), b"a new kick");
    assert_eq!(t.link_hash(), new_hash, "the link moved on with the project file");

    // Whatever got replaced is kept. The user's own things stay put.
    let backups = t.backups();
    assert_eq!(backups.len(), 1, "one backup folder");
    assert_eq!(fs::read(backups[0].join("Audio/kick.wav")).unwrap(), old_kick);
    assert!(backups[0].join("Song.rpp").exists(), "a plain update keeps the project file too");
    assert_eq!(fs::read(t.saved.join("Private/secret.txt")).unwrap(), mine);
    t.assert_no_temp_files();

    // The session has ended and the copy on disk holds its last state: that is
    // the base from now on.
    fs::write(t.saved.join("Song.rpp"), b"<REAPER_PROJECT session end\n>\n").unwrap();
    client.note_local_project();
    assert_eq!(t.link_hash(), blake3_of(&t.saved.join("Song.rpp")));
    drop(client);

    // Host and copy agree on the media: nothing is replaced but the project file.
    // A host can come back with less than this copy holds, so the session's last
    // state is kept.
    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(blake3_of(&t.saved.join("Song.rpp")), new_hash);
    let backups = t.backups();
    assert_eq!(backups.len(), 2, "one new backup");
    assert!(
        backups.iter().any(|b| {
            fs::read(b.join("Song.rpp")).is_ok_and(|bytes| bytes == b"<REAPER_PROJECT session end\n>\n")
                && !b.join("Audio").exists()
        }),
        "the session's last state is in a backup of its own"
    );
    drop(client);

    // Same state on both sides: nothing at all happens.
    let before = snapshot_tree(&t.saved);
    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(snapshot_tree(&t.saved), before);
    drop(client);
}

#[test]
fn a_changed_copy_is_refused_and_keeps_every_byte() {
    let t = Linked::new("refused");
    t.host_changes();
    fs::write(t.saved.join("Song.rpp"), b"<REAPER_PROJECT my own edit\n>\n").unwrap();
    let before = snapshot_tree(&t.saved);

    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "failed", "{done}");
    assert!(done["message"].as_str().unwrap().contains("your copy of the project has changed"), "{done}");
    drop(client);
    assert_eq!(snapshot_tree(&t.saved), before, "nothing was written");

    // A project file that isn't there matches nothing either.
    fs::rename(t.saved.join("Song.rpp"), t.saved.join("Elsewhere.rpp")).unwrap();
    let before = snapshot_tree(&t.saved);
    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "failed", "{done}");
    drop(client);
    assert_eq!(snapshot_tree(&t.saved), before, "nothing was written");
}

#[test]
fn overwriting_keeps_everything_it_replaces() {
    let t = Linked::new("overwrite");
    let old_kick = fs::read(t.saved.join("Audio/kick.wav")).unwrap();
    let new_hash = t.host_changes();
    let mine = b"<REAPER_PROJECT my own edit\n>\n";
    fs::write(t.saved.join("Song.rpp"), mine).unwrap();
    fs::write(t.saved.join("notes.txt"), b"my notes").unwrap();
    fs::write(t.saved.join("no-longer-listed.wav"), b"stays").unwrap();

    let (client, done) = t.join_dest(true);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(blake3_of(&t.saved.join("Song.rpp")), new_hash);
    assert_eq!(fs::read(t.saved.join("Audio/kick.wav")).unwrap(), b"a new kick");
    assert_eq!(fs::read(t.saved.join("notes.txt")).unwrap(), b"", "the host's (empty) notes");
    assert_eq!(t.link_hash(), new_hash);

    let backups = t.backups();
    assert_eq!(backups.len(), 1);
    assert_eq!(fs::read(backups[0].join("Song.rpp")).unwrap(), mine);
    assert_eq!(fs::read(backups[0].join("Audio/kick.wav")).unwrap(), old_kick);
    assert_eq!(fs::read(backups[0].join("notes.txt")).unwrap(), b"my notes");
    assert_eq!(fs::read(t.saved.join("no-longer-listed.wav")).unwrap(), b"stays", "nothing is deleted");
    t.assert_no_temp_files();
    drop(client);
}

#[test]
fn a_folder_that_is_not_this_copy_is_refused() {
    let t = Linked::new("foreign");
    let link: Value = serde_json::from_slice(&fs::read(t.saved.join(LINK_FILE)).unwrap()).unwrap();

    // Another host's copy of a project with the very same id, and another project
    // of this host: anyone can copy an id, nobody can take a peer id.
    for (key, value) in [("owner", "12D3KooWSomeoneElse"), ("project", "ffffffffffffffffffffffffffffffff")] {
        let mut other = link.clone();
        other[key] = Value::from(value);
        fs::write(t.saved.join(LINK_FILE), other.to_string()).unwrap();
        let before = snapshot_tree(&t.saved);
        for overwrite in [false, true] {
            let (client, done) = t.join_dest(overwrite);
            assert_eq!(done["state"], "failed", "{key}: {done}");
            assert!(done["message"].as_str().unwrap().contains("holds something else"), "{done}");
            drop(client);
            assert_eq!(snapshot_tree(&t.saved), before, "{key}: nothing was written");
        }
    }

    // No link at all.
    fs::remove_file(t.saved.join(LINK_FILE)).unwrap();
    let before = snapshot_tree(&t.saved);
    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "failed", "{done}");
    assert!(done["message"].as_str().unwrap().contains("holds something else"), "{done}");
    drop(client);
    assert_eq!(snapshot_tree(&t.saved), before);

    // No folder at all (an unplugged drive): it isn't made up on the spot.
    let gone = t.saved.parent().unwrap().join("gone");
    let (client, sid) = discover(&t.owner, &t.staging);
    client.set_join_dest(gone.to_str().unwrap(), false);
    assert!(client.join_session(&sid, ""));
    let done = join_outcome(&client);
    assert_eq!(done["state"], "failed", "{done}");
    assert!(done["message"].as_str().unwrap().contains("linked folder not found"), "{done}");
    assert!(!gone.exists(), "a user's folder is never recreated");
    drop(client);

    // Without a dest the join is the plain one, into the staging root.
    let (client, sid) = discover(&t.owner, &t.staging);
    client.set_join_dest(gone.to_str().unwrap(), false);
    client.set_join_dest("", false);
    assert!(client.join_session(&sid, ""));
    let done = join_outcome(&client);
    assert_eq!(done["state"], "ready", "{done}");
    assert!(PathBuf::from(done["dir"].as_str().unwrap()).starts_with(&t.staging));
    drop(client);
}

/// Windows won't move a file another program holds without delete sharing, which
/// is how REAPER holds the media of the project it has open.
#[cfg(windows)]
#[test]
fn a_file_in_use_fails_the_join_with_every_old_file_in_place() {
    use std::os::windows::fs::OpenOptionsExt;
    let t = Linked::new("busy");
    t.host_changes();
    let before = snapshot_tree(&t.saved);
    let held = fs::OpenOptions::new().read(true).share_mode(1).open(t.saved.join("Audio/kick.wav")).unwrap();

    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "failed", "{done}");
    let message = done["message"].as_str().unwrap();
    assert!(message.contains("a file of your copy is in use") && message.contains("kick.wav"), "{done}");
    drop(client);
    drop(held);
    assert_eq!(snapshot_tree(&t.saved), before, "nothing moved");

    // Free again, the same join goes through.
    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(fs::read(t.saved.join("Audio/kick.wav")).unwrap(), b"a new kick");
    drop(client);
}

/// The extension gets to read the new project (its plugins) and to look for
/// unsaved edits before anything in the folder changes.
#[test]
fn a_finished_update_changes_nothing_until_it_is_committed() {
    let t = Linked::new("held");
    let old_hash = t.link_hash();
    let before = snapshot_tree(&t.saved);
    let new_hash = t.host_changes();

    let (client, done) = t.hold_update();
    assert_eq!(PathBuf::from(done["project_path"].as_str().unwrap()), t.saved.join("Song.rpp"));
    let verify = PathBuf::from(done["verify_path"].as_str().unwrap());
    assert_ne!(verify, t.saved.join("Song.rpp"));
    assert_eq!(blake3_of(&verify), new_hash, "what gets checked is the new project");
    assert_eq!(t.saved_without_temp_files(), before);
    assert_eq!(t.link_hash(), old_hash);

    assert!(client.commit_join());
    let done = status_of(&client);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(done["commit_pending"], false, "{done}");
    assert!(done["verify_path"].is_null(), "{done}");
    assert_eq!(blake3_of(&t.saved.join("Song.rpp")), new_hash);
    assert_eq!(fs::read(t.saved.join("Audio/kick.wav")).unwrap(), b"a new kick");
    assert_eq!(t.link_hash(), new_hash);
    t.assert_no_temp_files();
    assert!(!client.commit_join(), "nothing left to commit");
    drop(client);
}

/// Saying no to the plugin warning is leaving at this point.
#[test]
fn leaving_before_the_commit_leaves_the_copy_as_it_was() {
    let t = Linked::new("held-leave");
    let before = snapshot_tree(&t.saved);
    t.host_changes();
    let (client, _) = t.hold_update();
    drop(client);
    assert_eq!(snapshot_tree(&t.saved), before, "the old project stays whole, its link too");
}

#[test]
fn a_save_before_the_commit_stops_the_update() {
    let t = Linked::new("held-save");
    t.host_changes();
    let (client, _) = t.hold_update();
    fs::write(t.saved.join("Song.rpp"), b"saved in REAPER meanwhile").unwrap();
    let before = t.saved_without_temp_files();

    assert!(!client.commit_join());
    let done = status_of(&client);
    assert_eq!(done["state"], "failed", "{done}");
    assert!(done["message"].as_str().unwrap().contains("your copy of the project has changed"), "{done}");
    assert_eq!(done["commit_pending"], false, "{done}");
    assert_eq!(snapshot_tree(&t.saved), before, "nothing replaced, no temp files left");
    assert!(t.backups().is_empty());
    drop(client);
}

#[test]
fn an_update_that_breaks_off_leaves_the_copy_as_it_was() {
    let t = Linked::new("interrupted");
    let f = fs::File::create(t.project.join("Audio/kick.wav")).unwrap();
    f.set_len(512 << 20).unwrap();
    drop(f);
    fs::write(
        t.project.join("Song.rpp"),
        fs::read_to_string(t.project.join("Song.rpp")).unwrap() + "<!-- big -->\n",
    )
    .unwrap();
    t.served_hash(&blake3_of(&t.project.join("Song.rpp")));
    let before = snapshot_tree(&t.saved);

    let (client, sid) = discover(&t.owner, &t.staging);
    client.set_join_dest(t.saved.to_str().unwrap(), false);
    assert!(client.join_session(&sid, ""));
    let started = wait_until(Duration::from_secs(20), || {
        let s = status_of(&client);
        s["state"] == "downloading" && s["done_bytes"].as_u64().unwrap_or(0) > 0
    });
    assert!(started, "never started: {}", status_of(&client));
    assert_ne!(status_of(&client)["state"], "ready");
    drop(client);
    assert_eq!(snapshot_tree(&t.saved), before, "the old project stays whole, its link too");
}

#[test]
fn a_linked_folder_serves_the_session_and_nothing_else_of_the_users() {
    let t = Linked::new("serving");
    let (client, done) = t.join_dest(false);
    assert_eq!(done["state"], "ready", "{done}");
    assert!(wait_until(Duration::from_secs(15), || t.owner.connected_peers() >= 1), "no mesh");
    // The owner only asks peers whose beacon it has verified.
    std::thread::sleep(Duration::from_secs(2));

    let tries = |path: &str| {
        let target = t.project.join(path);
        wait_until(Duration::from_secs(4), || {
            t.owner.fetch_file(path);
            target.exists()
        })
    };

    // A session member naming a file in a live item doesn't open it up, not even
    // once the user touches that item: only what the user brought in does.
    t.owner.push_local(
        r#"{"items":{"{SNOOP}":{"present":true,"track":"{T1}","chunk":"<ITEM\n  <SOURCE WAVE\n    FILE \"Private/secret.txt\"\n  >\n>\n"}}}"#,
    );
    std::thread::sleep(Duration::from_secs(1));
    let _ = client.drain_remote();
    assert!(!tries("Private/secret.txt"), "a file of the user's was served for an item naming it");
    std::thread::sleep(Duration::from_secs(3));
    client.push_local(
        r#"{"items":{"{SNOOP}":{"present":true,"track":"{T1}","chunk":"<ITEM\n  POSITION 1\n  <SOURCE WAVE\n    FILE \"Private/secret.txt\"\n  >\n>\n"}}}"#,
    );
    assert!(!tries("Private/secret.txt"), "touching an item opened up what it names");

    // What the guest itself puts on the timeline is served, like from any copy.
    let vox: Vec<u8> = (0..123_456).map(|i| (i % 13) as u8).collect();
    fs::write(t.saved.join("Audio/vox.wav"), &vox).unwrap();
    assert!(!tries("Audio/vox.wav"), "not before it is on the timeline");
    client.push_local(
        r#"{"items":{"{VOX}":{"present":true,"track":"{T1}","chunk":"<ITEM\n  <SOURCE WAVE\n    FILE \"Audio/vox.wav\"\n  >\n>\n"}}}"#,
    );
    let fetched = wait_until(Duration::from_secs(20), || {
        t.owner.fetch_file("Audio/vox.wav");
        t.project.join("Audio/vox.wav").exists()
    });
    assert!(fetched, "the owner never got the guest's recording");
    assert_eq!(fs::read(t.project.join("Audio/vox.wav")).unwrap(), vox);
    drop(client);
}

/// The same way into a linked folder through an invite link, which reaches
/// `start_join` only once the host's announce has come in.
#[test]
fn an_invite_link_goes_into_the_linked_folder() {
    let t = Linked::new("ticket");
    let new_hash = t.host_changes();
    let mut ticket = String::new();
    assert!(wait_until(Duration::from_secs(10), || {
        ticket = t.owner.session_ticket();
        !ticket.is_empty()
    }));
    let client = join(t.staging.to_str().unwrap()).expect("join failed");
    client.set_join_dest(t.saved.to_str().unwrap(), false);
    assert!(client.join_ticket(&ticket, ""));
    let done = commit_outcome(&client);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(PathBuf::from(done["dir"].as_str().unwrap()), t.saved);
    assert_eq!(blake3_of(&t.saved.join("Song.rpp")), new_hash);
    drop(client);
}

/// A join that comes in while the host's first hashing pass runs waits for it,
/// instead of replacing (and backing up) every file it can't compare yet.
#[test]
fn a_join_into_a_linked_folder_waits_for_the_hosts_hashes() {
    let project = temp_dir("linked-hashing");
    let staging = temp_dir("linked-hashing-staging");
    let saved = temp_dir("linked-hashing-saved");
    make_project(&project);
    let big = |dir: &Path| {
        let f = fs::File::create(dir.join("Audio/big.wav")).unwrap();
        f.set_len(512 << 20).unwrap();
    };
    big(&project);
    fs::write(
        project.join("Song.rpp"),
        fs::read_to_string(project.join("Song.rpp")).unwrap() + "<!-- Audio/big.wav -->\n",
    )
    .unwrap();
    fs::create_dir_all(saved.join("Audio")).unwrap();
    big(&saved);
    fs::copy(project.join("Song.rpp"), saved.join("Song.rpp")).unwrap();
    fs::copy(project.join("Audio/kick.wav"), saved.join("Audio/kick.wav")).unwrap();

    let owner = host_linked(&project);
    let (client, sid) = discover(&owner, &staging);
    let link = serde_json::json!({
        "project": PROJECT_ID,
        "owner": session_owner(&client, &sid),
        "project_file": "Song.rpp",
        "name": "linked",
        "hash": blake3_of(&saved.join("Song.rpp")),
    });
    fs::write(saved.join(LINK_FILE), link.to_string()).unwrap();
    client.set_join_dest(saved.to_str().unwrap(), false);
    assert!(client.join_session(&sid, ""));
    let done = commit_outcome(&client);
    assert_eq!(done["state"], "ready", "{done}");
    assert!(!saved.join(BACKUP_DIR).exists(), "the same files were replaced anyway");
    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
    let _ = fs::remove_dir_all(saved);
}

/// `Song.rpp` as the host saves it: with a note of its own, `len` characters long.
fn save_project(dir: &Path, note: char, len: usize) -> Vec<u8> {
    let path = dir.join("Song.rpp");
    let text = fs::read_to_string(&path).unwrap();
    let kept = text.split("<!-- ").next().unwrap();
    let saved = format!("{kept}<!-- {} -->\n", note.to_string().repeat(len));
    fs::write(&path, &saved).unwrap();
    saved.into_bytes()
}

/// Host a project whose list is done, save it and join in the same moment.
/// `at_once` = the host answers with the list it has, as those before 1.5 do.
fn join_right_after_a_save(tag: &str, note: char, len: usize, at_once: bool, also: impl Fn(&Path)) {
    let project = temp_dir(&format!("saved-{tag}"));
    let staging = temp_dir(&format!("saved-{tag}-staging"));
    make_project(&project);
    save_project(&project, 'a', 40);
    let owner = host("saved", project.to_str().unwrap(), "Song.rpp", "").expect("host failed");
    if at_once {
        owner.answer_at_once();
    }
    let (client, sid) = discover(&owner, &staging);
    std::thread::sleep(Duration::from_millis(1500)); // the first look at the folder is through
    let saved = save_project(&project, note, len);
    also(&project);
    let asked = Instant::now();
    assert!(client.join_session(&sid, ""));
    let done = join_outcome(&client);
    assert_eq!(done["state"], "ready", "{done}");
    let took = asked.elapsed();
    let got = PathBuf::from(done["project_path"].as_str().unwrap());
    assert_eq!(fs::read(&got).unwrap(), saved, "not the project as saved");
    assert_eq!(
        blake3_of(&got.parent().unwrap().join("Audio/kick.wav")),
        blake3_of(&project.join("Audio/kick.wav")),
    );
    assert!(took < Duration::from_secs(if at_once { 12 } else { 4 }), "took {took:?}");
    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn a_join_right_after_a_save_of_the_same_length() {
    join_right_after_a_save("same", 'b', 40, false, |_| {});
}

#[test]
fn a_join_right_after_a_save_of_another_length() {
    join_right_after_a_save("longer", 'b', 90, false, |_| {});
}

#[test]
fn a_join_right_after_a_save_on_an_older_host_of_the_same_length() {
    join_right_after_a_save("old-same", 'b', 40, true, |_| {});
}

/// The media was rendered anew as well, and the project uses one more file.
#[test]
fn a_join_right_after_a_save_on_an_older_host_of_another_length() {
    join_right_after_a_save("old-longer", 'b', 90, true, |dir| {
        fs::write(dir.join("Audio/kick.wav"), vec![7u8; KICK_SIZE / 2]).unwrap();
    });
}

/// The list and the plugins the host names belong to the same save.
#[test]
fn a_join_right_after_a_save_waits_for_its_plugin_list() {
    let project = temp_dir("saved-named");
    let staging = temp_dir("saved-named-staging");
    make_project(&project);
    let owner = host("saved", project.to_str().unwrap(), "Song.rpp", "").expect("host failed");
    owner.set_session_meta("before");
    let (client, sid) = discover(&owner, &staging);
    std::thread::sleep(Duration::from_millis(1500));
    save_project(&project, 'b', 90);
    assert!(client.join_session(&sid, ""));
    std::thread::sleep(Duration::from_millis(1200));
    assert_ne!(status_of(&client)["state"], "ready", "answered with the plugins of the last save");
    owner.set_session_meta("after");
    let done = join_outcome(&client);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(client.session_meta_json(), "after");
    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// A linked folder too gets the project as saved, and its link says so.
#[test]
fn a_join_into_a_linked_folder_right_after_a_save_on_an_older_host() {
    let project = temp_dir("saved-linked");
    let staging = temp_dir("saved-linked-staging");
    let copy = temp_dir("saved-linked-copy");
    make_project(&project);
    fs::create_dir_all(copy.join("Audio")).unwrap();
    fs::copy(project.join("Song.rpp"), copy.join("Song.rpp")).unwrap();
    fs::copy(project.join("Audio/kick.wav"), copy.join("Audio/kick.wav")).unwrap();
    let agreed = blake3_of(&copy.join("Song.rpp"));
    save_project(&project, 'a', 40);

    let owner = host_linked(&project);
    owner.answer_at_once();
    let (client, sid) = discover(&owner, &staging);
    let link = serde_json::json!({
        "project": PROJECT_ID,
        "owner": session_owner(&client, &sid),
        "project_file": "Song.rpp",
        "name": "linked",
        "hash": agreed,
    });
    fs::write(copy.join(LINK_FILE), link.to_string()).unwrap();
    std::thread::sleep(Duration::from_millis(1500));
    let saved = save_project(&project, 'b', 40);
    client.set_join_dest(copy.to_str().unwrap(), false);
    assert!(client.join_session(&sid, ""));
    let done = commit_outcome(&client);
    assert_eq!(done["state"], "ready", "{done}");
    assert_eq!(fs::read(copy.join("Song.rpp")).unwrap(), saved);
    let link: Value = serde_json::from_str(&fs::read_to_string(copy.join(LINK_FILE)).unwrap()).unwrap();
    assert_eq!(link["hash"], blake3_of(&copy.join("Song.rpp")));
    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
    let _ = fs::remove_dir_all(copy);
}

// ---------- chat and notes ----------

fn chat_of(p: &Reamesh) -> Value {
    serde_json::from_str(&p.chat_json()).unwrap()
}

fn notes_of(p: &Reamesh) -> Value {
    serde_json::from_str(&p.notes_poll(0)).unwrap()
}

/// The messages somebody sees, as `[text]`.
fn heard(p: &Reamesh) -> Vec<String> {
    chat_of(p)["items"]
        .as_array()
        .into_iter()
        .flatten()
        .map(|m| m["text"].as_str().unwrap().to_string())
        .collect()
}

fn talk_id(n: u32) -> String {
    format!("{n:032x}")
}

fn say(p: &Reamesh, n: u32, text: &str) -> bool {
    p.talk_cmd(&serde_json::json!({ "op": "say", "id": talk_id(n), "text": text }).to_string())
}

fn add_note(p: &Reamesh, n: u32, text: &str) -> bool {
    let place = serde_json::json!({ "t": 1.5, "q": 3 });
    p.talk_cmd(&serde_json::json!({ "op": "add", "id": talk_id(n), "text": text, "place": place }).to_string())
}

/// Until the chat takes messages on both sides.
fn wait_for_talk(owner: &Reamesh, client: &Reamesh) {
    let live = wait_until(Duration::from_secs(15), || {
        chat_of(client)["live"] == true
            && notes_of(client)["complete"] == true
            && owner.peers_json().contains(client.local_peer_id())
    });
    assert!(live, "chat never got ready: {}", client.chat_json());
}

/// Until both have the same messages and notes and nothing is on its way.
fn wait_for_same(owner: &Reamesh, client: &Reamesh, messages: usize, notes: usize) {
    // Asks for the notes like the extension: with the revision it has.
    let poll = |p: &Reamesh, kept: &mut Value| {
        let new = p.notes_poll(kept["rev"].as_u64().unwrap_or(0));
        if !new.is_empty() {
            *kept = serde_json::from_str(&new).unwrap();
        }
    };
    let (mut on, mut cn) = (Value::Null, Value::Null);
    let same = wait_until(Duration::from_secs(20), || {
        let (o, c) = (chat_of(owner), chat_of(client));
        poll(owner, &mut on);
        poll(client, &mut cn);
        c["pending"] == serde_json::json!([])
            && o["items"] == c["items"]
            && on["store"] == cn["store"]
            && c["items"].as_array().unwrap().len() == messages
            && cn["notes"].as_array().unwrap().len() == notes
    });
    assert!(
        same,
        "never the same: {} {} / {} {}",
        owner.chat_json(),
        owner.notes_poll(0),
        client.chat_json(),
        client.notes_poll(0)
    );
}

fn talk_round_trip(pass: &str) {
    let project = temp_dir("proj-talk");
    let staging = temp_dir("staging-talk");
    make_project(&project);
    reamesh::set_profile("Tester", "#a1b2c3");
    let (owner, client) = establish_pass("talk-test", &project, &staging, pass);
    wait_for_talk(&owner, &client);

    assert!(say(&owner, 1, "hello"));
    assert!(say(&client, 2, "hi there"));
    assert!(add_note(&client, 3, "snare too loud"));
    assert!(add_note(&owner, 4, "from the host"));
    // Seen at once on the writer's own screen.
    assert_eq!(notes_of(&client)["notes"].as_array().unwrap().iter().filter(|n| n["mine"] == true).count(), 1);
    wait_for_same(&owner, &client, 2, 2);
    let items = chat_of(&owner)["items"].clone();
    assert_eq!(items[1]["name"], "Tester");
    assert_eq!(items[1]["color"], "#a1b2c3");
    assert_eq!(items[1]["who"], chat_of(&client)["me"]);
    assert_ne!(items[0]["who"], items[1]["who"]);
    assert!(!client.chat_json().contains(owner.local_peer_id()), "nobody's lasting id goes into the project");

    // Refused at once: somebody else's words, and clearing as a guest.
    let edit = serde_json::json!({ "op": "text", "id": talk_id(4), "text": "mine now" }).to_string();
    assert!(!client.talk_cmd(&edit));
    assert!(!client.talk_cmd(r#"{"op":"clear"}"#));
    // A changed client sends them all the same, and signs as the host.
    let forged = serde_json::json!({ "k": "ops", "run": "77", "list": [
        { "s": 1, "op": "text", "id": talk_id(4), "text": "mine now" },
        { "s": 2, "op": "clear" },
        { "s": 3, "op": "del", "id": talk_id(4) },
        { "s": 4, "op": "say", "id": talk_id(5), "text": "signed", "who": items[0]["who"], "name": "Host" },
    ]});
    client.send_raw_talk(&forged.to_string());
    // Only the host's word counts as the host's.
    let log = serde_json::json!({ "k": "log", "from": 0, "head": 9999, "cleared": 9999, "list": [], "res": {} });
    client.send_raw_talk(&log.to_string());
    wait_for_same(&owner, &client, 3, 2);
    let items = chat_of(&owner)["items"].clone();
    assert_eq!(items[2]["text"], "signed");
    assert_eq!((&items[2]["who"], &items[2]["name"]), (&items[1]["who"], &serde_json::json!("Tester")));
    assert!(owner.notes_poll(0).contains("from the host"));

    // The host clears for everyone; the notes stay.
    assert!(owner.talk_cmd(r#"{"op":"clear"}"#));
    assert!(owner.talk_cmd(&serde_json::json!({ "op": "done", "id": talk_id(3), "done": true }).to_string()));
    wait_for_same(&owner, &client, 0, 2);

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

#[test]
fn chat_and_notes_round_trip() {
    talk_round_trip("");
}

/// The same with a passphrase: every message goes sealed, or nobody reads it.
#[test]
fn chat_and_notes_round_trip_sealed() {
    talk_round_trip("hunter2");
}

/// Whatever gets lost comes again, and counts once.
#[test]
fn lost_talk_is_made_up_for() {
    let project = temp_dir("proj-talk-lost");
    let staging = temp_dir("staging-talk-lost");
    make_project(&project);
    let (owner, client) = establish("talk-lost", &project, &staging);
    wait_for_talk(&owner, &client);

    // The host's answer doesn't arrive: the message stays on its way.
    client.lose_talk(true);
    assert!(say(&client, 1, "did you get this?"));
    assert!(wait_until(Duration::from_secs(10), || heard(&owner) == ["did you get this?"]));
    assert!(say(&owner, 2, "yes"));
    std::thread::sleep(Duration::from_millis(2500)); // sent once more meanwhile
    assert_eq!(chat_of(&client)["pending"][0]["text"], "did you get this?");
    assert!(heard(&client).is_empty());
    client.lose_talk(false);
    wait_for_same(&owner, &client, 2, 0);

    // The message itself doesn't arrive.
    owner.lose_talk(true);
    assert!(say(&client, 3, "and this?"));
    std::thread::sleep(Duration::from_millis(1000));
    assert_eq!(heard(&owner).len(), 2);
    owner.lose_talk(false);
    wait_for_same(&owner, &client, 3, 0);

    // Leaving right after writing: the host still gets it.
    assert!(add_note(&client, 4, "last words"));
    drop(client);
    assert!(
        wait_until(Duration::from_secs(5), || owner.notes_poll(0).contains("last words")),
        "a note written while leaving was lost"
    );
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// Who comes later gets everything, and who comes back goes on where they were.
#[test]
fn late_and_returning_guests_get_the_talk() {
    let project = temp_dir("proj-talk-late");
    let staging = temp_dir("staging-talk-late");
    let staging2 = temp_dir("staging-talk-late2");
    make_project(&project);
    let (owner, client) = establish("talk-late", &project, &staging);
    wait_for_talk(&owner, &client);
    assert!(say(&owner, 1, "one"));
    assert!(add_note(&client, 2, "a note"));
    wait_for_same(&owner, &client, 1, 1);

    let late = join(staging2.to_str().unwrap()).expect("join failed");
    connect(&owner, &late, "");
    wait_for_talk(&owner, &late);
    wait_for_same(&owner, &late, 1, 1);
    assert!(say(&late, 3, "two"));
    wait_for_same(&owner, &late, 2, 1);
    wait_for_same(&owner, &client, 2, 1);
    let read = chat_of(&late)["read"].as_u64().unwrap();
    assert_eq!(read, 2, "what was there before is no news");
    // One guest can't speak for the host to another (the checks below).
    let log = serde_json::json!({ "k": "log", "from": 0, "head": 9999, "cleared": 9999, "list": [], "res": {} });
    late.send_raw_talk(&log.to_string());

    // Thrown out with a message on its way, and back in.
    owner.lose_talk(true);
    assert!(say(&client, 4, "three"));
    assert!(owner.moderate(client.local_peer_id(), false));
    assert!(wait_until(Duration::from_secs(10), || status_of(&client)["state"] == "ended"));
    assert!(wait_until(Duration::from_secs(5), || chat_of(&client)["live"] == false));
    // Written before the end was noticed: it waits like the one before it.
    assert!(say(&client, 5, "four"));
    owner.lose_talk(false);
    assert!(say(&owner, 6, "meanwhile"));
    assert!(client.join_session_of(&session_id_of(&owner), owner.local_peer_id(), ""), "rejoin refused");
    assert!(wait_until(Duration::from_secs(30), || status_of(&client)["state"] == "ready"));
    wait_for_same(&owner, &client, 5, 1);
    assert_eq!(heard(&client), ["one", "two", "meanwhile", "three", "four"]);

    drop(late);
    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
    let _ = fs::remove_dir_all(staging2);
}

/// A guest with a build from before the chat: the host knows who can't read
/// along, and a new note reaches that guest as a ping.
#[test]
fn a_guest_without_chat_gets_notes_as_pings() {
    let project = temp_dir("proj-talk-old");
    let staging = temp_dir("staging-talk-old");
    make_project(&project);
    reamesh::set_profile("Lena", "#a1b2c3");
    let owner = host("talk-old", project.to_str().unwrap(), "Song.rpp", "").expect("host failed");
    let client = join(staging.to_str().unwrap()).expect("join failed");
    client.without_talk();
    connect(&owner, &client, "");
    assert!(
        wait_until(Duration::from_secs(10), || chat_of(&owner)["old"] == serde_json::json!(["Lena"])),
        "{}",
        owner.chat_json()
    );
    assert!(add_note(&owner, 1, "snare too loud"));
    let mut pings = Value::Null;
    let arrived = wait_until(Duration::from_secs(10), || {
        pings = serde_json::from_str(&client.drain_markers()).unwrap();
        pings[0]["name"] == "snare too loud"
    });
    assert!(arrived, "the note never arrived as a ping");
    assert_eq!(pings[0]["pos"], 1.5);

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}

/// A host with a build from before the chat takes nothing, and the guest knows.
#[test]
fn a_host_without_chat_is_noticed() {
    let project = temp_dir("proj-talk-oldhost");
    let staging = temp_dir("staging-talk-oldhost");
    make_project(&project);
    let owner = host("talk-oldhost", project.to_str().unwrap(), "Song.rpp", "").expect("host failed");
    owner.without_talk();
    let client = join(staging.to_str().unwrap()).expect("join failed");
    connect(&owner, &client, "");
    assert!(wait_until(Duration::from_secs(10), || chat_of(&client)["host_old"] == true), "{}", client.chat_json());
    assert_eq!(chat_of(&client)["live"], false);
    assert!(!say(&client, 1, "anyone?"));
    assert!(!add_note(&client, 2, "x"));
    let notes = notes_of(&client);
    assert_eq!((&notes["write"], &notes["complete"]), (&serde_json::json!(false), &serde_json::json!(false)));

    drop(client);
    drop(owner);
    let _ = fs::remove_dir_all(project);
    let _ = fs::remove_dir_all(staging);
}
