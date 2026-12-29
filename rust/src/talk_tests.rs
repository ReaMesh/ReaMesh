use super::*;

const PROJECT: &str = "0123456789abcdef0123456789abcdef";
const HOST: &str = "host-peer";
const ITEM: &str = "{0A1B2C3D-0000-4000-8000-00000000000A}";
const TS: u64 = 1_700_000_000_000;

fn id(n: u64) -> String {
    format!("{n:032x}")
}

fn obj(v: JsonValue) -> Obj {
    v.as_object().cloned().unwrap()
}

fn place(t: f64) -> JsonValue {
    json!({ "t": t, "q": t * 2.0, "item": ITEM, "off": 0.5 })
}

fn say(n: u64, text: &str) -> Obj {
    obj(json!({ "op": "say", "id": id(n), "text": text }))
}

fn add(n: u64, text: &str) -> Obj {
    obj(json!({ "op": "add", "id": id(n), "text": text, "place": place(1.0) }))
}

fn on(op: &str, n: u64) -> Obj {
    obj(json!({ "op": op, "id": id(n) }))
}

fn new_text(n: u64, text: &str) -> Obj {
    obj(json!({ "op": "text", "id": id(n), "text": text }))
}

fn tick_off(n: u64, done: bool) -> Obj {
    obj(json!({ "op": "done", "id": id(n), "done": done }))
}

fn own(t: &mut Talk, op: Obj) -> Result<(), Reason> {
    own_at(t, op, TS)
}

fn own_at(t: &mut Talk, op: Obj, ts: u64) -> Result<(), Reason> {
    t.own(op, "Me", "#112233", ts, || PROJECT.into())
}

fn empty() -> Talk {
    Talk::alone(PROJECT, HOST, None, None)
}

fn person() -> Option<(String, String)> {
    Some(("Ben".into(), "#00aa00".into()))
}

fn seen(peer: &str, t: &Talk) -> Seen {
    Seen { peer: peer.into(), name: peer.into(), owner: peer == HOST, talk: Some(t.number()), notes: true }
}

/// A host and guests whose messages all arrive at once; one step is 100 ms.
struct Room {
    host: Talk,
    guests: Vec<Talk>,
    now: u64,
}

fn peer(i: usize) -> String {
    format!("guest-{i}")
}

impl Room {
    fn new(open: &Talk, guests: usize) -> Room {
        let mut r = Room { host: Talk::host(open, PROJECT, HOST, Some(false)), guests: Vec::new(), now: 100_000 };
        (0..guests).for_each(|_| r.join());
        r.run(40);
        r
    }

    fn join(&mut self) {
        let i = self.guests.len();
        self.guests.push(Talk::guest(PROJECT, &peer(i), 7 + i as u64));
    }

    fn see(&mut self) {
        self.now += 100;
        let people: Vec<Seen> = self.guests.iter().enumerate().map(|(i, g)| seen(&peer(i), g)).collect();
        self.host.see(true, &people);
        for g in &mut self.guests {
            g.see(true, &[seen(HOST, &self.host)]);
        }
    }

    fn step(&mut self) -> Vec<Settled> {
        self.see();
        for (i, g) in self.guests.iter_mut().enumerate() {
            if let Some(msg) = g.outgoing(self.now) {
                self.host.take_ops(&peer(i), person(), &msg, self.now, TS);
            }
        }
        let Some(log) = self.host.outgoing(self.now) else { return Vec::new() };
        self.guests.iter_mut().flat_map(|g| g.take_log(&log)).collect()
    }

    fn run(&mut self, steps: usize) -> Vec<Settled> {
        (0..steps).flat_map(|_| self.step()).collect()
    }
}

fn reasons(settled: &[Settled]) -> Vec<Option<Reason>> {
    settled.iter().map(|s| s.reason).collect()
}

fn texts(t: &Talk) -> Vec<String> {
    t.messages().iter().map(|m| m["text"].as_str().unwrap().to_string()).collect()
}

fn note(t: &Talk, n: u64) -> Obj {
    t.table.notes[&id(n)].clone()
}

fn store(t: &Talk) -> JsonValue {
    t.poll("")["store"].clone()
}

/// A raw list of changes with their numbers, as a guest's message.
fn list(run: u64, ops: &[(u64, Obj)]) -> JsonValue {
    let list: Vec<JsonValue> = ops
        .iter()
        .map(|(s, op)| {
            let mut op = op.clone();
            op.insert("s".into(), json!(s));
            json!(op)
        })
        .collect();
    json!({ "k": "ops", "run": run.to_string(), "list": list })
}

// ---------- rights ----------

#[test]
fn a_guests_rights() {
    let mut r = Room::new(&empty(), 2);
    own(&mut r.guests[0], add(1, "first")).unwrap();
    own(&mut r.host, add(2, "from the host")).unwrap();
    r.run(3);
    let g = &mut r.guests[1];
    // Everyone ticks and moves; only the author rewrites, only author or host
    // delete, only the host clears.
    assert_eq!(own(g, new_text(1, "mine now")), Err(RIGHTS));
    assert_eq!(own(g, on("del", 1)), Err(RIGHTS));
    assert_eq!(own(g, obj(json!({ "op": "clear" }))), Err(RIGHTS));
    assert_eq!(own(g, tick_off(1, true)), Ok(()));
    assert_eq!(own(g, obj(json!({ "op": "move", "id": id(1), "place": { "t": 9, "q": 18 } }))), Ok(()));
    r.run(3);
    assert_eq!(note(&r.host, 1)["done"], true);
    assert_eq!(note(&r.host, 1)["place"], json!({ "t": 9.0, "q": 18.0 }));
    assert_eq!(note(&r.host, 1)["who"], json!(who(PROJECT, "guest-0")), "still its author's");

    own(&mut r.guests[0], new_text(1, "better")).unwrap();
    r.run(3);
    assert_eq!(note(&r.guests[1], 1)["text"], "better");
    // The host deletes anybody's, but doesn't rewrite them.
    assert_eq!(own(&mut r.host, new_text(1, "no")), Err(RIGHTS));
    own(&mut r.host, on("del", 1)).unwrap();
    r.run(3);
    assert!(r.guests.iter().all(|g| !g.table.notes.contains_key(&id(1))));
}

#[test]
fn the_host_judges_what_a_changed_client_sends() {
    let mut r = Room::new(&empty(), 1);
    own(&mut r.host, add(1, "the host's")).unwrap();
    let ops = [
        (1, new_text(1, "taken over")),
        (2, on("del", 1)),
        (3, obj(json!({ "op": "clear" }))),
        (4, obj(json!({ "op": "say", "id": "../../x", "text": "bad id" }))),
        (5, obj(json!({ "op": "add", "id": id(5), "text": "no place" }))),
        (6, obj(json!({ "op": "add", "id": id(6), "text": "x", "place": { "t": 1, "q": 1, "item": "C:\\x" } }))),
        (7, on("done", 1)),
        (8, on("explode", 1)),
        (9, new_text(77, "never was")),
        (10, say(10, "x\u{0}\n")),
        // Names and authors in a change don't count.
        (11, obj(json!({ "op": "say", "id": id(11), "text": "hi", "who": "aaaa", "name": "Host", "n": 99, "ts": 1 }))),
    ];
    r.host.take_ops("guest-0", person(), &list(1, &ops), r.now, TS);
    let log = r.host.outgoing(r.now).unwrap();
    assert_eq!(
        log["res"]["guest-0"],
        json!(["1", 11, [
            [1, "rights"], [2, "rights"], [3, "rights"], [4, "form"], [5, "form"], [6, "form"],
            [7, "form"], [8, "op"], [9, "gone"]
        ]]),
    );
    let m = r.host.messages();
    assert_eq!(m.len(), 2);
    assert_eq!(m[0]["text"], "x\n");
    assert_eq!(m[1]["who"], json!(who(PROJECT, "guest-0")));
    assert_eq!(m[1]["name"], "Ben");
    assert_eq!(m[1]["ts"].as_u64().unwrap() / 1000, TS / 1000);
    assert_eq!(note(&r.host, 1)["text"], "the host's");
}

