//! Where this process keeps its chat and notes between the network task, the
//! extension and the ReaMesh app: the running or last session's table (it
//! outlives the session handle, so an automatic rejoin goes on with it), the
//! open project's notes without a session, what couldn't be sent, and the two
//! frames the control server shows of it.

use std::collections::HashMap;
use std::sync::{Arc, LazyLock, Mutex, MutexGuard};
use std::time::Instant;

use serde_json::{Value as JsonValue, json};

use crate::limits::shows_something;
use crate::talk::{Obj, Part, Settled, Talk, changed, id_ok};

/// Lines kept that couldn't be sent; the oldest go first.
const UNSENT_MAX: usize = 200;
/// Remembered labels of note places.
const LABELS_MAX: usize = 5_000;

/// One session's table.
pub(crate) struct Session {
    pub id: String,
    name: String,
    /// The own install id in it: tests run several people in one process.
    peer: String,
    /// The host's. Anybody can announce a session under this one's id.
    host: String,
    /// The project it is about, as the extension names it; "" = the session id
    /// stands in.
    key: Mutex<String>,
    talk: Mutex<Talk>,
}

impl Session {
    pub(crate) fn talk(&self) -> MutexGuard<'_, Talk> {
        self.talk.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// Which session it is. Its id alone can be announced by anybody.
    fn which(&self) -> [&str; 3] {
        [&self.id, &self.peer, &self.host]
    }

    fn key(&self) -> String {
        let key = self.key.lock().unwrap().clone();
        if key.is_empty() { self.id.clone() } else { key }
    }

    /// The chat as the app gets it.
    pub(crate) fn chat(&self) -> JsonValue {
        let t = self.talk();
        json!({
            "type": "chat",
            "key": self.id,
            "me": t.me(),
            "live": t.chat_live(),
            "host": false,
            "host_old": t.host_old(),
            "saved": t.saved(),
            "read": t.read(),
            "old": t.old(),
            "items": t.messages(),
            "pending": t.pending_messages(),
            "unsent": [],
        })
    }
}

struct Desk {
    /// The open project without a session; its key is "" when there is none.
    open: Talk,
    open_key: String,
    left: Option<Left>,
    /// The running session, or the last one until its chat is closed.
    last: Option<Arc<Session>>,
    /// `last` has a session handle.
    running: bool,
    unsent: Vec<JsonValue>,
    /// "Save the chat in the project", once the app has said so.
    save: Option<bool>,
    /// Where the extension has placed the notes: id -> `{"pos","label","free"}`.
    places: Obj,
    labels: HashMap<String, String>,
}

/// The project of the last session since it was left, for telling what was written
/// into it. It outlives that session's chat.
struct Left {
    session: [String; 3],
    key: String,
    /// Its notes at that moment; None = the table wasn't whole, so what its file
    /// says counts.
    notes: Option<Talk>,
    /// What was written, as changes, while another project is the open one.
    written: Vec<JsonValue>,
    /// Its tab is gone, and `written` is what its file has.
    closed: bool,
}

impl Left {
    fn written(&self, open: &Talk, open_key: &str) -> Vec<JsonValue> {
        match &self.notes {
            Some(notes) if !self.closed && self.key == open_key => open.written_since(notes),
            _ => self.written.clone(),
        }
    }

    /// Its project opened again after its tab was gone, whatever its file is called
    /// by now: from here on that one counts. A copy without the words written there
    /// is another one.
    fn opened(&mut self, open: &Talk, open_key: &str) {
        let has = |op: &JsonValue| open.arrived(op["id"].as_str().unwrap_or(""), op["text"].as_str().unwrap_or(""));
        if let Some(notes) = self.notes.as_ref().filter(|n| self.closed && n.project() == open.project())
            && self.written.iter().all(has)
        {
            self.notes = Some(notes.opened_again(open, &self.written));
            self.key = open_key.into();
            self.closed = false;
        } else if self.notes.is_none() && self.key == open_key {
            self.notes = Some(open.left_alone());
        }
    }
}

static DESK: LazyLock<Mutex<Desk>> = LazyLock::new(|| {
    Mutex::new(Desk {
        open: Talk::alone("", "", None, None),
        open_key: String::new(),
        left: None,
        last: None,
        running: false,
        unsent: Vec::new(),
        save: None,
        places: Obj::new(),
        labels: HashMap::new(),
    })
});

/// Locked before any session's table, never while one is held.
fn desk() -> MutexGuard<'static, Desk> {
    DESK.lock().unwrap_or_else(|e| e.into_inner())
}

/// Milliseconds on a clock that only goes forward.
pub(crate) fn now() -> u64 {
    static START: LazyLock<Instant> = LazyLock::new(Instant::now);
    START.elapsed().as_millis() as u64
}

fn random_run() -> u64 {
    let mut b = [0u8; 8];
    match getrandom::fill(&mut b) {
        Ok(()) => u64::from_le_bytes(b),
        Err(_) => crate::unix_ms_now(),
    }
}

impl Desk {
    /// Take `s` as the running session; what the one before it still had to send
    /// is not sent.
    fn enter(&mut self, s: Arc<Session>) -> Arc<Session> {
        if self.last.as_ref().is_some_and(|l| !Arc::ptr_eq(l, &s)) {
            self.close();
        }
        if self.left.as_ref().is_some_and(|l| l.session != s.which()) {
            self.left = None;
        }
        self.last = Some(s.clone());
        self.running = true;
        changed();
        s
    }

    fn close(&mut self) {
        let lines = self.waiting();
        if let Some(l) = self.last.take() {
            for (kind, id, text) in lines {
                self.not_sent(&l.name, kind, &id, &text, "over");
            }
        }
        self.running = false;
        changed();
    }

    /// Words on their way in `last`. A note that was corrected after the session is
    /// in the project instead.
    fn waiting(&self) -> Vec<(&'static str, String, String)> {
        let Some(last) = &self.last else { return Vec::new() };
        let t = last.talk();
        let mut there = self.left.as_ref().map_or_else(Vec::new, |l| l.written(&self.open, &self.open_key));
        there.retain(|op| !t.outdated(op));
        let mut lines = t.unsent();
        lines.retain(|(_, id, _)| there.iter().all(|op| op["id"] != id.as_str()));
        lines
    }

