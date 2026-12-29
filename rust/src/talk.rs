//! Chat and notes: the table of one session or one open project, and the rules
//! by which the host orders everybody's changes.
//!
//! Guests send their changes to the host until it has confirmed them; the host
//! gives each accepted one the next number and tells everyone. Nothing here
//! touches the project sync (the yrs doc, its locks and proposals).
//!
//! ```text
//! guest -> host  {"k":"ops","run","list":[{"s","op",…}]}
//! host  -> all   {"k":"log","from","head","cleared","saved","list":[entry…],
//!                 "res":{peer:[run, s, [[s, reason]…]]}}
//! ```
//!
//! A log's list is everything current that was numbered after `from`, up to
//! `head`. A guest that missed one has a number (`have`) below the host's, says
//! so in its beacon and gets one log from there on; joining late, reconnecting
//! and packet loss are this one path.
//!
//! Everything here is a state machine without network and clock: the caller
//! passes milliseconds in (`now` monotonic, `ts` unix time) and publishes what
//! `outgoing` returns.

use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet, VecDeque};
use std::sync::atomic::{AtomicU64, Ordering};

use base64::Engine;
use base64::engine::general_purpose::STANDARD as BASE64;
use serde_json::{Value as JsonValue, json};

use crate::limits::{clean_text, clip, shows_something};

pub(crate) type Obj = serde_json::Map<String, JsonValue>;

/// Messages kept, here and in a project.
pub(crate) const KEEP_CHAT: usize = 200;
/// Notes a project takes; one that has more keeps them.
pub(crate) const MAX_NOTES: usize = 300;
/// Notes read from a project file or taken from a host.
const READ_NOTES: usize = 1000;
const MESSAGE_BYTES: usize = 4096;
const NOTE_CHARS: usize = 500;
/// A message with everything newer builds may add to it.
const MESSAGE_RECORD: usize = 12 * 1024;
/// Our own limit for one value of a project's ext state; REAPER takes far longer
/// ones.
const VALUE_BYTES: usize = 3900;
/// Lists and objects inside each other in a record. In a log it sits a few levels
/// deeper, and past 128 the whole log can't be read any more.
const MAX_DEPTH: usize = 16;
/// The last moment a date can name in the app.
const MAX_TS: u64 = 8_640_000_000_000_000;
/// How far messages follow the times of the ones before them when the clock is
/// behind those.
const CLOCK_BACK: u64 = 24 * 3600 * 1000;
/// What a list of changes may take on the wire; a bigger one isn't parsed.
pub(crate) const OPS_BYTES: usize = 256 * 1024;
/// The same for a log; a full table takes about 6 MB.
pub(crate) const LOG_BYTES: usize = 16 * 1024 * 1024;
/// Changes taken from one person in `RATE_WINDOW` ms; the rest comes again.
const RATE_MAX: usize = 20;
/// Moves count on their own: one edit in REAPER can move every note there is.
const MOVES_MAX: usize = MAX_NOTES;
const RATE_WINDOW: u64 = 10_000;
/// Refusals kept for one start. Past this nothing more is taken from it until it
/// has read them.
const REFUSED_MAX: usize = 1_000;
/// Starts of one install remembered, for telling a repeat from a new change.
const RUNS_MAX: usize = 64;
const SENDERS_MAX: usize = 1024;
/// Removed ids remembered.
const GONE_MAX: usize = 10_000;
/// Guests repeat unconfirmed changes, and the host answers pure repeats and
/// repairs, at most this often.
const REPEAT: u64 = 2_000;
/// A repeat is answered a little earlier, so its timing can wobble.
const REPEAT_SLACK: u64 = 200;
/// How long a guest may be behind before the host steps in.
const BEHIND: u64 = 2_500;
/// Longest wait between repairs for a guest whose number doesn't move.
const REPAIR_MAX_WAIT: u64 = 30_000;

/// Why a change was refused for good.
pub(crate) type Reason = &'static str;
const SIZE: Reason = "size";
const FORM: Reason = "form";
const OP: Reason = "op";
const RIGHTS: Reason = "rights";
const GONE: Reason = "gone";
const FULL: Reason = "full";
/// Only here, never from a host: there is no session to send it in.
const OVER: Reason = "over";

fn reason_from(s: &str) -> Reason {
    [SIZE, OP, RIGHTS, GONE, FULL].into_iter().find(|r| *r == s).unwrap_or(FORM)
}

/// Counts every change of any table, so one number names a table's exact state.
static CHANGES: AtomicU64 = AtomicU64::new(1);

pub(crate) fn changed() -> u64 {
    CHANGES.fetch_add(1, Ordering::Relaxed) + 1
}

pub(crate) fn changes() -> u64 {
    CHANGES.load(Ordering::Relaxed)
}

fn text<'a>(o: &'a Obj, key: &str) -> &'a str {
    o.get(key).and_then(|v| v.as_str()).unwrap_or("")
}

fn number(o: &Obj, key: &str) -> u64 {
    o.get(key).and_then(|v| v.as_u64()).unwrap_or(0)
}