#[test]
fn alone_everything_may_go_and_chat_is_off() {
    let mut r = Room::new(&empty(), 1);
    own(&mut r.guests[0], add(1, "from a guest")).unwrap();
    r.run(3);
    let mut t = r.host.left_alone();
    assert_eq!(own(&mut t, say(9, "anyone?")), Err(RIGHTS));
    assert_eq!(own(&mut t, new_text(1, "x")), Err(RIGHTS));
    own(&mut t, tick_off(1, true)).unwrap();
    own(&mut t, on("del", 1)).unwrap();
    assert_eq!(store(&t), json!({ "notes": {}, "gone": [id(1)] }));
}

#[test]
fn the_first_note_names_the_project() {
    let mut t = Talk::alone("", HOST, None, None);
    assert_eq!(t.project(), "");
    assert_eq!(own(&mut t, add(1, "")), Err(FORM));
    assert_eq!(t.project(), "", "nothing was written");
    own(&mut t, add(1, "x")).unwrap();
    assert_eq!(t.project(), PROJECT);
    assert_eq!(t.poll("k")["notes"][0]["mine"], true);
}

// ---------- order, repeats, refusals ----------

#[test]
fn changes_count_once_and_in_order() {
    let mut r = Room::new(&empty(), 1);
    let h = &mut r.host;
    let send = |h: &mut Talk, run, ops: &[(u64, Obj)], now| h.take_ops("guest-0", person(), &list(run, ops), now, TS);
    send(h, 1, &[(1, say(1, "a")), (2, say(2, "b"))], r.now);
    send(h, 1, &[(1, say(1, "a")), (2, say(2, "b")), (5, say(5, "c"))], r.now); // a gap is fine
    send(h, 1, &[(3, say(3, "too late"))], r.now);
    // The same words after a restart (another run) are the same message.
    send(h, 2, &[(1, say(1, "a")), (2, say(6, "d"))], r.now);
    assert_eq!(texts(h), ["a", "b", "c", "d"]);
    // A removed note doesn't come back with a late repeat of its first change.
    send(h, 2, &[(3, add(7, "n")), (4, on("del", 7)), (5, add(7, "n")), (6, on("del", 7))], r.now);
    assert!(h.table.notes.is_empty());
    assert_eq!(h.senders["guest-0"].runs[1].refused, BTreeMap::from([(5, GONE)]));
}

#[test]
fn an_id_belongs_to_whoever_used_it_first() {
    let mut r = Room::new(&empty(), 2);
    for op in [say(1, "the writer's"), add(2, "the writer's"), add(3, "the writer's")] {
        own(&mut r.guests[0], op).unwrap();
    }
    // Everyone reads what goes to the host, and one can be faster.
    let taken = [(1, say(1, "taken")), (2, add(2, "taken")), (3, add(3, "taken")), (4, on("del", 3))];
    r.host.take_ops("guest-1", person(), &list(8, &taken), r.now, TS);
    let settled = r.run(3);
    assert_eq!(reasons(&settled), [Some(RIGHTS), Some(RIGHTS), Some(GONE)], "the writer hears of it");
    assert_eq!(texts(&r.host), ["taken"]);
}

#[test]
fn a_refusal_is_repeated_until_it_was_read() {
    let mut r = Room::new(&empty(), 1);
    let refused = |h: &mut Talk, ops: &[(u64, Obj)], now| {
        h.take_ops("guest-0", person(), &list(1, ops), now, TS);
        h.outgoing(now).map(|log| log["res"]["guest-0"][2].clone())
    };
    let bad = [(1, on("explode", 1)), (2, say(2, "x"))];
    assert_eq!(refused(&mut r.host, &bad, 200_000), Some(json!([[1, "op"]])));
    // Lost on the way: the same list gets the same answer, but not at once.
    assert_eq!(refused(&mut r.host, &bad, 200_100), None);
    assert_eq!(refused(&mut r.host, &bad, 202_000), Some(json!([[1, "op"]])));
    // An older message arriving late, without the refused change, doesn't lose it.
    assert_eq!(refused(&mut r.host, &bad[..1], 204_000), Some(json!([[1, "op"]])));
    assert_eq!(refused(&mut r.host, &[(3, say(3, "y"))], 206_000), Some(json!([])));
}

#[test]
fn what_cant_be_taken_now_waits() {
    let mut r = Room::new(&empty(), 1);
    let ops: Vec<(u64, Obj)> = (1..=25).map(|s| (s, say(s, "x"))).collect();
    // Not in the people list yet: no word about it, nothing taken.
    r.host.take_ops("guest-0", None, &list(1, &ops), 200_000, TS);
    assert!(r.host.outgoing(200_000).is_none());
    // Too many at once: the first twenty, the rest once the window has moved on.
    r.host.take_ops("guest-0", person(), &list(1, &ops), 200_000, TS);
    assert_eq!(r.host.outgoing(200_000).unwrap()["res"]["guest-0"], json!(["1", 20, []]));
    r.host.take_ops("guest-0", person(), &list(1, &ops[20..]), 205_000, TS);
    assert_eq!(r.host.messages().len(), 20);
    r.host.take_ops("guest-0", person(), &list(1, &ops[20..]), 210_000, TS);
    assert_eq!(r.host.messages().len(), 25);
}

#[test]
fn a_change_stays_until_it_has_really_arrived() {
    let mut r = Room::new(&empty(), 1);
    own(&mut r.host, say(1, "lost on the way")).unwrap();
    r.host.outgoing(r.now).unwrap();
    own(&mut r.guests[0], say(2, "mine")).unwrap();
    r.see();
    let ops = r.guests[0].outgoing(r.now).unwrap();
    assert_eq!(ops["list"], json!([{ "op": "say", "id": id(2), "text": "mine", "s": 1 }]));
    r.host.take_ops("guest-0", person(), &ops, r.now, TS);
    let answer = r.host.outgoing(r.now).unwrap();
    assert!(r.guests[0].take_log(&answer).is_empty(), "the message before it is missing");
    assert_eq!(r.guests[0].pending.len(), 1);
    // Its own words are there already, and they are there once.
    assert_eq!(texts(&r.guests[0]), ["mine"]);
    assert!(r.guests[0].pending_messages().is_empty() && r.guests[0].unsent().is_empty());
    // The guest's number makes the host send what is missing.
    let settled = r.run(40);
    assert_eq!(reasons(&settled), [None]);
    assert_eq!(texts(&r.guests[0]), ["lost on the way", "mine"]);
    assert!(r.guests[0].pending.is_empty());
}