    fn line(&self, session: &str, kind: &str, id: &str, text: &str, reason: &str) -> JsonValue {
        let mut u = json!({ "id": id, "kind": kind, "text": text, "session": session, "reason": reason });
        if let Some(label) = self.labels.get(id) {
            u["label"] = json!(label);
        }
        u
    }

    fn not_sent(&mut self, session: &str, kind: &str, id: &str, text: &str, reason: &str) {
        let line = self.line(session, kind, id, text, reason);
        put_line(&mut self.unsent, line);
        if self.unsent.len() > UNSENT_MAX {
            self.unsent.remove(0);
        }
        changed();
    }

    /// The words of a change that was refused, if it has any.
    fn refused(&mut self, session: &str, op: &JsonValue, reason: &str) {
        let get = |k: &str| op[k].as_str().unwrap_or("");
        if matches!(get("op"), "say" | "add" | "text") && shows_something(get("text")) {
            self.not_sent(session, get("op"), get("id"), get("text"), shown(reason));
        }
    }

    /// Make an own change in a session, or in the open project without one. False =
    /// refused at once; its words are not lost: the session may have ended, or
    /// somebody else been faster, while they were typed.
    fn own(&mut self, s: Option<&Arc<Session>>, op: JsonValue) -> bool {
        let (made, session) = match s {
            Some(s) => (own(&mut s.talk(), op.clone()), s.name.as_str()),
            None => (own(&mut self.open, op.clone()), ""),
        };
        if let Err(reason) = made {
            self.refused(session, &op, reason);
        } else if s.is_none() && op["op"] == "del" {
            self.withdraw(&op);
        }
        made.is_ok()
    }

    /// The last session doesn't get what still waits there for this note.
    fn withdraw(&self, op: &JsonValue) {
        if let Some(l) = &self.last {
            l.talk().withdraw(op["id"].as_str().unwrap_or(""));
        }
    }

    /// The "not sent" lines of these kinds; what still waits in a session that
    /// isn't running is among them.
    fn unsent_lines(&self, chat: bool) -> Vec<JsonValue> {
        let mut out = self.unsent.clone();
        if let Some(l) = self.last.as_ref().filter(|l| !l.talk().chat_live()) {
            for (kind, id, text) in self.waiting() {
                put_line(&mut out, self.line(&l.name, kind, &id, &text, "over"));
            }
        }
        out.retain(|u| (u["kind"] == "say") == chat);
        out
    }

    /// The table notes are read from and written to right now, with its key.
    fn notes<T>(&mut self, f: impl FnOnce(&mut Talk, &str) -> T) -> T {
        match &self.last {
            Some(l) if self.running => f(&mut l.talk(), &l.key()),
            _ => f(&mut self.open, &self.open_key),
        }
    }

    fn chat_frame(&self) -> JsonValue {
        let unsent = self.unsent_lines(true);
        let Some(l) = &self.last else {
            return json!({
                "type": "chat", "key": "", "me": "", "live": false, "host": false, "host_old": false,
                "saved": false, "stored": false, "read": 0, "old": [], "items": [], "pending": [], "unsent": unsent,
            });
        };
        let mut frame = l.chat();
        frame["host"] = json!(self.running && l.talk().part() == Part::Host);
        frame["stored"] = json!(self.running && l.talk().stored_unseen());
        frame["unsent"] = json!(unsent);
        frame
    }

    fn notes_frame(&mut self) -> JsonValue {
        let unsent = self.unsent_lines(false);
        let places = std::mem::take(&mut self.places);
        let frame = self.notes(|t, key| {
            let mut items = t.notes();
            for e in &mut items {
                let place = places.get(e["id"].as_str().unwrap_or(""));
                let at = |k: &str| place.and_then(|p| p.get(k)).cloned();
                e.insert("pos".into(), at("pos").unwrap_or(JsonValue::Null));
                e.insert("label".into(), at("label").unwrap_or(json!("")));
                e.insert("free".into(), at("free").unwrap_or(json!(e["place"].get("item").is_none())));
            }
            json!({
                "type": "notes",
                "key": key,
                "me": t.me(),
                "live": !key.is_empty() && t.notes_live(),
                "write": t.takes_notes(),
                "host": t.boss(),
                "items": items,
                "unsent": unsent,
            })
        });
        self.places = places;
        frame
    }
}

/// Add a "not sent" line; there is one per message or note. A corrected text
/// belongs to the one that didn't get through, for the reason that one has.
fn put_line(lines: &mut Vec<JsonValue>, line: JsonValue) {
    match lines.iter_mut().find(|u| u["id"] == line["id"]) {
        Some(u) if u["kind"] != "text" => u["text"] = line["text"].clone(),
        Some(u) => *u = line,
        None => lines.push(line),
    }
}

/// The control server's `chat` and `notes` frames.
pub(crate) fn frames() -> [String; 2] {
    let mut d = desk();
    [d.chat_frame().to_string(), d.notes_frame().to_string()]
}

/// A session just started hosting the open project.
pub(crate) fn host(id: &str, name: &str, peer: &str) -> Arc<Session> {
    let mut d = desk();
    let project = if d.open.project().is_empty() { id } else { d.open.project() };
    let talk = Talk::host(&d.open, project, peer, d.save);
    let key = d.open_key.clone();
    d.enter(new_session(id, name, peer, peer, &key, talk))
}

/// `host` has let us into a session. `before` is what this handle was in.
/// Back in the same one, everything goes on where it stopped.
pub(crate) fn join(
    id: &str,
    name: &str,
    peer: &str,
    host: &str,
    project: Option<&str>,
    before: Option<Arc<Session>>,
) -> Arc<Session> {
    let mut d = desk();
    let same = |s: &&Arc<Session>| s.which() == [id, peer, host];
    let s = match before.as_ref().filter(same).or(d.last.as_ref().filter(same)) {
        Some(s) => {
            s.key.lock().unwrap().clear();
            s.talk().back();
            s.clone()
        }
        None => new_session(id, name, peer, host, "", Talk::guest(project.unwrap_or(id), peer, random_run())),
    };
    d.enter(s)
}