pub(crate) fn id_ok(id: &str) -> bool {
    id.len() == 32 && id.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

fn is_chat(op: &Obj) -> bool {
    matches!(text(op, "op"), "say" | "clear")
}

fn is_note(e: &Obj) -> bool {
    text(e, "t") == "n"
}

/// Who somebody is inside one project: the install's lasting id stays out of
/// files that are handed on.
pub(crate) fn who(project: &str, peer: &str) -> String {
    let hash = blake3::Hasher::new()
        .update(project.as_bytes())
        .update(b"|")
        .update(peer.as_bytes())
        .finalize();
    hash.to_hex()[..16].to_string()
}

/// A place in the song. Numbers are kept to a millionth, which survives the way
/// through a file unchanged; what newer builds add stays.
fn check_place(place: Option<&JsonValue>) -> Result<JsonValue, Reason> {
    let mut p = place.and_then(|p| p.as_object()).cloned().ok_or(FORM)?;
    for (key, needed) in [("t", true), ("q", true), ("off", false), ("src", false)] {
        match p.get(key).map(|v| v.as_f64()) {
            None if !needed => {}
            Some(Some(x)) if x.abs() <= 1e9 => {
                p.insert(key.into(), json!((x * 1e6).round() / 1e6));
            }
            _ => return Err(FORM),
        }
    }
    for key in ["item", "take", "track"] {
        let Some(v) = p.get(key) else { continue };
        let guid = v.as_str().unwrap_or("").to_ascii_uppercase();
        let inner = guid.strip_prefix('{').and_then(|g| g.strip_suffix('}')).unwrap_or("");
        if inner.len() != 36 || !inner.bytes().all(|b| b == b'-' || b.is_ascii_hexdigit()) {
            return Err(FORM);
        }
        p.insert(key.into(), json!(guid));
    }
    Ok(JsonValue::Object(p))
}

/// A person's name as it is shown, on one line.
fn clean_name(name: &str) -> String {
    clip(&clean_text(name).replace('\n', " "), 64)
}

fn deeper_than(v: &JsonValue, levels: usize) -> bool {
    let inside = |v: &JsonValue| deeper_than(v, levels - 1);
    match v {
        JsonValue::Array(list) => levels == 0 || list.iter().any(inside),
        JsonValue::Object(o) => levels == 0 || o.values().any(inside),
        _ => false,
    }
}

/// The one check for messages and notes, wherever they come from: a person, the
/// host or a project file. Returns the record as it is kept, without numbers.
fn checked(mut e: Obj) -> Result<Obj, Reason> {
    let note = match text(&e, "t") {
        "n" => true,
        "m" => false,
        _ => return Err(FORM),
    };
    let who = text(&e, "who").to_string();
    if !id_ok(text(&e, "id"))
        || who.is_empty()
        || who.len() > 64
        || !who.bytes().all(|b| b.is_ascii_alphanumeric())
        || number(&e, "ts") > MAX_TS
        || e.values().any(|v| deeper_than(v, MAX_DEPTH))
    {
        return Err(FORM);
    }
    for key in ["n", "first", "gone"] {
        e.remove(key); // only a log says these
    }
    let words = clean_text(text(&e, "text"));
    if !shows_something(&words) {
        return Err(FORM);
    }
    if (note && words.chars().count() > NOTE_CHARS) || (!note && words.len() > MESSAGE_BYTES) {
        return Err(SIZE);
    }
    let color = text(&e, "color");
    if color.len() != 7 || !color.starts_with('#') || !color[1..].bytes().all(|b| b.is_ascii_hexdigit()) {
        e.insert("color".into(), json!(crate::default_color(&who)));
    }
    let name = clean_name(text(&e, "name"));
    e.insert("ts".into(), json!(number(&e, "ts")));
    e.insert("name".into(), json!(name));
    e.insert("text".into(), json!(words));
    if note {
        e.insert("done".into(), json!(e.get("done").and_then(|d| d.as_bool()).unwrap_or(false)));
        let place = check_place(e.get("place"))?;
        e.insert("place".into(), place);
        if note_value(&e).len() > VALUE_BYTES {
            return Err(SIZE);
        }
    } else if record(&e).len() > MESSAGE_RECORD {
        return Err(SIZE);
    }
    Ok(e)
}

// ---------- in the project file ----------
//
// REAPER keeps `key value` pairs per section. Encoded, because the host shares
// every file whose name occurs in the project text. The leading "1:" is the
// format; a value of another one is left alone.

fn record(e: &Obj) -> String {
    let mut r = e.clone();
    r.remove("n");
    r.remove("first");
    JsonValue::Object(r).to_string()
}

/// A note's value; its key is the id.
fn note_value(e: &Obj) -> String {
    format!("1:{}", BASE64.encode(record(e)))
}

/// A message's keys and values: `<id>_0`, `<id>_1`, … The first value also says
/// how many there are. REAPER doesn't need the parts; they keep every value under
/// `VALUE_BYTES`.
fn message_values(e: &Obj) -> Vec<(String, String)> {
    const HEAD: usize = "1:9:".len();
    let data = BASE64.encode(record(e));
    let (first, rest) = data.split_at(data.len().min(VALUE_BYTES - HEAD));
    let rest: Vec<&str> =
        rest.as_bytes().chunks(VALUE_BYTES).map(|c| std::str::from_utf8(c).unwrap_or("")).collect();
    let id = text(e, "id");
    std::iter::once((format!("{id}_0"), format!("1:{}:{first}", rest.len() + 1)))
        .chain(rest.iter().enumerate().map(|(i, part)| (format!("{id}_{}", i + 1), part.to_string())))
        .collect()
}

fn decode(data: &str, id: &str, kind: &str) -> Option<Obj> {
    let bytes = BASE64.decode(data).ok()?;
    let JsonValue::Object(mut e) = serde_json::from_slice(&bytes).ok()? else { return None };
    if text(&e, "t") != kind {
        return None;
    }
    e.insert("id".into(), json!(id));
    checked(e).ok()
}

/// Ext state as `key: value`, with the keys back in lower case: REAPER writes
/// them in capitals.
fn stored(v: Option<&JsonValue>) -> BTreeMap<String, &str> {
    v.and_then(|v| v.as_object())
        .into_iter()
        .flatten()
        .filter_map(|(k, v)| Some((k.to_ascii_lowercase(), v.as_str()?)))
        .collect()
}

fn by_age(mut list: Vec<Obj>) -> Vec<Obj> {
    list.sort_by(|a, b| (number(a, "ts"), text(a, "id")).cmp(&(number(b, "ts"), text(b, "id"))));
    list
}

/// The readable notes of a project, oldest first.
fn read_notes(v: Option<&JsonValue>) -> Vec<Obj> {
    let all = stored(v)
        .into_iter()
        .filter(|(id, _)| id_ok(id))
        .filter_map(|(id, value)| decode(value.strip_prefix("1:")?, &id, "n"))
        .take(READ_NOTES)
        .collect();
    by_age(all)
}

/// The readable messages of a project, oldest first.
fn read_chat(v: Option<&JsonValue>) -> Vec<Obj> {
    let parts = stored(v);
    let all = parts
        .iter()
        .filter_map(|(key, value)| {
            let id = key.strip_suffix("_0").filter(|id| id_ok(id))?;
            let (count, first) = value.strip_prefix("1:")?.split_once(':')?;
            let count: usize = count.parse().ok().filter(|n| (1..=9).contains(n))?;
            let mut data = first.to_string();
            for i in 1..count {
                data.push_str(parts.get(&format!("{id}_{i}"))?);
            }
            decode(&data, id, "m")
        })
        .collect();
    by_age(all)
}

// ---------- the table ----------

/// Whoever makes a change, as it is kept with it.
struct Author {
    who: String,
    /// Who the same person is as well: a second REAPER of an install has an id of
    /// its own.
    also: Vec<String>,
    name: String,
    color: String,
    /// The host, or whoever has the project to themselves.
    boss: bool,
}

impl Author {
    fn wrote(&self, e: &Obj) -> bool {
        let who = text(e, "who");
        self.who == who || self.also.iter().any(|also| also == who)
    }
}

#[derive(Clone, Debug, Default)]
struct Table {
    /// The last number given out (the highest one seen, for a guest).
    head: u64,
    /// Messages up to this number don't exist.
    cleared: u64,
    /// The `KEEP_CHAT` messages with the highest numbers.
    chat: BTreeMap<u64, Obj>,
    notes: BTreeMap<String, Obj>,
    /// Removed notes, with the number of the removal.
    gone: HashMap<String, u64>,
    /// Ids the project file has and this table doesn't: notes this build can't
    /// read, and the saved chat. Nobody may write over them.
    kept: HashSet<String>,
    /// Ext state keys of messages that went. A saved chat still has them, until a
    /// person removes it.
    old_keys: Vec<String>,
}

impl Table {
    /// The message or note with this id.
    fn find(&self, id: &str) -> Option<&Obj> {
        self.notes.get(id).or_else(|| self.chat.values().find(|m| text(m, "id") == id))
    }

    /// Give a checked record the next number and keep it.
    fn put(&mut self, mut e: Obj) {
        self.head += 1;
        e.insert("n".into(), json!(self.head));
        if is_note(&e) {
            let id = text(&e, "id").to_string();
            let first = self.notes.get(&id).map_or(self.head, |old| number(old, "first"));
            e.insert("first".into(), json!(first));
            self.notes.insert(id, e);
        } else {
            self.chat.insert(self.head, e);
            self.trim();
        }
    }

    fn forget_message(&mut self, m: &Obj) {
        self.old_keys.extend(message_values(m).into_iter().map(|(key, _)| key));
    }

    fn trim(&mut self) {
        while self.chat.len() > KEEP_CHAT {
            if let Some((_, m)) = self.chat.pop_first() {
                self.forget_message(&m);
            }
        }
    }

    /// Messages up to `n` go.
    fn clear(&mut self, n: u64) {
        if n <= self.cleared {
            return;
        }
        self.cleared = n;
        let keep = self.chat.split_off(&(n + 1));
        for m in std::mem::replace(&mut self.chat, keep).values() {
            self.forget_message(m);
        }
    }

    fn remove_note(&mut self, id: &str, n: u64) {
        self.notes.remove(id);
        self.gone.insert(id.to_string(), n);
    }

    fn trim_gone(&mut self) {
        let over = self.gone.len().saturating_sub(GONE_MAX);
        if over == 0 {
            return;
        }
        let mut oldest: Vec<(u64, String)> = self.gone.iter().map(|(id, n)| (*n, id.clone())).collect();
        oldest.sort_unstable();
        for (_, id) in &oldest[..over] {
            self.gone.remove(id);
        }
    }

    /// Carry out one change by `by` at `ts`. Returns whether anything changed.
    fn apply(&mut self, op: &Obj, by: &Author, ts: u64) -> Result<bool, Reason> {
        let id = text(op, "id");
        let kind = text(op, "op");
        if matches!(kind, "say" | "add" | "text" | "done" | "move" | "del") && !id_ok(id) {
            return Err(FORM);
        }
        match kind {
            "say" | "add" => {
                if let Some(e) = self.find(id) {
                    // A repeat, or somebody has taken the id for words of their own.
                    return if by.wrote(e) { Ok(false) } else { Err(RIGHTS) };
                }
                if self.kept.contains(id) {
                    return Err(RIGHTS);
                }
                if kind == "add" && self.gone.contains_key(id) {
                    return Err(GONE);
                }
                if kind == "add" && self.notes.len() >= MAX_NOTES {
                    return Err(FULL);
                }
                // What a newer build added to the change is kept with it.
                let mut e = op.clone();
                for key in ["op", "s", "done"] {
                    e.remove(key);
                }
                // Messages are read back in the order of their times.
                let last = self.chat.values().next_back().map_or(0, |m| number(m, "ts"));
                let ts = if kind == "say" && (ts..ts + CLOCK_BACK).contains(&last) { last + 1 } else { ts };
                e.insert("t".into(), json!(if kind == "say" { "m" } else { "n" }));
                e.insert("who".into(), json!(by.who));
                e.insert("name".into(), json!(by.name));
                e.insert("color".into(), json!(by.color));
                e.insert("ts".into(), json!(ts));
                self.put(checked(e)?);
            }
            "text" | "done" | "move" | "del" => {
                let Some(note) = self.notes.get(id) else {
                    // Someone else was faster: it is gone, as wanted.
                    let removed = kind == "del" && self.gone.contains_key(id);
                    return if removed { Ok(false) } else { Err(GONE) };
                };
                let author = by.wrote(note);
                if (kind == "text" && !author) || (kind == "del" && !author && !by.boss) {
                    return Err(RIGHTS);
                }
                if kind == "del" {
                    self.head += 1;
                    self.remove_note(id, self.head);
                    self.trim_gone();
                    return Ok(true);
                }
                let (key, value) = match kind {
                    "text" => ("text", op.get("text").cloned().ok_or(FORM)?),
                    "move" => ("place", op.get("place").cloned().ok_or(FORM)?),
                    _ => ("done", json!(op.get("done").and_then(|d| d.as_bool()).ok_or(FORM)?)),
                };
                let mut e = note.clone();
                e.insert(key.into(), value);
                let e = checked(e)?;
                if e.get(key) == note.get(key) {
                    return Ok(false);
                }
                self.put(e);
            }
            "clear" => {
                if !by.boss {
                    return Err(RIGHTS);
                }
                self.head += 1;
                self.clear(self.head);
            }
            _ => return Err(OP),
        }
        Ok(true)
    }

    /// Everything numbered after `from`, in order.
    fn since(&self, from: u64) -> Vec<JsonValue> {
        let mut list: Vec<(u64, JsonValue)> = self
            .chat
            .range(from + 1..)
            .map(|(n, m)| (*n, json!(m)))
            .chain(self.notes.values().map(|e| (number(e, "n"), json!(e))))
            .chain(self.gone.iter().map(|(id, n)| (*n, json!({ "n": n, "gone": id }))))
            .filter(|(n, _)| *n > from)
            .collect();
        list.sort_by_key(|(n, _)| *n);
        list.into_iter().map(|(_, e)| e).collect()
    }

    /// Take one entry of a host's log, unless something newer is known. Returns
    /// whether that changed a note.
    fn receive(&mut self, e: &Obj, head: u64) -> bool {
        let n = number(e, "n");
        if n == 0 || n > head {
            return false;
        }
        let gone = text(e, "gone");
        let id = if gone.is_empty() { text(e, "id") } else { gone };
        if !id_ok(id) {
            return false;
        }
        let held = self.notes.get(id).map(|old| number(old, "n")).max(self.gone.get(id).copied());
        if held.is_some_and(|held| n <= held) {
            return false;
        }
        let mut note = false;
        if !gone.is_empty() {
            self.remove_note(id, n);
            note = true;
        } else if let Ok(mut c) = checked(e.clone()) {
            c.insert("n".into(), json!(n));
            if is_note(&c) {
                if self.notes.len() >= READ_NOTES && !self.notes.contains_key(id) {
                    return false;
                }
                let first = number(e, "first");
                c.insert("first".into(), json!(if (1..=n).contains(&first) { first } else { n }));
                self.gone.remove(id);
                self.notes.insert(id.to_string(), c);
                note = true;
            } else if n > self.cleared {
                self.chat.insert(n, c);
                self.trim();
            }
        }
        self.head = self.head.max(n);
        note
    }
}

// ---------- host, guest, or alone ----------

/// `Host` and `Guest` are what the rest of the core calls owner and client.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub(crate) enum Part {
    /// The open project without a session.
    Alone,
    Host,
    Guest,
}