#[test]
fn a_guest_that_never_catches_up_costs_little() {
    // Its number never moves, goes up and down, or creeps up by itself.
    let numbers: [fn(u64) -> u64; 3] = [|_| 0, |step| step / 10 % 2, |step| step / 10];
    for number in numbers {
        let mut r = Room::new(&empty(), 0);
        for n in 0..KEEP_CHAT as u64 {
            own(&mut r.host, say(n, "x")).unwrap();
        }
        let mut logs = 0;
        for step in 0..1200 {
            let guest = Seen { talk: Some(number(step)), ..seen("guest-0", &r.host) };
            r.host.see(true, &[guest]);
            r.now += 100;
            logs += r.host.outgoing(r.now).is_some() as u32;
        }
        assert!((5..=9).contains(&logs), "{logs} logs in two minutes");
    }
}

#[test]
fn moving_many_notes_goes_through_at_once() {
    let mut open = empty();
    (0..60).for_each(|n| own(&mut open, add(n, "x")).unwrap());
    let mut r = Room::new(&open, 1);
    let there = json!({ "t": 9.0, "q": 18.0 });
    for n in 0..60 {
        own(&mut r.guests[0], obj(json!({ "op": "move", "id": id(n), "place": there }))).unwrap();
    }
    own(&mut r.guests[0], say(100, "glued")).unwrap();
    assert_eq!(r.run(2).len(), 61);
    assert!(r.host.table.notes.values().all(|e| e["place"] == there));
    assert!(!r.guests[0].waiting());
    // Not without an end, and the others' changes don't wait for it.
    let moves: Vec<(u64, Obj)> = (1..=MOVES_MAX as u64 + 9)
        .map(|s| (s, obj(json!({ "op": "move", "id": id(s % 60), "place": { "t": s, "q": s } }))))
        .collect();
    r.host.take_ops("guest-0", person(), &list(99, &moves), 500_000, TS);
    assert_eq!(r.host.outgoing(500_000).unwrap()["res"]["guest-0"][1], MOVES_MAX);
}

#[test]
fn a_list_of_changes_has_a_limit() {
    let mut r = Room::new(&empty(), 1);
    for n in 0..70 {
        own(&mut r.guests[0], say(n, &"x".repeat(MESSAGE_BYTES))).unwrap();
    }
    let (mut sent, mut settled) = (0, 0);
    for _ in 0..500 {
        r.see();
        if let Some(msg) = r.guests[0].outgoing(r.now) {
            assert!(msg.to_string().len() <= OPS_BYTES);
            sent += 1;
            r.host.take_ops("guest-0", person(), &msg, r.now, TS);
        }
        if let Some(log) = r.host.outgoing(r.now) {
            settled += r.guests[0].take_log(&log).len();
        }
    }
    assert!(sent > 0);
    assert_eq!((settled, r.host.messages().len()), (70, 70));
}

#[test]
fn unread_refusals_have_a_limit() {
    let mut r = Room::new(&empty(), 1);
    // Always says it still waits for the answer to its first change.
    let mut now = 200_000;
    for s in 2..REFUSED_MAX as u64 + 50 {
        now += 600;
        r.host.take_ops("guest-0", person(), &list(1, &[(1, on("explode", 1)), (s, on("explode", 1))]), now, TS);
    }
    let run = &r.host.senders["guest-0"].runs[0];
    assert_eq!((run.refused.len(), run.mark), (REFUSED_MAX, REFUSED_MAX as u64));
    // What it says after having read them is taken again.
    let next = REFUSED_MAX as u64 + 1;
    r.host.take_ops("guest-0", person(), &list(1, &[(next, say(1, "sorry"))]), now + 600, TS);
    assert_eq!(texts(&r.host), ["sorry"]);
}

#[test]
fn unsent_words_keep_the_last_version() {
    let mut r = Room::new(&empty(), 1);
    let g = &mut r.guests[0];
    own(g, say(1, "hello")).unwrap();
    own(g, add(2, "draft")).unwrap();
    own(g, new_text(2, "final")).unwrap();
    own(g, add(3, "never mind")).unwrap();
    own(g, on("del", 3)).unwrap();
    let words = [("say", id(1), "hello".to_string()), ("add", id(2), "final".to_string())];
    assert_eq!(g.unsent(), words);
    let shown: Vec<(JsonValue, JsonValue)> =
        g.notes().into_iter().map(|e| (e["text"].clone(), e["pending"].clone())).collect();
    assert_eq!(shown, [(json!("final"), json!(true))], "seen at once, marked as on its way");
    g.withdraw(&id(2));
    assert_eq!(g.unsent(), &words[..1]);
}

// ---------- limits ----------

#[test]
fn too_long_is_refused_never_cut() {
    let mut r = Room::new(&empty(), 1);
    let h = &mut r.host;
    own(h, say(1, &"x".repeat(MESSAGE_BYTES))).unwrap();
    assert_eq!(own(h, say(2, &"x".repeat(MESSAGE_BYTES + 1))), Err(SIZE));
    own(h, add(3, &"\u{1f941}".repeat(NOTE_CHARS))).unwrap();
    assert_eq!(own(h, add(4, &"x".repeat(NOTE_CHARS + 1))), Err(SIZE));
    // The whole record has a limit in the project.
    let mut big = add(5, "x");
    big.insert("later".into(), json!("y".repeat(3000)));
    assert_eq!(own(h, big), Err(SIZE));
    for (_, v) in stored(Some(&store(h)["notes"])) {
        assert!(v.len() <= VALUE_BYTES);
    }
    assert_eq!(own(h, say(6, " \n\t ")), Err(FORM));
    assert_eq!(own(h, add(6, "\u{200D}\u{FE0F}\u{3164}")), Err(FORM), "nothing to see");
}

/// Every record that is kept has to come through a log.
#[test]
fn a_record_can_be_only_so_deep() {
    let nested = |levels| (0..levels).fold(json!(1), |inner, _| json!([inner]));
    let deep = |n, levels| {
        let mut op = add(n, "x");
        op.insert("later".into(), nested(levels));
        op
    };
    let mut open = empty();
    own(&mut open, deep(1, MAX_DEPTH)).unwrap();
    assert_eq!(own(&mut open, deep(2, MAX_DEPTH + 1)), Err(FORM));
    // One like that in a project is left alone there.
    let mut notes = obj(store(&open)["notes"].clone());
    let mut e = note(&open, 1);
    e.insert("later".into(), nested(120));
    notes.insert(id(3), json!(note_value(&e)));
    let open = Talk::alone(PROJECT, HOST, Some(&json!(notes)), None);
    assert_eq!(open.table.notes.len(), 1);
    let log = Talk::host(&open, PROJECT, HOST, None).log(0, Obj::new()).to_string();
    assert_eq!(serde_json::from_str::<JsonValue>(&log).unwrap()["list"][0]["later"], nested(MAX_DEPTH));
}

#[test]
fn removed_ids_are_remembered_up_to_a_limit() {
    let mut g = Talk::guest(PROJECT, "guest-0", 1);
    let count = GONE_MAX as u64 * 20;
    let list: Vec<JsonValue> = (1..=count).map(|n| json!({ "n": n, "gone": id(n) })).collect();
    g.take_log(&json!({ "k": "log", "from": 0, "head": count, "list": list }));
    assert_eq!(g.table.gone.len(), GONE_MAX);
    assert!(g.table.gone.values().all(|n| *n > count - GONE_MAX as u64), "the newest");
}