fn new_session(id: &str, name: &str, peer: &str, host: &str, key: &str, talk: Talk) -> Arc<Session> {
    Arc::new(Session {
        id: id.into(),
        name: name.into(),
        peer: peer.into(),
        host: host.into(),
        key: Mutex::new(key.into()),
        talk: Mutex::new(talk),
    })
}

/// The session handle is going. The notes stay with the project that is open.
pub(crate) fn leave(s: &Arc<Session>) {
    let mut d = desk();
    s.talk().see(false, &[]);
    if !d.running || !d.last.as_ref().is_some_and(|l| Arc::ptr_eq(l, s)) {
        return;
    }
    d.running = false;
    // Without a key its project wasn't open yet, and nothing has changed for it.
    let key = s.key.lock().unwrap().clone();
    if !key.is_empty() {
        let whole = s.talk().whole();
        if whole {
            d.open = s.talk().left_alone().also(crate::install_ids());
            d.open_key = key.clone();
        }
        let notes = whole.then(|| s.talk().left_alone());
        d.left = Some(Left { session: s.which().map(Into::into), key, notes, written: Vec::new(), closed: false });
    }
    changed();
}

/// A log has arrived, with the host's answers to these own changes; what it
/// refused is not sent.
pub(crate) fn settled(s: &Arc<Session>, list: Vec<Settled>) {
    let mut d = desk();
    let before = d.unsent.len();
    for one in list {
        let op = JsonValue::Object(one.op);
        match one.reason {
            // Its writer has thrown the note away, sent or not.
            None | Some("gone") if op["op"] == "del" => d.unsent.retain(|u| u["id"] != op["id"]),
            Some(reason) => d.refused(&s.name, &op, reason),
            None => {}
        }
    }
    // What seemed lost can turn up after all, also in the next session of the same
    // project.
    let t = s.talk();
    d.unsent.retain(|u| !t.arrived(u["id"].as_str().unwrap_or(""), u["text"].as_str().unwrap_or("")));
    if d.unsent.len() != before {
        changed();
    }
}

/// The reasons the app has words for.
fn shown(reason: &str) -> &str {
    match reason {
        "form" => "size",
        "op" => "rights",
        r => r,
    }
}

fn own(t: &mut Talk, op: JsonValue) -> Result<(), &'static str> {
    let JsonValue::Object(op) = op else { return Err("form") };
    let (name, color) = crate::PROFILE.lock().unwrap().clone();
    t.own(op, &name, &color, crate::unix_ms_now(), || crate::random_hex(16))
}

// ---------- the extension ----------

/// The open project's notes and saved chat, as they are in its ext state. With a
/// running session only the project's key is taken.
pub(crate) fn load(s: Option<&Arc<Session>>, v: &JsonValue) {
    let get = |k: &str| v.get(k).and_then(|x| x.as_str()).unwrap_or("");
    let mut d = desk();
    match s {
        Some(s) => {
            *s.key.lock().unwrap() = get("key").into();
            s.talk().touch();
            // Back in the session. What was written into the project while it was
            // away isn't in the host's version that is open now.
            if let Some(left) = d.left.take()
                && s.talk().part() == Part::Guest
            {
                let mut written = left.written(&d.open, &d.open_key);
                written.retain(|op| !s.talk().outdated(op));
                for mut op in written {
                    if op["op"] == "add" && s.talk().has_note(op["id"].as_str().unwrap_or("")) {
                        op["op"] = json!("text"); // on its way there already, corrected since
                    }
                    d.own(Some(s), op);
                }
            }
        }
        None => {
            let pid = if id_ok(get("pid")) { get("pid") } else { "" };
            let mut left = d.left.take();
            if let Some(l) = &mut left {
                l.written = l.written(&d.open, &d.open_key);
            }
            d.open = Talk::alone(pid, &crate::install_id(), v.get("notes"), v.get("chat")).also(crate::install_ids());
            d.open_key = get("key").into();
            if let Some(l) = &mut left {
                l.opened(&d.open, &d.open_key);
            }
            d.left = left;
        }
    }
    changed();
}

/// What `reamesh_notes_poll` returns: "" when nothing changed since `rev`.
pub(crate) fn poll(s: Option<&Arc<Session>>, rev: u64) -> String {
    let d = desk();
    let answer = |t: &Talk, key: &str| if t.rev() == rev { JsonValue::Null } else { t.poll(key) };
    let mut v = match s {
        Some(s) => answer(&s.talk(), &s.key()),
        None => answer(&d.open, &d.open_key),
    };
    if v.is_null() {
        return String::new();
    }
    // The setting counts for every project that is open, those hosted earlier too.
    v["chat"]["save"] = json!(d.save);
    v.to_string()
}

/// A project's tab is gone, or something else was opened in it: `v` has its key and
/// the notes in its file, none when nobody has saved it since the session. What
/// isn't in there was thrown away.
fn gone(d: &mut Desk, v: &JsonValue) {
    let Some(l) = d.left.as_mut().filter(|l| v["key"] == l.key.as_str()) else { return };
    if let Some(before) = &l.notes {
        l.written =
            Talk::alone(before.project(), &crate::install_id(), v.get("notes"), None).written_since(before);
    }
    l.closed = true;
    changed();
}

/// One change made in REAPER. False = refused at once. `closed` in it: the project
/// it was written for isn't open any more, so its words are only kept. `gone` is no
/// change: see there.
pub(crate) fn change(s: Option<&Arc<Session>>, op: JsonValue) -> bool {
    let mut d = desk();
    if op["op"] == "gone" {
        gone(&mut d, &op);
        return true;
    }
    if op["closed"] == true {
        d.withdraw(&op); // these words are the newer ones
        d.refused(s.map_or("", |s| s.name.as_str()), &op, "closed");
        return false;
    }
    // Without a session there are notes, and nobody to talk to.
    (s.is_some() || (!d.open_key.is_empty() && op["op"] != "say")) && d.own(s, op)
}

/// Where the notes are in the song, for the app.
pub(crate) fn set_places(v: JsonValue) {
    let JsonValue::Object(places) = v else { return };
    let mut d = desk();
    if d.labels.len() > LABELS_MAX {
        d.labels.clear();
    }
    for (id, place) in &places {
        if let Some(label) = place.get("label").and_then(|l| l.as_str()) {
            d.labels.insert(id.clone(), label.into());
        }
    }
    d.places = places;
    changed();
}