/// Somebody else in the session, as their last beacon says.
pub(crate) struct Seen {
    pub peer: String,
    pub name: String,
    pub owner: bool,
    /// The last number they have; None = a build without chat.
    pub talk: Option<u64>,
    /// Their build takes notes.
    pub notes: bool,
}

/// An own change the host hasn't confirmed.
struct Pending {
    s: u64,
    op: Obj,
    by: Author,
    ts: u64,
    /// The host's answer, waiting until everything up to that log has arrived.
    answer: Option<(u64, Option<Reason>)>,
}

/// An own change the host has taken (`reason` None) or refused.
pub(crate) struct Settled {
    pub op: Obj,
    pub reason: Option<Reason>,
}

/// A note for people whose build has none: it reaches them as a ping.
pub(crate) struct Announce {
    pub id: String,
    pub text: String,
    pub pos: f64,
}

/// Host: one start of somebody's REAPER.
#[derive(Default)]
struct Run {
    run: u64,
    /// The last change taken or refused.
    mark: u64,
    refused: BTreeMap<u64, Reason>,
}

/// Host: what is known about one writer.
#[derive(Default)]
struct Writer {
    runs: VecDeque<Run>,
    /// When changes were taken, and moves.
    taken: VecDeque<u64>,
    moved: VecDeque<u64>,
    answered: Option<u64>,
    /// The run whose receipt goes into the next log.
    due: Option<u64>,
}