#[test]
fn a_full_project_takes_no_more_notes() {
    let mut full = empty();
    (0..MAX_NOTES as u64).for_each(|n| own(&mut full, add(n, "x")).unwrap());
    assert_eq!(own(&mut full, add(1000, "x")), Err(FULL));
    // Refused by the host when the guest couldn't know.
    let mut r = Room::new(&full, 1);
    r.guests[0].table.notes.remove(&id(0));
    own(&mut r.guests[0], add(1000, "one too many")).unwrap();
    assert_eq!(reasons(&r.run(3)), [Some(FULL)]);
    own(&mut r.host, on("del", 1)).unwrap();
    own(&mut r.guests[0], add(1001, "fits again")).unwrap();
    assert_eq!(reasons(&r.run(3)), [None]);

    // A project that has more keeps them.
    let mut notes = Obj::new();
    let one = note(&full, 1);
    for n in 0..READ_NOTES as u64 + 5 {
        let mut e = one.clone();
        e.insert("id".into(), json!(id(n)));
        notes.insert(id(n), json!(note_value(&e)));
    }
    let mut many = Talk::alone(PROJECT, HOST, Some(&json!(notes)), None);
    assert_eq!(many.table.notes.len(), READ_NOTES);
    assert_eq!(own(&mut many, add(5000, "x")), Err(FULL));
    own(&mut many, tick_off(1, true)).unwrap();
    assert_eq!(store(&many)["gone"], json!([]), "the ones not read are left alone");
}

#[test]
fn only_the_last_messages_are_kept() {
    let mut r = Room::new(&empty(), 1);
    r.host.set_save(Some(true));
    for n in 0..KEEP_CHAT as u64 + 3 {
        own_at(&mut r.host, say(n, &format!("m{n}")), TS + n * 1000).unwrap();
    }
    r.run(3);
    for t in [&r.host, &r.guests[0]] {
        assert_eq!(t.messages().len(), KEEP_CHAT);
        assert_eq!(texts(t)[0], "m3");
    }
    // A project keeps the older ones too, until the chat is cleared.
    let chat = &r.host.poll("")["chat"];
    assert_eq!((chat["store"].as_object().unwrap().len(), &chat["gone"]), (KEEP_CHAT, &json!([])));
    own(&mut r.host, obj(json!({ "op": "clear" }))).unwrap();
    assert_eq!(r.host.poll("")["chat"]["gone"].as_array().unwrap().len(), KEEP_CHAT + 3);
}

// ---------- newer builds ----------

#[test]
fn what_newer_builds_add_is_kept() {
    let mut r = Room::new(&empty(), 1);
    let mut op = add(1, "a range");
    op.insert("len".into(), json!(4.5));
    op.get_mut("place").unwrap()["lane"] = json!(2);
    r.host.take_ops("guest-0", person(), &list(1, &[(1, op)]), r.now, TS);
    own(&mut r.host, tick_off(1, true)).unwrap();
    r.run(3);
    for t in [&r.host, &r.guests[0]] {
        assert_eq!((&note(t, 1)["len"], &note(t, 1)["place"]["lane"]), (&json!(4.5), &json!(2)));
    }
    let back = Talk::alone(PROJECT, HOST, Some(&store(&r.host)["notes"]), None);
    assert_eq!((&note(&back, 1)["len"], &note(&back, 1)["place"]["lane"]), (&json!(4.5), &json!(2)));
}

#[test]
fn a_log_is_checked_like_everything_else() {
    let mut g = Talk::guest(PROJECT, "guest-0", 1);
    let msg = |n: u64, extra: JsonValue| {
        let mut e = obj(json!({
            "t": "m", "n": n, "id": id(n), "who": "ab12", "name": "A\nB", "color": "red", "ts": TS, "text": "ok"
        }));
        e.extend(obj(extra));
        json!(e)
    };
    let log = json!({ "k": "log", "from": 0, "head": 6, "cleared": 0, "saved": false, "res": 5, "list": [
        msg(1, json!({})),
        msg(2, json!({ "t": "poll" })),             // a kind from a newer build
        msg(3, json!({ "id": "short" })),
        msg(4, json!({ "text": "x".repeat(5000) })),
        msg(99, json!({})),                          // beyond the host's own number
        { "n": 5, "gone": "nonsense" },
        "nonsense",
        msg(5, json!({ "ts": 8_640_000_000_000_001u64 })), // no date the app could show
        msg(6, json!({ "who": "<b>" })),
    ]});
    g.take_log(&log);
    assert_eq!(g.messages().len(), 1);
    assert_eq!(g.messages()[0]["name"], "A B");
    assert_eq!(g.messages()[0]["color"].as_str().unwrap().len(), 7);
    assert_eq!(g.number(), 6, "what can't be read isn't asked for again");
    for junk in [json!(null), json!([]), json!({ "k": "log", "list": 3 }), json!({ "k": "log", "from": -1, "head": "x" })] {
        g.take_log(&junk);
    }
    assert_eq!((g.messages().len(), g.number()), (1, 6));
}

#[test]
fn the_oldest_number_wins_nothing() {
    let mut r = Room::new(&empty(), 1);
    own(&mut r.host, add(1, "v1")).unwrap();
    let old = r.host.outgoing(r.now).unwrap();
    r.guests[0].take_log(&old);
    own(&mut r.host, new_text(1, "v2")).unwrap();
    own(&mut r.host, add(2, "x")).unwrap();
    own(&mut r.host, on("del", 2)).unwrap();
    r.run(3);
    r.guests[0].take_log(&old); // again, late
    assert_eq!(note(&r.guests[0], 1)["text"], "v2");
    assert_eq!(note(&r.guests[0], 1)["first"], 1, "keeps its place in the list");
    assert!(!r.guests[0].table.notes.contains_key(&id(2)));
    assert_eq!(r.guests[0].number(), r.host.number());
}

// ---------- in the project ----------

#[test]
fn stored_values_come_back_unchanged() {
    let mut r = Room::new(&empty(), 0);
    r.host.set_save(Some(true));
    let long = "Grüße \u{1f468}\u{200d}\u{1f3a4} \"q\"\n<X\n>\n".repeat(140);
    assert!(long.len() > 3900);
    own_at(&mut r.host, say(1, &long), TS).unwrap();
    own_at(&mut r.host, say(2, "short"), TS + 5000).unwrap();
    let mut op = add(3, "Snare zu laut \u{1f941}\nzweite Zeile");
    op.insert("place".into(), json!({
        "t": 0.1 + 0.2, "q": 1234.567890123, "item": ITEM.to_lowercase(), "off": 1.0 / 3.0,
        "take": ITEM, "src": -0.000_000_4, "track": ITEM,
    }));
    own(&mut r.host, op).unwrap();

    let first = r.host.poll("");
    let capitals = |v: &JsonValue| -> JsonValue {
        obj(v.clone()).into_iter().map(|(k, v)| (k.to_uppercase(), v)).collect::<Obj>().into()
    };
    let (notes, chat) = (capitals(&first["store"]["notes"]), capitals(&first["chat"]["store"]));
    assert!(chat.as_object().unwrap().len() >= 3, "the long one takes several lines");
    for (k, v) in obj(chat.clone()).iter().chain(obj(notes.clone()).iter()) {
        let v = v.as_str().unwrap();
        assert!(v.len() <= VALUE_BYTES && !v.contains(['\n', ' ', '"']), "{k}");
    }
    let open = Talk::alone(PROJECT, HOST, Some(&notes), Some(&chat));
    let again = Talk::host(&open, PROJECT, HOST, Some(true));
    let second = again.poll("");
    assert_eq!(second["store"], first["store"]);
    assert_eq!(second["chat"]["store"], first["chat"]["store"]);
    assert_eq!(texts(&again), [clean_text(&long), "short".into()]);
    assert_eq!(note(&again, 3)["place"]["item"], ITEM);
}