// ---------- the app ----------

/// A command from the app, if it is one of these. True = dealt with; false = the
/// extension's. One made under another project or session than the current one is
/// dropped.
pub(crate) fn command(cmd: &str, v: &JsonValue) -> bool {
    let get = |k: &str| v.get(k).and_then(|x| x.as_str()).unwrap_or("");
    let on = |k: &str| v.get(k).and_then(|x| x.as_bool()).unwrap_or(false);
    let mut d = desk();
    let chat = d.last.clone().filter(|l| l.id == get("key"));
    let notes_key = d.notes(|_, key| key.to_string());
    let notes = !notes_key.is_empty() && notes_key == get("key");
    match cmd {
        "chat_send" => {
            if let Some(l) = chat {
                d.own(Some(&l), json!({ "op": "say", "id": get("id"), "text": get("text") }));
            }
        }
        "chat_read" => {
            if let Some(l) = chat {
                l.talk().mark_read(v.get("n").and_then(|n| n.as_u64()).unwrap_or(0));
            }
        }
        "chat_clear" => {
            if let Some(l) = chat.filter(|l| d.running && l.talk().boss()) {
                let _ = own(&mut l.talk(), json!({ "op": "clear" }));
            }
        }
        "chat_forget" => {
            if let Some(l) = chat.filter(|_| d.running) {
                l.talk().forget_saved();
            }
        }
        "chat_close" => {
            if chat.is_some() && !d.running {
                d.close();
            }
        }
        "note_done" if notes => {
            let op = json!({ "op": "done", "id": get("id"), "done": on("done") });
            let _ = d.notes(|t, _| own(t, op));
        }
        "note_delete" if notes => {
            let s = d.last.clone().filter(|_| d.running);
            for id in v.get("ids").and_then(|l| l.as_array()).into_iter().flatten() {
                d.own(s.as_ref(), json!({ "op": "del", "id": id }));
            }
        }
        "unsent_drop" => {
            let id = get("id");
            d.unsent.retain(|u| u["id"] != id);
            if let Some(l) = d.last.clone().filter(|l| !l.talk().chat_live()) {
                l.talk().withdraw(id);
            }
            changed();
        }
        "set_chat_save" => {
            let before = d.save.replace(on("on"));
            if let Some(l) = d.last.clone().filter(|_| d.running) {
                // Switched off by hand, not said again by an app that has just started.
                if before == Some(true) && !on("on") && on("forget") {
                    l.talk().forget_saved();
                }
                l.talk().set_save(d.save);
                l.talk().touch();
            }
            d.open.touch();
        }
        "note_done" | "note_delete" => {}
        "note_begin" | "note_jump" | "note_edit" | "note_move" | "note_move_back" => return !notes,
        _ => return false,
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::talk::{MAX_NOTES, Seen};

    const PROJECT: &str = "0123456789abcdef0123456789abcdef";

    /// The one this user's notes in an open project are told by.
    fn me() -> String {
        crate::install_id()
    }

    fn id(n: usize) -> String {
        format!("{n:032x}")
    }

    fn say(n: usize, text: &str) -> JsonValue {
        json!({ "op": "say", "id": id(n), "text": text })
    }

    fn add(n: usize, text: &str) -> JsonValue {
        json!({ "op": "add", "id": id(n), "text": text, "place": { "t": 1.0, "q": 2.0 } })
    }

    fn new_text(n: usize, text: &str) -> JsonValue {
        json!({ "op": "text", "id": id(n), "text": text })
    }

    fn unsent(chat: bool) -> JsonValue {
        json!(desk().unsent_lines(chat))
    }

    /// The desk is one per process: a test has it to itself, empty.
    fn alone() -> MutexGuard<'static, ()> {
        static ONE: Mutex<()> = Mutex::new(());
        let one = ONE.lock().unwrap_or_else(|e| e.into_inner());
        empty();
        one
    }

    fn empty() {
        let mut d = desk();
        d.close();
        d.left = None;
        d.unsent.clear();
        d.save = None;
        d.open = Talk::alone(PROJECT, &me(), None, None);
        d.open_key = "song".into();
    }

    /// A host outside this desk, and a clock for the messages between the two.
    struct Host {
        talk: Talk,
        now: u64,
    }

    fn seen(peer: &str, t: &Talk) -> Vec<Seen> {
        vec![Seen { peer: peer.into(), name: peer.into(), owner: peer == "host", talk: Some(t.number()), notes: true }]
    }

    impl Host {
        fn new(notes: usize) -> Host {
            let mut open = Talk::alone(PROJECT, "host", None, None);
            (0..notes).for_each(|n| own(&mut open, add(1000 + n, "x")).unwrap());
            Host { talk: Talk::host(&open, PROJECT, "host", Some(false)), now: 100_000 }
        }

        fn lets_in(&mut self, sid: &str) -> Arc<Session> {
            let s = join(sid, "Song", &me(), "host", Some(PROJECT), None);
            self.talks_to(&s);
            s
        }

        /// A few seconds in the session.
        fn talks_to(&mut self, s: &Arc<Session>) {
            for _ in 0..4 {
                self.now += 3000;
                self.is_seen_by(s);
                self.talk.see(true, &seen(&me(), &s.talk()));
                let ops = s.talk().outgoing(self.now);
                if let Some(ops) = ops {
                    self.talk.take_ops(&me(), Some(("Me".into(), "#112233".into())), &ops, self.now, 1000 + self.now);
                }
                if let Some(log) = self.talk.outgoing(self.now) {
                    let list = s.talk().take_log(&log);
                    settled(s, list);
                }
            }
        }

        fn is_seen_by(&self, s: &Arc<Session>) {
            s.talk().see(true, &seen("host", &self.talk));
        }

        fn has(&self, text: &str) -> bool {
            let mut all = self.talk.messages();
            all.extend(self.talk.notes().into_iter().map(JsonValue::Object));
            all.iter().any(|e| e["text"] == text)
        }
    }

    /// An automatic rejoin comes with a new session handle.
    #[test]
    fn a_new_handle_goes_on_where_the_last_one_stopped() {
        let _one = alone();
        let mut host = Host::new(0);
        let first = host.lets_in("sid");
        assert!(change(Some(&first), say(1, "on its way")));
        assert!(change(Some(&first), say(2, "never mind")));
        leave(&first);
        assert_eq!(unsent(true)[0]["reason"], "over", "shown while nobody is there");
        assert!(command("unsent_drop", &json!({ "id": id(2) })));
        // Enter was pressed before the app knew that the host is gone.
        assert!(command("chat_send", &json!({ "key": "sid", "id": id(3), "text": "too late" })));
        assert_eq!(unsent(true).as_array().unwrap().len(), 2);

        let again = join("sid", "Song", &me(), "host", None, None);
        assert!(Arc::ptr_eq(&first, &again));
        host.talks_to(&again);
        assert_eq!(unsent(true), json!([]));
        assert!(host.has("on its way") && host.has("too late") && !host.has("never mind"));

        // Another session: now it is lost for good, and says so.
        assert!(change(Some(&again), say(4, "lost")));
        let other = join("sid2", "Other", &me(), "host", None, None);
        assert!(!Arc::ptr_eq(&again, &other));
        let lines = unsent(true);
        assert_eq!((&lines[0]["session"], &lines[0]["reason"], &lines[1]), (&json!("Song"), &json!("over"), &json!(null)));
        assert_eq!(unsent(false), json!([]));
        assert!(command("unsent_drop", &json!({ "id": id(4) })));
        assert_eq!(unsent(true), json!([]));
    }

    /// A session id is public, and anybody can announce another one under it.
    #[test]
    fn another_host_is_another_session() {
        let _one = alone();
        let first = Host::new(0).lets_in("sid");
        assert!(change(Some(&first), say(1, "for that host")));
        leave(&first);
        let other = join("sid", "Song", &me(), "somebody", None, None);
        assert!(!Arc::ptr_eq(&first, &other));
        assert!(other.talk().unsent().is_empty());
        assert_eq!(unsent(true)[0]["reason"], "over");
    }

    /// While a note is being typed, somebody else can be faster.
    #[test]
    fn a_note_that_is_refused_at_once_is_not_sent() {
        let _one = alone();
        let mut host = Host::new(MAX_NOTES - 2);
        let s = host.lets_in("sid");
        assert!(change(Some(&s), add(1, "mine")));
        host.talks_to(&s);
        own(&mut host.talk, add(2, "the last one that fits")).unwrap();
        own(&mut host.talk, json!({ "op": "del", "id": id(1) })).unwrap();
        own(&mut host.talk, add(3, "again the last one")).unwrap();
        host.talks_to(&s);
        assert!(!change(Some(&s), new_text(1, "mine, corrected")));
        assert!(!change(Some(&s), add(4, "one too many")));
        assert!(!change(Some(&s), new_text(9, " ")), "no words, no line");
        let lines = unsent(false);
        let line = |i: usize| (lines[i]["text"].as_str().unwrap(), lines[i]["reason"].as_str().unwrap());
        assert_eq!((line(0), line(1)), (("mine, corrected", "gone"), ("one too many", "full")));
        assert_eq!(lines.as_array().unwrap().len(), 2);

        // The session has just ended: the note waits for it, like a message.
        let s = Host::new(0).lets_in("sid2");
        s.talk().see(false, &[]);
        assert!(change(Some(&s), add(5, "typed while it ended")));
        leave(&s);
        let last = unsent(false).as_array().unwrap().last().unwrap().clone();
        assert_eq!((&last["text"], &last["reason"]), (&json!("typed while it ended"), &json!("over")));
    }

    #[test]
    fn a_refused_note_keeps_its_reason_and_goes_with_its_writer() {
        let _one = alone();
        let mut host = Host::new(MAX_NOTES - 1);
        let s = host.lets_in("sid");
        own(&mut host.talk, add(1, "faster")).unwrap();
        for op in [add(3, "x"), json!({ "op": "del", "id": id(3) }), add(2, "draft"), new_text(2, "corrected")] {
            // The guest doesn't know yet that there is no room left.
            assert!(change(Some(&s), op));
        }
        host.talks_to(&s);
        let lines = unsent(false);
        assert_eq!(lines.as_array().unwrap().len(), 1, "{lines}");
        assert_eq!((&lines[0]["kind"], &lines[0]["text"], &lines[0]["reason"]), (&json!("add"), &json!("corrected"), &json!("full")));
    }

    /// Refused, and its writer had corrected it before the session was over.
    #[test]
    fn a_note_has_one_line() {
        let _one = alone();
        let mut host = Host::new(MAX_NOTES - 1);
        let s = host.lets_in("sid");
        own(&mut host.talk, add(1, "faster")).unwrap();
        assert!(change(Some(&s), add(2, "draft")));
        let ops = s.talk().outgoing(host.now + 5000).unwrap();
        assert!(change(Some(&s), new_text(2, "corrected")));
        host.talk.take_ops(&me(), Some(("Me".into(), String::new())), &ops, host.now, 1);
        let list = s.talk().take_log(&host.talk.outgoing(host.now + 5000).unwrap());
        settled(&s, list);
        leave(&s);
        let lines = unsent(false);
        assert_eq!((lines.as_array().unwrap().len(), &lines[0]["text"], &lines[0]["reason"]), (1, &json!("corrected"), &json!("full")));
    }

    /// The host took it and was gone before it could say so.
    #[test]
    fn a_line_goes_when_the_words_turn_up() {
        let _one = alone();
        let mut host = Host::new(0);
        let s = host.lets_in("sid");
        assert!(change(Some(&s), add(1, "arrived")));
        assert!(change(Some(&s), add(2, "draft")));
        let ops = s.talk().outgoing(host.now + 5000).unwrap();
        host.talk.take_ops(&me(), Some(("Me".into(), String::new())), &ops, host.now, 1);
        assert!(change(Some(&s), new_text(2, "corrected too late")));
        leave(&s);
        // Hosted again: another session about the same project.
        let open = host.talk.left_alone();
        host.talk = Talk::host(&open, PROJECT, "host", Some(false));
        host.lets_in("sid2");
        let lines = unsent(false);
        assert_eq!((lines.as_array().unwrap().len(), &lines[0]["text"]), (1, &json!("corrected too late")));
    }

    #[test]
    fn what_is_written_during_a_rejoin_goes_along() {
        let _one = alone();
        let mut host = Host::new(0);
        let s = host.lets_in("sid");
        load(Some(&s), &json!({ "key": "copy" }));
        assert!(change(Some(&s), add(1, "before")));
        assert!(change(Some(&s), add(2, "untouched")));
        host.talks_to(&s);
        leave(&s);
        // The copy is the open project now.
        assert!(change(None, add(3, "meanwhile")));
        assert!(change(None, new_text(1, "corrected meanwhile")));
        let again = join("sid", "Song", &me(), "host", None, None);
        assert!(change(None, add(4, "during the download")));
        load(Some(&again), &json!({ "key": "copy as downloaded again" }));
        host.talks_to(&again);
        for words in ["corrected meanwhile", "untouched", "meanwhile", "during the download"] {
            assert!(host.has(words), "{words}");
        }
        assert_eq!(host.talk.notes().len(), 4);
        // Closing the chat takes nothing of it away.
        leave(&again);
        assert!(change(None, add(5, "after closing the chat")));
        assert!(command("chat_close", &json!({ "key": "sid" })));
        let again = join("sid", "Song", &me(), "host", None, None);
        load(Some(&again), &json!({ "key": "downloaded once more" }));
        host.talks_to(&again);
        assert!(host.has("after closing the chat") && again.talk().messages().is_empty());
        // A session that has nothing to do with that project gets none of it.
        leave(&again);
        assert!(change(None, add(6, "stays")));
        assert!(command("chat_close", &json!({ "key": "sid" })));
        let mut next = Host::new(0);
        let other = next.lets_in("sid2");
        load(Some(&other), &json!({ "key": "another project" }));
        next.talks_to(&other);
        assert!(next.talk.notes().is_empty());
    }

    /// The copy as the extension reads it when it comes to the front.
    fn in_front(key: &str, open: &JsonValue) {
        load(None, &json!({ "key": key, "pid": PROJECT, "notes": open["store"]["notes"], "chat": {} }));
    }

    /// Its tab is closed, and `file` is what was saved.
    fn closed(key: &str, file: &JsonValue) {
        assert!(change(None, json!({ "op": "gone", "key": key, "notes": file["store"]["notes"] })));
    }

    fn texts(host: &Host) -> Vec<String> {
        let mut all: Vec<_> =
            host.talk.notes().iter().map(|n| n["text"].as_str().unwrap().to_string()).collect();
        all.sort();
        all
    }

    /// Back in the session, with the host's version open.
    fn back(host: &mut Host) -> Arc<Session> {
        let s = join("sid", "Song", &me(), "host", None, None);
        load(Some(&s), &json!({ "key": "downloaded" }));
        host.talks_to(&s);
        s
    }

    /// In the session with a copy of the project, and out of it again.
    fn away(host: &mut Host) -> JsonValue {
        let s = host.lets_in("sid");
        load(Some(&s), &json!({ "key": "copy" }));
        assert!(change(Some(&s), add(1, "before")));
        host.talks_to(&s);
        leave(&s);
        open_now()
    }

    /// Whoever closes the copy and opens it again goes on in it.
    #[test]
    fn a_copy_opened_again_is_still_the_same_one() {
        let _one = alone();
        let mut host = Host::new(0);
        away(&mut host);
        assert!(change(None, add(2, "saved")));
        assert!(change(None, new_text(1, "corrected and saved")));
        let file = open_now();
        closed("copy", &file);
        in_front("copy again", &file);
        assert!(change(None, add(3, "after opening it again")));
        assert!(change(None, json!({ "op": "del", "id": id(2) })));
        back(&mut host);
        assert_eq!(texts(&host), ["after opening it again", "corrected and saved"]);
        assert_eq!(unsent(false), json!([]));
    }

    /// "Don't save", and saved and closed: the file counts.
    #[test]
    fn what_was_not_saved_was_thrown_away() {
        let _one = alone();
        for (saved, there) in [(false, vec!["before"]), (true, vec!["before", "meanwhile"])] {
            for (again, other) in [(false, false), (true, false), (false, true)] {
                empty();
                let mut host = Host::new(0);
                let mut file = away(&mut host);
                assert!(change(None, add(2, "meanwhile")));
                if saved {
                    file = open_now();
                }
                if other {
                    in_front("other", &json!({}));
                }
                closed("copy", &file);
                if again {
                    in_front("copy again", &file);
                }
                back(&mut host);
                assert_eq!(texts(&host), there, "saved {saved}, opened again {again}, tab behind {other}");
            }
        }
    }

    /// The same project in another file, once beside the copy and once after it.
    #[test]
    fn an_older_copy_takes_nothing_away() {
        let _one = alone();
        let mut host = Host::new(0);
        let old = away(&mut host);
        assert!(change(None, add(2, "saved in the copy")));
        let file = open_now();
        in_front("older", &old);
        assert!(change(None, add(3, "for the older one")));
        closed("copy", &file);
        in_front("older again", &old);
        back(&mut host);
        assert_eq!(texts(&host), ["before", "saved in the copy"]);
    }

    /// An older file has notes the user deleted or corrected in the session.
    #[test]
    fn an_older_file_brings_nothing_back() {
        let _one = alone();
        let mut host = Host::new(0);
        let s = host.lets_in("sid");
        load(Some(&s), &json!({ "key": "copy" }));
        assert!(change(Some(&s), add(1, "deleted")));
        host.talks_to(&s);
        assert!(change(Some(&s), add(2, "draft")));
        host.talks_to(&s);
        let old = json!({ "store": s.talk().poll("")["store"] });
        assert!(change(Some(&s), json!({ "op": "del", "id": id(1) })));
        assert!(change(Some(&s), new_text(2, "corrected")));
        host.talks_to(&s);
        leave(&s);
        // The copy wasn't saved on leaving.
        closed("copy", &json!({}));
        in_front("copy again", &old);
        assert!(change(None, add(3, "new")));
        let file = open_now();
        closed("copy again", &file);
        in_front("copy once more", &file);
        back(&mut host);
        assert_eq!((texts(&host), unsent(false)), (vec!["corrected".into(), "new".into()], json!([])));
    }

    /// Written while the session was away and corrected back in it, which drops
    /// again before the host has answered: the copy still has the older words.
    #[test]
    fn a_correction_is_newer_than_the_copy() {
        let _one = alone();
        for (last, there) in [(new_text(1, "corrected"), vec!["corrected"]), (json!({ "op": "del", "id": id(1) }), vec![])] {
            empty();
            let mut host = Host::new(0);
            let s = host.lets_in("sid");
            load(Some(&s), &json!({ "key": "copy" }));
            host.talks_to(&s);
            leave(&s);
            assert!(change(None, add(1, "first words")));
            let file = open_now();
            let s = join("sid", "Song", &me(), "host", None, None);
            load(Some(&s), &json!({ "key": "copy again" }));
            host.is_seen_by(&s);
            assert!(change(Some(&s), last));
            leave(&s);
            in_front("copy again", &file);
            let waits = unsent(false);
            assert_eq!(waits.as_array().unwrap().iter().map(|u| u["text"].as_str().unwrap()).collect::<Vec<_>>(), there);
            in_front("other", &json!({}));
            back(&mut host);
            assert_eq!((texts(&host), unsent(false)), (there.iter().map(|t| t.to_string()).collect(), json!([])));
        }
    }

    /// Written while the host was gone already, corrected after the session.
    #[test]
    fn a_note_corrected_while_the_session_drops_stays_one() {
        let _one = alone();
        for end in ["back", "over", "deleted", "closed"] {
            empty();
            let mut host = Host::new(0);
            let s = host.lets_in("sid");
            load(Some(&s), &json!({ "key": "copy" }));
            host.talks_to(&s);
            assert!(change(Some(&s), add(1, "A")));
            leave(&s);
            let file = open_now();
            assert_eq!(unsent(false)[0]["text"], "A");
            assert!(change(None, add(1, "AB")));
            assert_eq!(unsent(false), json!([]), "it is in the project now");
            match end {
                "back" => {
                    back(&mut host);
                    assert_eq!(texts(&host), ["AB"]);
                    assert_eq!(unsent(false), json!([]));
                }
                "over" => {
                    assert!(command("chat_close", &json!({ "key": "sid" })));
                    assert_eq!(unsent(false), json!([]));
                    assert_eq!(open_now()["notes"][0]["text"], "AB");
                }
                "deleted" => {
                    assert!(command("note_delete", &json!({ "key": "copy", "ids": [id(1)] })));
                    assert_eq!(unsent(false), json!([]));
                    back(&mut host);
                    assert!(texts(&host).is_empty());
                }
                _ => {
                    // The words are nowhere else then.
                    closed("copy", &file);
                    assert_eq!(unsent(false)[0]["text"], "A");
                }
            }
        }
        empty();
        // Its project was closed while it was being corrected: one line, the new one.
        let s = Host::new(0).lets_in("sid");
        assert!(change(Some(&s), add(1, "A")));
        leave(&s);
        let mut op = add(1, "AB");
        op["closed"] = json!(true);
        assert!(!change(None, op));
        let lines = unsent(false);
        assert_eq!((lines.as_array().unwrap().len(), &lines[0]["text"], &lines[0]["reason"]), (1, &json!("AB"), &json!("closed")));
    }

    /// Host the open project, which has a saved chat.
    fn hosted(sid: &str, chat: &JsonValue) -> Arc<Session> {
        load(None, &json!({ "key": "song", "pid": PROJECT, "notes": {}, "chat": chat }));
        super::host(sid, "Song", &me())
    }

    fn chat_of(s: &Arc<Session>) -> JsonValue {
        serde_json::from_str::<JsonValue>(&poll(Some(s), 0)).unwrap()["chat"].clone()
    }

    fn save_chat(on: bool, by_hand: bool) {
        assert!(command("set_chat_save", &json!({ "on": on, "forget": by_hand })));
    }

    /// What is saved in a project only goes when a person removes it.
    #[test]
    fn a_saved_chat_goes_only_by_hand() {
        let _one = alone();
        desk().save = Some(true);
        let s = hosted("sid", &json!({}));
        s.talk().see(true, &[]);
        assert!(change(Some(&s), say(1, "keep the second verse")));
        let mut file = chat_of(&s)["store"].clone();
        leave(&s);
        file["NEWER_0"] = json!("2:from a newer build");
        let nothing = json!({ "save": false, "store": {}, "gone": [] });
        let keys = json!([format!("{}_0", id(1)), "newer_0"]);

        // Off, said by an app that has just started: with every start, before and
        // while hosting, also when it was on until then and when it never was.
        for before in [None, Some(false), Some(true)] {
            desk().save = before;
            save_chat(false, false);
            let s = hosted("sid2", &file);
            save_chat(false, false);
            save_chat(false, true);
            assert_eq!(chat_of(&s), nothing, "{before:?}");
            assert!(s.talk().messages().is_empty(), "nor is it shown or sent");
            leave(&s);
            let s = hosted("sid3", &file);
            desk().save = Some(true);
            s.talk().set_save(Some(true));
            save_chat(false, false);
            assert_eq!(chat_of(&s), nothing);
            leave(&s);
        }

        // By hand, but nothing is hosted, or as a guest.
        for guest in [false, true] {
            desk().save = Some(true);
            load(None, &json!({ "key": "song", "pid": PROJECT, "notes": {}, "chat": file }));
            let s = guest.then(|| Host::new(0).lets_in("sid4"));
            save_chat(false, true);
            assert_eq!(open_now()["chat"], nothing);
            if let Some(s) = s {
                assert_eq!(chat_of(&s), nothing);
                leave(&s);
            }
            let s = hosted("sid5", &file);
            assert_eq!(chat_of(&s), nothing);
            leave(&s);
        }

        // By hand while hosting: all of it, however often it is asked.
        save_chat(true, true);
        let s = hosted("sid6", &file);
        s.talk().see(true, &[]);
        assert_eq!(chat_of(&s)["store"].as_object().unwrap().len(), 1);
        save_chat(false, true);
        let gone = json!({ "save": false, "store": {}, "gone": keys });
        assert_eq!((chat_of(&s), chat_of(&s)), (gone.clone(), gone));
        assert_eq!(s.talk().messages().len(), 1, "the running chat goes on");
        // On again: what is said here is saved, and stays when an app starts anew.
        save_chat(true, true);
        assert_eq!((&chat_of(&s)["store"].as_object().unwrap().len(), &chat_of(&s)["gone"]), (&1, &json!(["newer_0"])));
        save_chat(false, false);
        assert_eq!(chat_of(&s)["gone"], json!(["newer_0"]));
        // The next project hears nothing of it.
        leave(&s);
        in_front("other", &json!({}));
        assert_eq!(open_now()["chat"], nothing);
        leave(&hosted("sid7", &json!({})));

        // Cleared while it isn't saved.
        let s = hosted("sid8", &file);
        s.talk().see(true, &[]);
        let rev = s.talk().rev();
        assert!(command("chat_clear", &json!({ "key": "sid8" })));
        assert_ne!(poll(Some(&s), rev), "");
        assert_eq!(chat_of(&s), json!({ "save": false, "store": {}, "gone": keys }));
        leave(&s);

        // Only the one from before, which nobody sees.
        let s = hosted("sid9", &file);
        assert!(change(Some(&s), say(2, "said now")));
        let stored = || desk().chat_frame()["stored"].clone();
        assert_eq!(stored(), true);
        assert!(command("chat_forget", &json!({ "key": "sid9" })));
        assert_eq!(stored(), false);
        let gone = chat_of(&s)["gone"].clone();
        assert!(keys.as_array().unwrap().iter().all(|k| gone.as_array().unwrap().contains(k)), "{gone}");
        assert_eq!(s.talk().messages().len(), 1);
        leave(&s);
        // Before the app has said anything.
        desk().save = None;
        assert_eq!(open_now()["chat"]["save"], JsonValue::Null);
    }

    /// The setting is the same for whatever project is open, in a session or not,
    /// and every poll says it: one hosted earlier may still have to be saved.
    #[test]
    fn the_extension_hears_of_every_switch() {
        let _one = alone();
        let guest = Host::new(0).lets_in("sid");
        for s in [Some(&guest), None] {
            let mut rev = 0;
            for on in [true, false, true] {
                save_chat(on, true);
                let v: JsonValue = serde_json::from_str(&poll(s, rev)).unwrap();
                assert_eq!(v["chat"], json!({ "save": on, "store": {}, "gone": [] }));
                rev = v["rev"].as_u64().unwrap();
                assert_eq!(poll(s, rev), "");
            }
        }
    }

    fn open_now() -> JsonValue {
        serde_json::from_str(&poll(None, 0)).unwrap()
    }

    /// Meanwhile the user looks into another project, and writes a note there too.
    #[test]
    fn another_tab_during_a_rejoin_takes_nothing_away() {
        let _one = alone();
        let mut host = Host::new(0);
        let s = host.lets_in("sid");
        load(Some(&s), &json!({ "key": "copy" }));
        assert!(change(Some(&s), add(1, "before")));
        host.talks_to(&s);
        leave(&s);
        assert!(change(None, add(2, "meanwhile")));
        let copy = open_now();
        in_front("other", &json!({}));
        assert!(change(None, add(3, "for the other project")));
        let other = open_now();
        in_front("copy", &copy);
        assert!(change(None, new_text(1, "corrected back in the copy")));
        assert!(change(None, add(4, "back in the copy")));
        in_front("other", &other);

        let again = join("sid", "Song", &me(), "host", None, None);
        load(Some(&again), &json!({ "key": "copy as downloaded again" }));
        host.talks_to(&again);
        let mut there: Vec<_> = host.talk.notes().iter().map(|n| n["text"].as_str().unwrap().to_string()).collect();
        there.sort();
        assert_eq!(there, ["back in the copy", "corrected back in the copy", "meanwhile"]);
    }

    /// The connection is gone again before the host has said what there is.
    #[test]
    fn a_rejoin_that_breaks_off_early_takes_nothing_away() {
        let _one = alone();
        let mut host = Host::new(1);
        let s = host.lets_in("sid");
        load(Some(&s), &json!({ "key": "copy" }));
        leave(&s);
        assert!(change(None, add(1, "the first time")));
        let file = host.talk.poll("");
        let s = join("sid", "Song", &me(), "host", None, None);
        load(Some(&s), &json!({ "key": "second copy" }));
        leave(&s);
        in_front("second copy", &file);
        assert!(change(None, add(2, "the second time")));
        // This one doesn't even get as far as opening the project.
        leave(&join("sid", "Song", &me(), "host", None, None));
        assert!(change(None, add(3, "the third time")));

        let again = join("sid", "Song", &me(), "host", None, None);
        load(Some(&again), &json!({ "key": "third copy" }));
        host.talks_to(&again);
        for words in ["the first time", "the second time", "the third time"] {
            assert!(host.has(words), "{words}");
        }
        assert_eq!(host.talk.notes().len(), 4);
        assert_eq!(unsent(false), json!([]));
    }

    /// Another file was opened over the project a note was being written in.
    #[test]
    fn words_for_a_closed_project_are_kept() {
        let _one = alone();
        let closed = |mut op: JsonValue| {
            op["closed"] = json!(true);
            change(None, op)
        };
        assert!(!closed(add(1, "half a sen")));
        assert!(!closed(add(2, " ")));
        let lines = unsent(false);
        assert_eq!((&lines[0]["text"], &lines[0]["reason"], &lines[1]), (&json!("half a sen"), &json!("closed"), &json!(null)));
        assert_eq!(open_now()["notes"], json!([]), "not in the project that is open now");
    }

    #[test]
    fn a_new_key_is_a_new_revision() {
        let _one = alone();
        let s = Host::new(0).lets_in("sid");
        let rev = s.talk().rev();
        assert_eq!(poll(Some(&s), rev), "");
        load(Some(&s), &json!({ "key": "copy" }));
        assert!(poll(Some(&s), rev).contains("\"key\":\"copy\""));
    }
}