/// Host: how far one guest is.
struct Guest {
    have: u64,
    wait: u64,
    next: u64,
    /// The number the last repair went up to.
    tried: u64,
}

pub(crate) struct Talk {
    part: Part,
    /// The project these notes belong to; "" = it has no id yet.
    project: String,
    peer: String,
    me: String,
    /// The other peer ids this user has had on this install.
    also: Vec<String>,
    table: Table,
    /// Changes with everything `poll` returns.
    rev: u64,
    /// Everything up to this number has been seen by the user.
    read: Option<u64>,

    // In a session.
    online: bool,
    host_talks: Option<bool>,
    host_notes: Option<bool>,
    /// Names of the people whose build has no chat, and whether anyone's has no
    /// notes.
    old: Vec<String>,
    without_notes: bool,
    announce: Vec<Announce>,

    // Guest.
    have: u64,
    /// The host's number when this guest came (back): with that the table is whole.
    whole_at: Option<u64>,
    saved: bool,
    run: u64,
    s: u64,
    pending: VecDeque<Pending>,
    fresh: bool,
    sent_at: u64,

    // Host.
    save: Option<bool>,
    /// The chat found in the project, until it is shown.
    held: Vec<Obj>,
    /// Its ext state keys, those of messages this build can't read too.
    found: BTreeSet<String>,
    /// Keys the project may still have and a person has removed.
    removed: BTreeSet<String>,
    published: u64,
    senders: HashMap<String, Writer>,
    guests: HashMap<String, Guest>,
    heads: VecDeque<(u64, u64)>,
    repaired: Option<u64>,
}

impl Talk {
    fn new(part: Part, project: &str, peer: &str) -> Talk {
        Talk {
            part,
            project: project.into(),
            peer: peer.into(),
            me: if project.is_empty() { String::new() } else { who(project, peer) },
            also: Vec::new(),
            table: Table::default(),
            rev: changed(),
            read: None,
            online: false,
            host_talks: None,
            host_notes: None,
            old: Vec::new(),
            without_notes: false,
            announce: Vec::new(),
            have: 0,
            whole_at: None,
            saved: false,
            run: 0,
            s: 0,
            pending: VecDeque::new(),
            fresh: false,
            sent_at: 0,
            save: None,
            held: Vec::new(),
            found: BTreeSet::new(),
            removed: BTreeSet::new(),
            published: 0,
            senders: HashMap::new(),
            guests: HashMap::new(),
            heads: VecDeque::new(),
            repaired: None,
        }
    }

    /// The open project's table, from its ext state.
    pub(crate) fn alone(project: &str, peer: &str, notes: Option<&JsonValue>, chat: Option<&JsonValue>) -> Talk {
        let mut t = Talk::new(Part::Alone, project, peer);
        read_notes(notes).into_iter().for_each(|e| t.table.put(e));
        t.held = read_chat(chat);
        t.found = stored(chat).into_keys().collect();
        let messages = t.found.iter().filter_map(|key| Some(key.split_once('_')?.0.to_string()));
        let unread = stored(notes).into_keys().filter(|id| !t.table.notes.contains_key(id));
        t.table.kept = unread.chain(messages).collect();
        t
    }