#[test]
fn unreadable_values_stay_where_they_are() {
    let mut t = empty();
    own(&mut t, add(1, "good")).unwrap();
    let mut notes = obj(store(&t)["notes"].clone());
    let good = notes[&id(1)].as_str().unwrap().to_string();
    let b64 = |s: &str| format!("1:{}", BASE64.encode(s));
    for (n, v) in [
        "2:a newer format".to_string(),
        "1:%%%".into(),
        b64("not json"),
        b64("[1,2]"),
        b64("{\"t\":\"m\"}"),
        good[..good.len() - 9].into(),
        String::new(),
    ]
    .into_iter()
    .enumerate()
    {
        notes.insert(id(100 + n as u64), json!(v));
    }
    notes.insert("REV".into(), json!("12"));
    notes.insert("PID".into(), json!(PROJECT));
    notes.insert(id(200), json!(5));
    let chat = json!({ format!("{}_0", id(1)): "1:3:abc", format!("{}_1", id(1)): "abc", "X_0": "1:1:YQ==" });
    let mut back = Talk::alone(PROJECT, HOST, Some(&json!(notes)), Some(&chat));
    assert_eq!(back.table.notes.len(), 1);
    assert!(back.held.is_empty());
    // A guest knows these ids from its copy of the project.
    let mut h = Talk::host(&back, PROJECT, HOST, Some(true));
    let ops = [(1, add(100, "mine now")), (2, on("del", 100)), (3, say(1, "mine now"))];
    h.take_ops("guest-0", person(), &list(1, &ops), 1000, TS);
    assert_eq!(h.outgoing(1000).unwrap()["res"]["guest-0"][2], json!([[1, "rights"], [2, "gone"], [3, "rights"]]));
    let p = h.poll("");
    assert_eq!((&p["store"]["gone"], &p["chat"]["store"]), (&json!([]), &json!({})));
    assert_eq!(p["store"]["notes"].as_object().unwrap().len(), 1);

    own(&mut back, on("del", 1)).unwrap();
    assert_eq!(store(&back), json!({ "notes": {}, "gone": [id(1)] }), "only what was removed here goes");
}

#[test]
fn a_second_reaper_is_the_same_user() {
    let mut second = Talk::alone(PROJECT, "slot-2", None, None);
    own(&mut second, add(1, "written there")).unwrap();
    let notes = store(&second)["notes"].clone();
    let first = Talk::alone(PROJECT, HOST, Some(&notes), None).also(vec![HOST.into(), "slot-2".into()]);
    for mut t in [Talk::host(&first, PROJECT, HOST, None), first] {
        assert_eq!(t.notes()[0]["mine"], true);
        own(&mut t, new_text(1, "corrected here")).unwrap();
        assert_eq!(note(&t, 1)["text"], "corrected here");
    }
    // Nobody else's.
    let mut other = Talk::alone(PROJECT, HOST, Some(&notes), None);
    assert_eq!(other.notes()[0]["mine"], false);
    assert_eq!(own(&mut other, new_text(1, "x")), Err(RIGHTS));
}

#[test]
fn without_a_colour_it_is_the_rosters() {
    let mut t = empty();
    t.own(add(1, "x"), "Me", "", TS, || PROJECT.into()).unwrap();
    assert_eq!(note(&t, 1)["color"], crate::default_color(HOST));
}

#[test]
fn loaded_notes_are_numbered_by_age() {
    let mut t = empty();
    for (n, age) in [(1, 3), (2, 1), (3, 2)] {
        own_at(&mut t, add(n, "x"), TS + age).unwrap();
    }
    let back = Talk::alone(PROJECT, HOST, Some(&store(&t)["notes"]), None);
    let host = Talk::host(&back, PROJECT, HOST, None);
    let order: Vec<(u64, String)> =
        host.notes().iter().map(|e| (number(e, "first"), text(e, "id").to_string())).collect();
    assert_eq!(order, [(1, id(2)), (2, id(3)), (3, id(1))]);
}

// ---------- chat in the project, clear, read mark ----------

fn with_history() -> Talk {
    let mut r = Room::new(&empty(), 0);
    r.host.set_save(Some(true));
    own_at(&mut r.host, say(1, "yesterday"), TS).unwrap();
    own_at(&mut r.host, say(2, "later"), TS + 9000).unwrap();
    Talk::alone(PROJECT, HOST, None, Some(&r.host.poll("")["chat"]["store"]))
}

#[test]
fn the_chat_is_saved_only_when_wanted() {
    // Not known yet, or no host: neither written nor removed.
    let open = with_history();
    assert_eq!(open.poll("")["chat"], json!({ "save": null, "store": {}, "gone": [] }));
    let mut h = Talk::host(&open, PROJECT, HOST, None);
    assert_eq!(h.poll("")["chat"], json!({ "save": null, "store": {}, "gone": [] }));
    assert!(texts(&h).is_empty());
    // On: yesterday's messages are back, and nothing about them is new.
    h.set_save(Some(true));
    assert_eq!(texts(&h), ["yesterday", "later"]);
    assert_eq!(h.read(), h.number() - 1);
    assert!(h.saved());
    // Off: nothing is written, and what the project has stays.
    h.set_save(Some(false));
    assert_eq!(h.poll("")["chat"], json!({ "save": false, "store": {}, "gone": [] }));
    assert_eq!(texts(&h), ["yesterday", "later"], "the running chat goes on");

    let off = Talk::host(&open, PROJECT, HOST, Some(false));
    assert!(texts(&off).is_empty());
}

#[test]
fn messages_come_back_in_their_order() {
    let mut r = Room::new(&empty(), 0);
    r.host.set_save(Some(true));
    // At the same moment, and after the clock was set back by an hour.
    // someone will
    let hour = 3600 * 1000;
    for (n, ts) in [(9, TS + hour), (8, TS + hour), (7, TS), (6, TS + 5)] {
        own_at(&mut r.host, say(n, &format!("m{n}")), ts).unwrap();
    }
    let open = Talk::alone(PROJECT, HOST, None, Some(&r.host.poll("")["chat"]["store"]));
    assert_eq!(texts(&Talk::host(&open, PROJECT, HOST, Some(true))), ["m9", "m8", "m7", "m6"]);
}

#[test]
fn saved_messages_wait_for_the_setting() {
    let keys = [format!("{}_0", id(1)), format!("{}_0", id(2))];
    // Cleared before it is known: they go too.
    let mut h = Talk::host(&with_history(), PROJECT, HOST, None);
    own(&mut h, obj(json!({ "op": "clear" }))).unwrap();
    h.set_save(Some(true));
    assert_eq!(h.poll("")["chat"], json!({ "save": true, "store": {}, "gone": keys }));
    // Off until now: they are still there.
    let mut h = Talk::host(&with_history(), PROJECT, HOST, Some(false));
    h.set_save(Some(true));
    assert_eq!(texts(&h), ["yesterday", "later"]);
    // There is a new chat by now: they stay where they are, until it is cleared.
    let mut h = Talk::host(&with_history(), PROJECT, HOST, None);
    own(&mut h, say(3, "today")).unwrap();
    h.set_save(Some(true));
    assert_eq!(texts(&h), ["today"]);
    assert_eq!(h.poll("")["chat"]["gone"], json!([]));
    own(&mut h, obj(json!({ "op": "clear" }))).unwrap();
    assert_eq!(h.poll("")["chat"]["gone"], json!([keys[0], keys[1], format!("{}_0", id(3))]));
}