    /// These peer ids are this user's as well.
    pub(crate) fn also(mut self, peers: Vec<String>) -> Talk {
        self.also = peers;
        self
    }

    /// Hosting takes over the open project's table. `project` is what guests
    /// know the session's project by.
    pub(crate) fn host(open: &Talk, project: &str, peer: &str, save: Option<bool>) -> Talk {
        let mut t = Talk::new(Part::Host, project, peer);
        let notes = open.table.notes.values().cloned().collect();
        by_age(notes).into_iter().for_each(|e| t.table.put(e));
        t.table.kept = open.table.kept.clone();
        t.held = open.held.clone();
        t.found = open.found.clone();
        t.also = open.also.clone();
        t.online = true;
        t.set_save(save);
        t.read = Some(t.table.head);
        t.published = t.table.head; // nobody is here yet
        t
    }

    pub(crate) fn guest(project: &str, peer: &str, run: u64) -> Talk {
        let mut t = Talk::new(Part::Guest, project, peer);
        t.run = run;
        t
    }

    /// A guest is back in the same session.
    pub(crate) fn back(&mut self) {
        self.whole_at = None;
        self.host_talks = None;
        self.host_notes = None;
        self.old.clear();
        self.fresh = true;
        self.touch();
    }

    /// The session is over: its notes are the open project's.
    pub(crate) fn left_alone(&self) -> Talk {
        let mut t = Talk::new(Part::Alone, &self.project, &self.peer);
        let notes = self.table.notes.values().cloned().collect();
        by_age(notes).into_iter().for_each(|e| t.table.put(e));
        t.table.gone = self.table.gone.clone();
        t
    }

    pub(crate) fn touch(&mut self) {
        self.rev = changed();
    }

    /// Something changed; `chat` = only in the chat, which means nothing to the
    /// project unless it is saved there.
    fn touch_by(&mut self, chat: bool) {
        if chat && self.save != Some(true) {
            changed();
        } else {
            self.touch();
        }
    }

    pub(crate) fn rev(&self) -> u64 {
        self.rev
    }

    pub(crate) fn project(&self) -> &str {
        &self.project
    }

    pub(crate) fn part(&self) -> Part {
        self.part
    }

    pub(crate) fn me(&self) -> &str {
        &self.me
    }

    /// The number a beacon carries.
    pub(crate) fn number(&self) -> u64 {
        if self.part == Part::Guest { self.have } else { self.table.head }
    }

    /// Messages are taken right now.
    pub(crate) fn chat_live(&self) -> bool {
        self.online && (self.part == Part::Host || self.host_talks == Some(true))
    }

    pub(crate) fn host_old(&self) -> bool {
        self.online && self.host_talks == Some(false)
    }

    /// False = the host's build is too old for notes.
    pub(crate) fn takes_notes(&self) -> bool {
        self.host_notes != Some(false)
    }

    pub(crate) fn notes_live(&self) -> bool {
        self.part == Part::Alone || (self.online && self.takes_notes())
    }

    pub(crate) fn boss(&self) -> bool {
        self.part != Part::Guest
    }

    /// The table is whole; a guest's is once the host's log has arrived.
    pub(crate) fn whole(&self) -> bool {
        self.part != Part::Guest || self.whole_at.is_some_and(|n| self.have >= n)
    }

    pub(crate) fn saved(&self) -> bool {
        self.saved
    }

    pub(crate) fn old(&self) -> &[String] {
        &self.old
    }

    pub(crate) fn read(&self) -> u64 {
        self.read.unwrap_or_else(|| self.number())
    }

    pub(crate) fn mark_read(&mut self, n: u64) {
        self.read = Some(n.min(self.table.head).max(self.read()));
        changed();
    }

    /// Something of this user's own is still on its way to the host.
    pub(crate) fn waiting(&self) -> bool {
        self.online && self.host_talks == Some(true) && !self.pending.is_empty()
    }

    /// Host: whether the chat is saved in the project (None = not known). While it
    /// isn't, what the project has stays there, unseen.
    pub(crate) fn set_save(&mut self, save: Option<bool>) {
        if self.part != Part::Host || self.save == save {
            return;
        }
        self.save = save;
        self.touch();
        if save == Some(true) {
            // The saved chat is this one's history, unless there is one by now;
            // then it stays in the file and comes up the next time.
            if self.table.chat.is_empty() {
                let seen = self.read.is_some_and(|n| n == self.table.head);
                std::mem::take(&mut self.held).into_iter().for_each(|m| self.table.put(m));
                if seen {
                    self.read = Some(self.table.head);
                }
            }
            for (key, _) in self.table.chat.values().flat_map(message_values) {
                self.removed.remove(&key);
            }
        }
        if self.saved != (save == Some(true)) {
            self.saved = save == Some(true);
            self.table.head += 1; // so that nobody misses it
        }
    }

    /// Host: a person wants the chat out of the project. Only this and "clear"
    /// remove a saved chat.
    pub(crate) fn forget_saved(&mut self) {
        if self.part != Part::Host {
            return;
        }
        self.held.clear();
        self.removed.append(&mut self.found);
        self.removed.extend(self.table.old_keys.drain(..));
        self.removed.extend(self.table.chat.values().flat_map(message_values).map(|(key, _)| key));
        self.touch();
    }

    /// The table with the own unconfirmed changes in it.
    fn view(&self) -> Table {
        let mut t = self.table.clone();
        for p in &self.pending {
            let _ = t.apply(&p.op, &p.by, p.ts);
        }
        t
    }

    fn author(&self, name: &str, color: &str) -> Author {
        // Without a colour of their own, the one the roster shows them in.
        let color = if color.is_empty() { crate::default_color(&self.peer) } else { color.into() };
        // As a guest it is the host who judges, and it knows one id.
        let also = if self.part == Part::Guest { &[][..] } else { &self.also };
        Author {
            who: self.me.clone(),
            also: also.iter().map(|peer| who(&self.project, peer)).collect(),
            name: name.into(),
            color,
            boss: self.boss(),
        }
    }

    /// Whether a guest's change makes sense by what is known here: `apply` on a
    /// copy, for a change to one note with only that note in it.
    fn try_out(&self, op: &Obj, by: &Author, ts: u64) -> Result<bool, Reason> {
        if !matches!(text(op, "op"), "text" | "done" | "move" | "del") {
            return self.view().apply(op, by, ts);
        }
        let id = text(op, "id");
        let mut t = Table::default();
        t.notes.extend(self.table.notes.get(id).map(|e| (id.to_string(), e.clone())));
        t.gone.extend(self.table.gone.get(id).map(|n| (id.to_string(), *n)));
        for p in self.pending.iter().filter(|p| text(&p.op, "id") == id) {
            let _ = t.apply(&p.op, &p.by, p.ts);
        }
        t.apply(op, by, ts)
    }

    /// Make an own change; an error is a refusal at once. A guest's waits while
    /// the host isn't there, unless it is known to have no use for it. `new_id`
    /// names the project if this is the first note written into it.
    pub(crate) fn own(
        &mut self,
        mut op: Obj,
        name: &str,
        color: &str,
        ts: u64,
        new_id: impl FnOnce() -> String,
    ) -> Result<(), Reason> {
        let chat = is_chat(&op);
        let open = match (self.part, chat) {
            (Part::Guest, true) => self.host_talks != Some(false),
            (Part::Guest, false) => self.takes_notes(),
            (_, true) => self.chat_live(),
            (_, false) => self.notes_live(),
        };
        if !open {
            return Err(if self.online || self.part == Part::Alone { RIGHTS } else { OVER });
        }
        let unnamed = self.me.is_empty() && text(&op, "op") == "add";
        if unnamed {
            self.project = new_id();
            self.me = who(&self.project, &self.peer);
        }
        let by = self.author(name, color);
        if self.part == Part::Guest {
            if !self.try_out(&op, &by, ts)? {
                return Ok(());
            }
            self.s += 1;
            op.insert("s".into(), json!(self.s));
            if op.contains_key("text") {
                op.insert("text".into(), json!(clean_text(text(&op, "text"))));
            }
            self.pending.push_back(Pending { s: self.s, op, by, ts, answer: None });
            self.fresh = true;
        } else {
            let done = self.table.apply(&op, &by, ts);
            if unnamed && done.is_err() {
                self.project.clear();
                self.me.clear();
            }
            if !done? {
                return Ok(());
            }
            if text(&op, "op") == "clear" {
                self.forget_saved();
            }
            self.announce_note(&op);
        }
        self.touch_by(chat);
        Ok(())
    }

    fn announce_note(&mut self, op: &Obj) {
        if text(op, "op") == "add" && self.part != Part::Alone && self.without_notes {
            self.announce.push(Announce {
                id: text(op, "id").into(),
                text: clip(&clean_text(text(op, "text")).replace('\n', " "), 60),
                pos: op.get("place").and_then(|p| p.get("t")).and_then(|t| t.as_f64()).unwrap_or(0.0),
            });
        }
    }

    pub(crate) fn take_announce(&mut self) -> Vec<Announce> {
        std::mem::take(&mut self.announce)
    }

    /// Who is here, from their beacons; called regularly while in a session.
    pub(crate) fn see(&mut self, online: bool, people: &[Seen]) {
        let mut old: Vec<String> =
            people.iter().filter(|p| p.talk.is_none() && !p.owner).map(|p| clean_name(&p.name)).collect();
        old.sort();
        let before = (self.online, self.host_talks, self.host_notes, self.whole());
        let old_changed = self.old != old;
        self.old = old;
        self.without_notes = people.iter().any(|p| !p.notes);
        self.online = online;
        if self.part == Part::Host {
            self.guests.retain(|peer, _| people.iter().any(|p| p.peer == *peer && p.talk.is_some()));
            for p in people {
                let Some(have) = p.talk else { continue };
                self.guests
                    .entry(p.peer.clone())
                    .or_insert(Guest { have, wait: REPEAT, next: 0, tried: 0 })
                    .have = have;
            }
        } else if let Some(host) = people.iter().find(|p| p.owner) {
            self.host_talks = Some(host.talk.is_some());
            self.host_notes = Some(host.notes);
            if let Some(head) = host.talk
                && self.whole_at.is_none()
            {
                self.whole_at = Some(head);
                // What was there before is history, not news.
                self.read.get_or_insert(head);
            }
        }
        if old_changed || before != (self.online, self.host_talks, self.host_notes, self.whole()) {
            self.touch();
        }
    }

    /// Host: a guest's list of changes. `person` (name, color) is None while the
    /// sender isn't in the people list; it sends them again.
    pub(crate) fn take_ops(
        &mut self,
        peer: &str,
        person: Option<(String, String)>,
        msg: &JsonValue,
        now: u64,
        ts: u64,
    ) {
        let (Some((name, color)), Some(list)) = (person, msg.get("list").and_then(|l| l.as_array())) else {
            return;
        };
        let by = Author { who: who(&self.project, peer), also: Vec::new(), name, color, boss: false };
        let Some(run) = msg.get("run").and_then(|r| r.as_str()).and_then(|r| r.parse::<u64>().ok()) else {
            return;
        };
        let ops: Vec<(u64, &Obj)> =
            list.iter().filter_map(|o| o.as_object()).map(|o| (number(o, "s"), o)).filter(|o| o.0 > 0).collect();
        let Some(&(first, _)) = ops.first() else { return };
        if self.senders.len() >= SENDERS_MAX
            && !self.senders.contains_key(peer)
            && let Some(oldest) =
                self.senders.iter().min_by_key(|(_, s)| s.answered).map(|(peer, _)| peer.clone())
        {
            self.senders.remove(&oldest);
        }
        let mut sender = self.senders.remove(peer).unwrap_or_default();
        let at = sender.runs.iter().position(|r| r.run == run).unwrap_or_else(|| {
            if sender.runs.len() >= RUNS_MAX {
                sender.runs.pop_front();
            }
            sender.runs.push_back(Run { run, ..Run::default() });
            sender.runs.len() - 1
        });
        let known = &mut sender.runs[at];
        // They have read about everything before the first one they still send.
        known.refused.retain(|s, _| *s >= first);
        let mut took = false;
        for (s, op) in ops {
            if s <= known.mark {
                continue;
            }
            let (taken, most) =
                if text(op, "op") == "move" { (&mut sender.moved, MOVES_MAX) } else { (&mut sender.taken, RATE_MAX) };
            while taken.front().is_some_and(|t| now.saturating_sub(*t) >= RATE_WINDOW) {
                taken.pop_front();
            }
            if taken.len() >= most || known.refused.len() >= REFUSED_MAX {
                break;
            }
            taken.push_back(now);
            known.mark = s;
            took = true;
            match self.table.apply(op, &by, ts) {
                Ok(true) => self.touch_by(is_chat(op)),
                Ok(false) => {}
                Err(reason) => {
                    known.refused.insert(s, reason);
                }
            }
        }
        if took || sender.answered.is_none_or(|at| now.saturating_sub(at) + REPEAT_SLACK >= REPEAT) {
            sender.answered = Some(now);
            sender.due = Some(run);
        }
        self.senders.insert(peer.to_string(), sender);
    }