/// Saved over several sessions, a chat gets longer than what is shown of it.
#[test]
fn a_long_chat_takes_nothing_out_of_the_project() {
    let mut h = Talk::host(&with_history(), PROJECT, HOST, Some(false));
    (10..KEEP_CHAT as u64 + 15).for_each(|n| own(&mut h, say(n, "x")).unwrap());
    h.set_save(Some(true));
    let chat = h.poll("")["chat"].clone();
    assert_eq!((chat["store"].as_object().unwrap().len(), &chat["gone"]), (KEEP_CHAT, &json!([])));
    let mut file = chat["store"].as_object().unwrap().clone();
    file.extend(with_history().held.iter().flat_map(message_values).map(|(k, v)| (k, json!(v))));

    let open = Talk::alone(PROJECT, HOST, None, Some(&json!(file)));
    let mut h = Talk::host(&open, PROJECT, HOST, Some(true));
    assert_eq!((h.messages().len(), h.poll("")["chat"]["gone"].clone()), (KEEP_CHAT, json!([])));
    h.forget_saved();
    assert_eq!(h.poll("")["chat"]["gone"].as_array().unwrap().len(), KEEP_CHAT + 2, "all of it, also what isn't shown");
}

#[test]
fn guests_know_that_the_chat_is_saved() {
    let mut r = Room::new(&empty(), 1);
    assert!(!r.guests[0].saved());
    r.host.set_save(Some(true));
    r.run(3);
    assert!(r.guests[0].saved());
    r.join();
    r.run(40);
    assert!(r.guests[1].saved(), "also who comes later");
    r.host.set_save(Some(false));
    r.run(3);
    assert!(r.guests.iter().all(|g| !g.saved()));
}

#[test]
fn clear_takes_the_messages_and_leaves_the_notes() {
    let mut r = Room::new(&empty(), 1);
    r.host = Talk::host(&with_history(), PROJECT, HOST, Some(true));
    let old = r.host.log(0, Obj::new());
    own(&mut r.host, add(5, "stays")).unwrap();
    own(&mut r.guests[0], say(3, "before")).unwrap();
    r.run(40);
    assert_eq!(r.guests[0].messages().len(), 3);
    own(&mut r.host, obj(json!({ "op": "clear" }))).unwrap();
    own(&mut r.guests[0], say(4, "after")).unwrap();
    r.run(3);
    r.guests[0].take_log(&old); // a late repeat brings nothing back
    for t in [&r.host, &r.guests[0]] {
        assert_eq!(texts(t), ["after"]);
        assert_eq!(t.table.notes.len(), 1);
    }
    let chat = &r.host.poll("")["chat"];
    assert_eq!(chat["store"].as_object().unwrap().len(), 1);
    assert_eq!(chat["gone"].as_array().unwrap().len(), 3);
    r.join();
    r.run(40);
    assert_eq!(texts(&r.guests[1]), ["after"]);
}

#[test]
fn history_is_read_new_messages_are_not() {
    let mut r = Room::new(&empty(), 0);
    own(&mut r.host, say(1, "before you came")).unwrap();
    r.join();
    r.run(40);
    let g = &mut r.guests[0];
    assert_eq!(g.read(), g.number());
    own(&mut r.host, say(2, "new")).unwrap();
    r.run(3);
    let g = &mut r.guests[0];
    assert_eq!(g.read(), g.number() - 1);
    g.mark_read(99);
    assert_eq!(g.read(), g.number());
    g.mark_read(1);
    assert_eq!(g.read(), g.number(), "never backwards");
    // Gone and back: what came meanwhile is new.
    own(&mut r.host, say(3, "while you were away")).unwrap();
    r.guests[0].back();
    r.run(40);
    let g = &r.guests[0];
    assert_eq!((g.messages().len(), g.read()), (3, g.number() - 1));
}

#[test]
fn a_saved_chat_that_comes_later_is_history_too() {
    let mut r = Room::new(&empty(), 0);
    r.host = Talk::host(&with_history(), PROJECT, HOST, None);
    r.join();
    r.run(40);
    assert!(r.guests[0].messages().is_empty());
    r.host.set_save(Some(true)); // the host's app is there now
    r.run(3);
    let g = &r.guests[0];
    let last = |t: &Talk| t.messages().last().unwrap()["n"].as_u64().unwrap();
    assert_eq!((g.messages().len(), g.read()), (2, last(g)));
    own(&mut r.host, say(3, "news")).unwrap();
    r.run(3);
    assert!(r.guests[0].read() < last(&r.guests[0]));
    // Joining a chat that is saved already: what is said meanwhile is new.
    r.join();
    r.see();
    own(&mut r.host, say(4, "welcome")).unwrap();
    r.run(40);
    assert!(r.guests[1].read() < last(&r.guests[1]));
}

/// The extension asks with the last revision it got, so each of these has to
/// change it.
#[test]
fn the_revision_tells_of_everything_that_happens() {
    fn moved(t: &Talk, rev: &mut u64) -> bool {
        std::mem::replace(rev, t.rev()) != t.rev()
    }
    let mut r = Room::new(&empty(), 1);
    let mut rev = r.host.rev();
    for op in [add(1, "a guest's"), tick_off(1, true), new_text(1, "corrected"), on("del", 1)] {
        own(&mut r.guests[0], op.clone()).unwrap();
        r.run(3);
        assert!(moved(&r.host, &mut rev), "{op:?}");
    }
    r.host.set_save(Some(true));
    assert!(moved(&r.host, &mut rev), "the chat goes into the project now");

    // A guest: the host is there, everything has arrived, an own note is withdrawn.
    own(&mut r.host, add(2, "x")).unwrap();
    r.join();
    let mut rev = r.guests[1].rev();
    let complete = |t: &Talk| t.poll("")["complete"].clone();
    assert_eq!(complete(&r.guests[1]), false);
    r.run(40);
    assert_eq!(complete(&r.guests[1]), true);
    assert!(moved(&r.guests[1], &mut rev));
    own(&mut r.guests[1], add(3, "never mind")).unwrap();
    assert!(moved(&r.guests[1], &mut rev));
    r.guests[1].withdraw(&id(3));
    assert!(moved(&r.guests[1], &mut rev));
    // What it has already is nothing new.
    let again = r.host.log(0, Obj::new());
    r.guests[1].take_log(&again);
    assert!(!moved(&r.guests[1], &mut rev));

    // The host's first word alone, from a build without notes or with an empty table.
    for (notes, key) in [(false, "write"), (true, "complete")] {
        let mut g = Talk::guest(PROJECT, "guest-0", 1);
        let (mut rev, before) = (g.rev(), g.poll("")[key].clone());
        g.see(true, &[Seen { notes, ..seen(HOST, &empty()) }]);
        assert!(moved(&g, &mut rev) && g.poll("")[key] != before, "{key}");
    }
}