    /// Guest: a log from the host. Returns the own changes it settles.
    pub(crate) fn take_log(&mut self, msg: &JsonValue) -> Vec<Settled> {
        let Some(m) = msg.as_object() else { return Vec::new() };
        let (from, head) = (number(m, "from"), number(m, "head"));
        let whole = self.whole();
        let mut chat = true;
        let mut history = false;
        // The newest word on it, whatever order the logs arrive in.
        if head >= self.table.head {
            let before = self.saved;
            self.saved = m.get("saved").and_then(|s| s.as_bool()).unwrap_or(false);
            // The host's app came after this guest, and with it the saved chat.
            history = self.saved && !before && whole && self.table.chat.is_empty();
        }
        self.table.clear(number(m, "cleared").min(head));
        for e in m.get("list").and_then(|l| l.as_array()).into_iter().flatten() {
            if let Some(e) = e.as_object() {
                chat &= !self.table.receive(e, head);
            }
        }
        self.table.trim_gone();
        if history && let (Some(read), Some((last, _))) = (&mut self.read, self.table.chat.last_key_value()) {
            *read = (*read).max(*last);
        }
        if from <= self.have {
            self.have = self.have.max(head);
        }
        self.table.head = self.table.head.max(self.have);
        if let Some((run, mark, refused)) = receipt(m, &self.peer)
            && run == self.run
        {
            for p in self.pending.iter_mut().filter(|p| p.s <= mark) {
                p.answer.get_or_insert((head, refused.get(&p.s).copied()));
            }
        }
        // Only once the confirmed change itself is here, or it would vanish from
        // the writer's screen in between.
        let mut settled = Vec::new();
        for p in std::mem::take(&mut self.pending) {
            match p.answer {
                Some((head, reason)) if head <= self.have => settled.push(Settled { op: p.op, reason }),
                _ => self.pending.push_back(p),
            }
        }
        for s in settled.iter().filter(|s| s.reason.is_none()) {
            self.announce_note(&s.op);
        }
        chat &= whole == self.whole() && settled.iter().all(|s| is_chat(&s.op));
        self.touch_by(chat);
        settled
    }

    /// The next message to publish, if one is due.
    pub(crate) fn outgoing(&mut self, now: u64) -> Option<JsonValue> {
        match self.part {
            Part::Alone => None,
            Part::Guest => self.next_ops(now),
            Part::Host => self.next_log(now),
        }
    }

    fn next_ops(&mut self, now: u64) -> Option<JsonValue> {
        if !self.waiting() || (!self.fresh && now.saturating_sub(self.sent_at) < REPEAT) {
            return None;
        }
        self.fresh = false;
        self.sent_at = now;
        let mut room = OPS_BYTES - 100;
        let mut list = Vec::new();
        for p in &self.pending {
            let size = json!(p.op).to_string().len() + 1;
            if size > room {
                break;
            }
            room -= size;
            list.push(json!(p.op));
        }
        Some(json!({ "k": "ops", "run": self.run.to_string(), "list": list }))
    }

    fn log(&self, from: u64, res: Obj) -> JsonValue {
        json!({
            "k": "log",
            "from": from,
            "head": self.table.head,
            "cleared": self.table.cleared,
            "saved": self.saved,
            "list": self.table.since(from),
            "res": res,
        })
    }

    fn next_log(&mut self, now: u64) -> Option<JsonValue> {
        let head = self.table.head;
        if self.heads.back().is_none_or(|(_, h)| *h != head) {
            self.heads.push_back((now, head));
        }
        while self.heads.get(1).is_some_and(|(at, _)| at + BEHIND <= now) {
            self.heads.pop_front();
        }
        let past = self.heads.front().filter(|(at, _)| at + BEHIND <= now).map_or(0, |(_, h)| *h);

        let mut res = Obj::new();
        for (peer, sender) in &mut self.senders {
            if let Some(run) = sender.due.take()
                && let Some(r) = sender.runs.iter().find(|r| r.run == run)
            {
                let refused: Vec<JsonValue> = r.refused.iter().map(|(s, why)| json!([s, why])).collect();
                res.insert(peer.clone(), json!([run.to_string(), r.mark, refused]));
            }
        }
        if head > self.published || !res.is_empty() {
            let from = std::mem::replace(&mut self.published, head);
            return Some(self.log(from, res));
        }

        if self.repaired.is_some_and(|at| now.saturating_sub(at) < REPEAT) {
            return None;
        }
        let behind = |g: &Guest| g.have < past && g.next <= now;
        let low = self.guests.values().filter(|g| behind(g)).map(|g| g.have).min()?;
        self.repaired = Some(now);
        for g in self.guests.values_mut().filter(|g| behind(g)) {
            // Only who got the last repair gets the next one as quickly.
            g.wait = if g.have < g.tried { (g.wait * 2).min(REPAIR_MAX_WAIT) } else { REPEAT };
            g.tried = head;
            g.next = now + g.wait;
        }
        Some(self.log(low, res))
    }