#[test]
fn chat_alone_is_no_work_for_the_project() {
    let mut r = Room::new(&empty(), 1);
    let revs = |r: &Room| (r.host.rev(), r.guests[0].rev());
    let before = (revs(&r), changes());
    own(&mut r.guests[0], say(1, "hi")).unwrap();
    own(&mut r.host, say(2, "hello")).unwrap();
    r.run(30);
    assert_eq!(texts(&r.guests[0]).len(), 2);
    assert_eq!(revs(&r), before.0);
    assert_ne!(changes(), before.1, "the app hears of it");
    r.host.set_save(Some(true));
    let saved = r.host.rev();
    own(&mut r.host, say(3, "for the file")).unwrap();
    assert_ne!(r.host.rev(), saved);
    let guest = r.guests[0].rev();
    own(&mut r.host, add(4, "x")).unwrap();
    r.run(3);
    assert_ne!(r.guests[0].rev(), guest);
}

// ---------- joining, leaving, older builds ----------

#[test]
fn nothing_is_drawn_or_written_before_the_table_is_whole() {
    let mut open = empty();
    own(&mut open, add(1, "x")).unwrap();
    let mut r = Room::new(&open, 0);
    r.join();
    r.see();
    let p = r.guests[0].poll("k");
    assert_eq!((&p["complete"], &p["notes"], &p["store"]), (&json!(false), &json!([]), &json!({ "notes": {}, "gone": [] })));
    r.run(3);
    let p = r.guests[0].poll("k");
    assert_eq!((&p["complete"], p["notes"].as_array().unwrap().len()), (&json!(true), 1));
    assert_eq!(p["store"], store(&r.host));
}

#[test]
fn an_old_host_takes_nothing() {
    let mut g = Talk::guest(PROJECT, "guest-0", 1);
    assert!(!g.host_old() && !g.chat_live(), "not known yet");
    g.see(true, &[Seen { talk: None, notes: false, ..seen(HOST, &empty()) }]);
    assert!(g.host_old() && !g.chat_live() && !g.notes_live());
    assert_eq!(own(&mut g, say(1, "x")), Err(RIGHTS));
    assert_eq!(own(&mut g, add(1, "x")), Err(RIGHTS));
    let p = g.poll("k");
    assert_eq!((&p["write"], &p["complete"]), (&json!(false), &json!(false)));
    assert!(g.outgoing(1).is_none());
}

#[test]
fn guests_without_notes_get_a_ping() {
    let mut r = Room::new(&empty(), 1);
    let old = |talk| Seen { peer: "old".into(), name: "Le\u{202E}na\n".into(), owner: false, talk, notes: false };
    r.host.see(true, &[seen("guest-0", &r.guests[0]), old(None)]);
    r.guests[0].see(true, &[seen(HOST, &r.host), old(None)]);
    assert_eq!(r.host.old(), ["Lena "]);
    own(&mut r.host, add(1, &format!("two\nlines {}", "x".repeat(80)))).unwrap();
    let pings = r.host.take_announce();
    assert_eq!((pings.len(), pings[0].text.chars().count(), pings[0].pos), (1, 60, 1.0));
    assert!(pings[0].text.starts_with("two lines"));
    // A guest's only once the host has taken it.
    own(&mut r.guests[0], add(2, "mine")).unwrap();
    assert!(r.guests[0].take_announce().is_empty());
    let ops = r.guests[0].outgoing(r.now).unwrap();
    r.host.take_ops("guest-0", person(), &ops, r.now, TS);
    let log = r.host.outgoing(r.now).unwrap();
    r.guests[0].take_log(&log);
    assert_eq!(r.guests[0].take_announce().iter().map(|a| a.id.clone()).collect::<Vec<_>>(), [id(2)]);
    r.run(3); // everybody here has notes
    own(&mut r.host, add(3, "x")).unwrap();
    assert!(r.host.take_announce().is_empty());
}

#[test]
fn who_is_the_same_in_one_project_only() {
    assert_eq!(who("p", "x"), who("p", "x"));
    assert_ne!(who("p", "x"), who("q", "x"));
    assert_ne!(who("p", "x"), who("p", "y"));
}

// ---------- everything at once ----------

struct Dice(u64);

impl Dice {
    fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9e37_79b9_7f4a_7c15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        z ^ (z >> 31)
    }
    fn below(&mut self, n: u64) -> u64 {
        self.next() % n
    }
    fn chance(&mut self, p: f64) -> bool {
        (self.next() >> 11) as f64 / (1u64 << 53) as f64 <= p && p > 0.0
    }
}

#[derive(Clone, Copy, PartialEq, Debug)]
enum Broken {
    No,
    /// The host forgets a refusal as soon as a list arrives without it.
    PruneAbsent,
    /// The host answers a change only once.
    Once,
    /// The host counts what it can't take now as done.
    Final,
    /// The host never notices who is behind.
    NoRepair,
}

#[derive(Clone)]
enum Msg {
    Ops(usize, JsonValue),
    Log(JsonValue),
    /// Everyone's beacon: whose, and the number in it.
    Beacon(Option<usize>, u64),
}

struct Member {
    talk: Talk,
    /// Step at which it is back.
    away: Option<u64>,
    /// The host's number, from its last beacon.
    host: Option<u64>,
}