    /// Own unconfirmed words as (kind, id, text), oldest first; a corrected text
    /// counts with the note it belongs to.
    pub(crate) fn unsent(&self) -> Vec<(&'static str, String, String)> {
        let mut out: Vec<(&str, String, String)> = Vec::new();
        for p in &self.pending {
            let (id, words) = (text(&p.op, "id"), text(&p.op, "text").to_string());
            let kind = match text(&p.op, "op") {
                "say" => "say",
                "add" => "add",
                "text" => "text",
                "del" => {
                    out.retain(|(_, known, _)| known != id);
                    continue;
                }
                _ => continue,
            };
            match out.iter_mut().find(|(_, known, _)| known == id) {
                Some(line) => line.2 = words,
                None => out.push((kind, id.into(), words)),
            }
        }
        // The host's answer may be missing while the words themselves are here.
        out.retain(|(_, id, words)| !self.arrived(id, words));
        out
    }

    /// The host has these words of this user's.
    pub(crate) fn arrived(&self, id: &str, words: &str) -> bool {
        self.table.find(id).is_some_and(|e| text(e, "who") == self.me && text(e, "text") == words)
    }

    /// This note is here, or on its way to the host.
    pub(crate) fn has_note(&self, id: &str) -> bool {
        self.table.notes.contains_key(id)
            || self.pending.iter().any(|p| text(&p.op, "op") == "add" && text(&p.op, "id") == id)
    }

    /// The project has these words, and here they have been corrected since, or the
    /// note thrown away, without an answer from the host yet.
    pub(crate) fn outdated(&self, op: &JsonValue) -> bool {
        let mut own = self
            .pending
            .iter()
            .filter(|p| matches!(text(&p.op, "op"), "add" | "text" | "del") && p.op["id"] == op["id"])
            .map(|p| text(&p.op, "text"));
        own.any(|words| op["text"] == words) && own.last().is_some_and(|words| op["text"] != words)
    }

    /// Host: the project has a saved chat, which is neither shown nor sent, but in
    /// the file.
    pub(crate) fn stored_unseen(&self) -> bool {
        self.part == Part::Host && self.save == Some(false) && !self.found.is_empty()
    }

    /// Don't send these words after all.
    pub(crate) fn withdraw(&mut self, id: &str) {
        self.pending.retain(|p| text(&p.op, "id") != id);
        self.touch();
    }

    pub(crate) fn messages(&self) -> Vec<JsonValue> {
        self.table.chat.values().map(|m| json!(m)).collect()
    }

    pub(crate) fn pending_messages(&self) -> Vec<JsonValue> {
        self.pending
            .iter()
            .filter(|p| text(&p.op, "op") == "say" && !self.arrived(text(&p.op, "id"), text(&p.op, "text")))
            .map(|p| json!({ "id": p.op["id"], "ts": p.ts, "text": p.op["text"] }))
            .collect()
    }

    /// The notes as this user sees them, own changes on their way included.
    pub(crate) fn notes(&self) -> Vec<Obj> {
        let waiting: HashSet<&str> = self
            .pending
            .iter()
            .filter(|p| matches!(text(&p.op, "op"), "add" | "text"))
            .map(|p| text(&p.op, "id"))
            .collect();
        let mut list: Vec<Obj> = if self.pending.is_empty() {
            self.table.notes.values().cloned().collect()
        } else {
            self.view().notes.into_values().collect()
        };
        let me = self.author("", "");
        for e in &mut list {
            let (mine, pending) = (me.wrote(e), waiting.contains(text(e, "id")));
            e.insert("mine".into(), json!(mine));
            e.insert("pending".into(), json!(pending));
        }
        list.sort_by_key(|e| number(e, "n"));
        list
    }

    /// What this user has written since the table was `before`, as changes. Only
    /// words: where a note hangs may be an item that exists in this copy alone.
    pub(crate) fn written_since(&self, before: &Talk) -> Vec<JsonValue> {
        let mut own: Vec<&Obj> = self.table.notes.values().filter(|e| text(e, "who") == self.me).collect();
        own.sort_by_key(|e| number(e, "n"));
        own.into_iter()
            .filter_map(|e| match before.table.notes.get(text(e, "id")) {
                None => Some(json!({ "op": "add", "id": e["id"], "text": e["text"], "place": e["place"] })),
                Some(old) if old["text"] != e["text"] => {
                    Some(json!({ "op": "text", "id": e["id"], "text": e["text"] }))
                }
                Some(_) => None,
            })
            .collect()
    }

    /// `self` for a project that was closed and is `open` again: with that only
    /// `written` counts as written since, and what is done from here on.
    pub(crate) fn opened_again(&self, open: &Talk, written: &[JsonValue]) -> Talk {
        let mut t = open.left_alone();
        for id in written.iter().filter_map(|op| op["id"].as_str()) {
            match self.table.notes.get(id) {
                Some(old) => t.table.notes.insert(id.into(), old.clone()),
                None => t.table.notes.remove(id),
            };
        }
        t
    }

    /// Everything the extension draws and writes into the project.
    pub(crate) fn poll(&self, key: &str) -> JsonValue {
        let whole = self.whole();
        let notes: Obj = self.table.notes.iter().map(|(id, e)| (id.clone(), json!(note_value(e)))).collect();
        let mut gone: Vec<&String> = self.table.gone.keys().collect();
        gone.sort();
        let save = if self.part == Part::Host { self.save } else { None };
        let chat: Obj = if save == Some(true) {
            self.table.chat.values().flat_map(message_values).map(|(k, v)| (k, json!(v))).collect()
        } else {
            Obj::new()
        };
        json!({
            "rev": self.rev,
            "key": key,
            "complete": whole,
            "write": self.takes_notes(),
            "waiting": self.waiting(),
            "notes": if whole { self.notes() } else { Vec::new() },
            "store": {
                "notes": if whole { notes } else { Obj::new() },
                "gone": if whole { gone } else { Vec::new() },
            },
            "chat": { "save": save, "store": chat, "gone": self.removed },
        })
    }
}

/// `peer`'s receipt in a log: the run it is for, the last change it covers and
/// what was refused.
fn receipt(log: &Obj, peer: &str) -> Option<(u64, u64, HashMap<u64, Reason>)> {
    let r = log.get("res")?.get(peer)?.as_array()?;
    let run = r.first()?.as_str()?.parse().ok()?;
    let refused = r
        .get(2)
        .and_then(|l| l.as_array())
        .into_iter()
        .flatten()
        .filter_map(|e| Some((e.get(0)?.as_u64()?, reason_from(e.get(1)?.as_str()?))))
        .collect();
    Some((run, r.get(1)?.as_u64()?, refused))
}

#[cfg(test)]
#[path = "talk_tests.rs"]
mod tests;