/// Four people write for a minute and a half over a network that loses, delays,
/// reorders and repeats messages, while people drop out, restart and join late.
/// Returns what is wrong in the end.
fn storm(broken: Broken, seed: u64, loss: f64) -> Vec<&'static str> {
    const WRITING: u64 = 900;
    const END: u64 = WRITING + 1500;
    let mut dice = Dice(seed);
    let mut open = empty();
    (0..[0, 5, MAX_NOTES as u64 - 5][dice.below(3) as usize])
        .for_each(|n| own(&mut open, add(1 << 40 | n, "old")).unwrap());
    let mut host = Talk::host(&open, PROJECT, HOST, Some(false));
    let mut runs = 0;
    let mut start = |i: usize| {
        runs += 1;
        Member { talk: Talk::guest(PROJECT, &peer(i), runs), away: None, host: None }
    };
    let mut guests: Vec<Member> = (0..3).map(&mut start).collect();
    let mut here: HashMap<usize, u64> = HashMap::new();
    // (arrives, order, to: None = host, message)
    let mut wire: Vec<(u64, u64, Option<usize>, Msg)> = Vec::new();
    let mut old: Vec<Msg> = Vec::new();
    let mut notes: Vec<u64> = Vec::new();
    let mut truth: HashMap<(usize, u64, u64), Option<Reason>> = HashMap::new();
    let mut told: Vec<((usize, u64, u64), Option<Reason>)> = Vec::new();
    let mut wrong: Vec<&'static str> = Vec::new();
    let mut fresh = 0u64;

    for step in 0..END {
        let now = 1_000_000 + step * 100;
        let ts = TS + step * 100;
        if step == WRITING / 2 {
            guests.push(start(3));
        }
        let mut out: Vec<(Option<usize>, Msg)> = Vec::new();
        for i in 0..guests.len() {
            if step < WRITING {
                if guests[i].away.is_none() && dice.chance(0.002) {
                    guests[i].away = Some(step + 20 + dice.below(180));
                }
                if dice.chance(0.0006) {
                    let away = guests[i].away;
                    guests[i] = Member { away, ..start(i) };
                }
                let burst = if dice.chance(0.0008) { 26 } else { 1 };
                for _ in 0..burst {
                    fresh += 1;
                    let known = notes.get(dice.below(notes.len().max(1) as u64) as usize).copied().unwrap_or(0);
                    let op = match dice.below(if burst > 1 { 10 } else { 1000 }) {
                        0..12 => say(fresh, "m"),
                        12..20 => {
                            notes.push(fresh);
                            add(fresh, "note")
                        }
                        20..24 => tick_off(known, dice.chance(0.6)),
                        24..28 => new_text(known, &format!("e{step}")),
                        28..32 => on("del", known),
                        _ => continue,
                    };
                    // The wrong ones go out too, as from a changed client.
                    let t = &mut guests[i].talk;
                    if own_at(t, op.clone(), ts).is_err() && t.chat_live() {
                        t.s += 1;
                        let mut op = op;
                        op.insert("s".into(), json!(t.s));
                        let by = t.author("", "");
                        t.pending.push_back(Pending { s: t.s, op, by, ts, answer: None });
                        t.fresh = true;
                    }
                }
            }
            if guests[i].away.is_some_and(|back| back <= step) {
                guests[i].away = None;
                guests[i].host = None;
                guests[i].talk.back();
            }
            let g = &mut guests[i];
            if g.away.is_some() {
                here.remove(&i);
                g.talk.see(false, &[]);
                continue;
            }
            let seen: Vec<Seen> = g.host.iter().map(|n| Seen { talk: Some(*n), ..seen(HOST, &host) }).collect();
            g.talk.see(true, &seen);
            if let Some(msg) = g.talk.outgoing(now) {
                out.push((None, Msg::Ops(i, msg)));
            }
            if (step + i as u64 * 3).is_multiple_of(10) {
                out.push((None, Msg::Beacon(Some(i), g.talk.number())));
            }
        }
        if step < WRITING && dice.chance(0.004) {
            fresh += 1;
            let _ = own_at(&mut host, if dice.chance(0.1) { obj(json!({ "op": "clear" })) } else { say(fresh, "h") }, ts);
        }
        if step < WRITING && dice.chance(0.002) {
            let save = dice.chance(0.5);
            host.set_save(Some(save));
        }
        let people: Vec<Seen> = here
            .iter()
            .map(|(i, n)| Seen { talk: Some(*n), ..seen(&peer(*i), &host) })
            .collect();
        host.see(true, if broken == Broken::NoRepair { &[] } else { &people });
        let mut cast = |msg: Msg| {
            for (i, g) in guests.iter().enumerate() {
                if g.away.is_none() {
                    out.push((Some(i), msg.clone()));
                }
            }
        };
        if let Some(log) = host.outgoing(now) {
            old.push(Msg::Log(log.clone()));
            cast(Msg::Log(log));
        }
        if step.is_multiple_of(10) {
            cast(Msg::Beacon(None, host.number()));
        }
        for (to, msg) in out {
            if !dice.chance(loss) {
                let late = if dice.chance(0.05) { 5 + dice.below(25) } else { 1 + dice.below(3) };
                wire.push((step + late, dice.next(), to, msg));
            }
        }

        let mut due: Vec<_> = Vec::new();
        wire.retain(|m| {
            if m.0 <= step {
                due.push(m.clone());
            }
            m.0 > step
        });
        due.sort_by_key(|m| (m.0, m.1));
        let mut due: Vec<(Option<usize>, Msg)> = due.into_iter().map(|m| (m.2, m.3)).collect();
        // Something from long ago arrives once more.
        if !old.is_empty() && step < END - 700 && dice.chance(0.02) {
            match old[dice.below(old.len() as u64) as usize].clone() {
                msg @ Msg::Log(_) => due.extend((0..guests.len()).map(|i| (Some(i), msg.clone()))),
                msg => due.push((None, msg)),
            }
        }
        for (to, msg) in due {
            match (to, msg) {
                (None, Msg::Beacon(Some(i), n)) if guests[i].away.is_none() => {
                    here.insert(i, n);
                }
                (None, Msg::Ops(i, msg)) => {
                    old.push(Msg::Ops(i, msg.clone()));
                    let from = peer(i);
                    let run: u64 = msg["run"].as_str().unwrap().parse().unwrap();
                    let sent: Vec<u64> =
                        msg["list"].as_array().unwrap().iter().map(|o| o["s"].as_u64().unwrap()).collect();
                    let mark = |h: &Talk| {
                        h.senders.get(&from).and_then(|s| s.runs.iter().find(|r| r.run == run)).map_or(0, |r| r.mark)
                    };
                    let before = mark(&host);
                    let person = here.get(&i).and_then(|_| person());
                    let known = person.is_some();
                    host.take_ops(&from, person, &msg, now, ts);
                    if !known && broken == Broken::Final && before > 0 {
                        let s = host.senders.get_mut(&from).unwrap();
                        let r = s.runs.iter_mut().find(|r| r.run == run).unwrap();
                        for s in sent.iter().filter(|s| **s > before) {
                            r.mark = *s;
                            truth.insert((i, run, *s), Some("lost"));
                        }
                    }
                    if !known {
                        continue;
                    }
                    let after = mark(&host);
                    let Some(s) = host.senders.get_mut(&from) else { continue };
                    let r = s.runs.iter_mut().find(|r| r.run == run).unwrap();
                    for s in sent.iter().filter(|s| (before + 1..=after).contains(s)) {
                        if truth.insert((i, run, *s), r.refused.get(s).copied()).is_some() {
                            wrong.push("twice");
                        }
                    }
                    match broken {
                        Broken::PruneAbsent => r.refused.retain(|s, _| sent.contains(s)),
                        Broken::Once if after == before => s.due = None,
                        _ => {}
                    }
                }
                (Some(i), Msg::Log(log)) if guests[i].away.is_none() => {
                    let run = guests[i].talk.run;
                    for s in guests[i].talk.take_log(&log) {
                        told.push(((i, run, number(&s.op, "s")), s.reason));
                    }
                }
                (Some(i), Msg::Beacon(None, n)) if guests[i].away.is_none() => guests[i].host = Some(n),
                _ => {}
            }
        }
    }

    for g in &guests {
        let (g, h) = (&g.talk, &host);
        if g.table.chat != h.table.chat || g.table.notes != h.table.notes || g.saved != h.saved || !g.whole() {
            wrong.push("table");
        }
        if !g.pending.is_empty() {
            wrong.push("stuck");
        }
    }
    if told.iter().any(|(key, reason)| truth.get(key) != Some(reason)) {
        wrong.push("told wrong");
    }
    wrong.sort();
    wrong.dedup();
    wrong
}

#[test]
fn everyone_ends_up_with_the_same_table() {
    std::thread::scope(|s| {
        for loss in [0.0, 0.05, 0.2, 0.4] {
            s.spawn(move || {
                for seed in 0..12 {
                    assert_eq!(storm(Broken::No, seed, loss), [""; 0], "seed {seed}, loss {loss}");
                }
            });
        }
    });
}

/// The storm has to be bad enough to find these.
#[test]
fn the_storm_finds_what_is_broken() {
    for broken in [Broken::PruneAbsent, Broken::Once, Broken::Final, Broken::NoRepair] {
        assert!((0..40).any(|seed| !storm(broken, seed, 0.2).is_empty()), "{broken:?} goes unnoticed");
    }
}
