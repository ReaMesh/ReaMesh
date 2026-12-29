//! Control-server round trip: this test plays the ReaMesh app, talking to
//! the same WebSocket server REAPER's extension starts.

use libp2p::futures::{SinkExt, StreamExt};
use serde_json::{Value, json};
use std::time::Duration;
use tokio_tungstenite::tungstenite::Message;
use tokio_tungstenite::tungstenite::client::IntoClientRequest;
use tokio_tungstenite::tungstenite::handshake::client::Request;
use tokio_tungstenite::tungstenite::http::HeaderValue;

/// Read the run token the server wrote for `port`, like the app's backend.
fn ctl_token(port: u16) -> String {
    let path = std::env::temp_dir().join(format!("reamesh-ctl-{port}.token"));
    std::fs::read_to_string(path).expect("control token file missing")
}

/// A handshake request offering `protocol` as the WebSocket subprotocol.
fn request(port: u16, protocol: Option<&str>) -> Request {
    let mut req = format!("ws://127.0.0.1:{port}")
        .into_client_request()
        .unwrap();
    if let Some(p) = protocol {
        req.headers_mut()
            .insert("sec-websocket-protocol", HeaderValue::from_str(p).unwrap());
    }
    req
}

fn authed(port: u16) -> Request {
    request(port, Some(&format!("reamesh.{}", ctl_token(port))))
}

/// The server's port. There are four for the whole computer, and each test may be
/// a process of its own next to a running REAPER: it waits until one is free.
fn start_server() -> u16 {
    for _ in 0..300 {
        let port = reamesh::reamesh_ctl_start();
        if port != 0 {
            return port;
        }
        std::thread::sleep(Duration::from_millis(100));
    }
    panic!("ctl server failed to bind");
}

/// The tests share the one process-wide server and its command queue.
static SERIAL: std::sync::Mutex<()> = std::sync::Mutex::new(());

#[test]
fn ctl_server_refuses_clients_without_the_token() {
    let _serial = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    let port = start_server();
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let path = std::env::temp_dir().join(format!("reamesh-ctl-{port}.token"));
        let mode = std::fs::metadata(path).unwrap().permissions().mode();
        assert_eq!(mode & 0o077, 0, "token file readable by others");
    }
    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .unwrap();
    rt.block_on(async move {
        // A wrong token is refused at the handshake.
        let wrong = "reamesh.".to_string() + &"0".repeat(64);
        for proto in [Some("reamesh."), Some(wrong.as_str())] {
            let res = tokio::time::timeout(
                Duration::from_secs(5),
                tokio_tungstenite::connect_async(request(port, proto)),
            )
            .await
            .expect("connect timed out");
            assert!(res.is_err(), "handshake offering {proto:?} was accepted");
        }

        // No token at all: the greeting (so an app can tell a version
        // mismatch), marked unauthenticated, and nothing else. Its commands
        // never reach the extension, and published state never reaches it.
        let (mut ws, _) = tokio_tungstenite::connect_async(request(port, None))
            .await
            .expect("token-less connect failed");
        let hello = ws.next().await.unwrap().unwrap();
        let v: Value = serde_json::from_str(hello.to_text().unwrap()).unwrap();
        assert_eq!(v["type"], "hello");
        assert_eq!(v["auth"], false);
        assert_eq!(v["proto"].as_u64(), Some(reamesh::PROTO as u64));
        ws.send(Message::Text(r#"{"cmd":"leave","probe":"unauthenticated"}"#.into()))
            .await
            .unwrap();
        ws.send(Message::Text(
            r##"{"cmd":"set_profile","name":"Intruder","color":"#000000"}"##.into(),
        ))
        .await
        .unwrap();
        let cs = std::ffi::CString::new(r#"{"type":"state","mode":"probe"}"#).unwrap();
        reamesh::reamesh_ctl_publish(cs.as_ptr());
        let got = tokio::time::timeout(Duration::from_millis(500), ws.next()).await;
        assert!(got.is_err(), "unauthenticated client received {got:?}");
        // Leave no state behind for the other test's replay check.
        let empty = std::ffi::CString::new("").unwrap();
        reamesh::reamesh_ctl_publish(empty.as_ptr());
        let mut seen = Vec::new();
        while let Some(s) = ffi_poll() {
            seen.push(s);
        }
        assert!(
            !seen.iter().any(|s| s.contains("unauthenticated")),
            "unauthenticated command was queued: {seen:?}"
        );

        // The right token gets in, and the server echoes the subprotocol.
        let (_ws, resp) = tokio_tungstenite::connect_async(authed(port))
            .await
            .expect("authenticated connect failed");
        let echoed = resp
            .headers()
            .get("sec-websocket-protocol")
            .and_then(|v| v.to_str().ok())
            .unwrap_or("")
            .to_string();
        assert_eq!(echoed, format!("reamesh.{}", ctl_token(port)));
    });
}

#[test]
fn clients_without_the_token_cannot_take_every_slot() {
    let _serial = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    let port = reamesh::reamesh_ctl_start();
    assert_ne!(port, 0, "ctl server failed to bind");
    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .unwrap();
    rt.block_on(async move {
        // As many silent connections as the server has sockets, all kept open
        // on this side. Each is greeted; only a few are allowed to stay.
        let mut idle = Vec::new();
        for _ in 0..16 {
            let (mut ws, _) = tokio::time::timeout(
                Duration::from_secs(5),
                tokio_tungstenite::connect_async(request(port, None)),
            )
            .await
            .expect("connect timed out")
            .expect("connect without a token failed");
            let hello = tokio::time::timeout(Duration::from_secs(5), ws.next())
                .await
                .expect("no greeting");
            assert!(matches!(hello, Some(Ok(Message::Text(_)))), "{hello:?}");
            idle.push(ws);
        }
        // The app still gets in.
        let (mut ws, _) = tokio::time::timeout(
            Duration::from_secs(5),
            tokio_tungstenite::connect_async(authed(port)),
        )
        .await
        .expect("connect timed out")
        .expect("the app was shut out by idle connections");
        let hello = tokio::time::timeout(Duration::from_secs(5), ws.next())
            .await
            .expect("no greeting");
        let Some(Ok(Message::Text(text))) = hello else {
            panic!("unexpected greeting {hello:?}")
        };
        let v: Value = serde_json::from_str(&text).unwrap();
        assert_eq!(v["auth"], true);
        drop(idle);
    });
}

#[test]
fn ctl_server_round_trip() {
    let _serial = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    let port = start_server();
    // Idempotent: second start returns the same port.
    assert_eq!(reamesh::reamesh_ctl_start(), port);

    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .unwrap();
    rt.block_on(async move {
        let (mut ws, _) = tokio::time::timeout(
            Duration::from_secs(5),
            tokio_tungstenite::connect_async(authed(port)),
        )
        .await
        .expect("connect timed out")
        .expect("connect failed");

        // Greeting arrives immediately.
        let hello = ws.next().await.unwrap().unwrap();
        let v: Value = serde_json::from_str(hello.to_text().unwrap()).unwrap();
        assert_eq!(v["type"], "hello");
        assert!(v["pid"].as_u64().unwrap() > 0);
        // The app checks these before driving anything.
        assert_eq!(v["version"], reamesh::VERSION);
        assert_eq!(v["proto"].as_u64(), Some(reamesh::PROTO as u64));

        // set_profile is handled server-side, not queued for the extension.
        ws.send(Message::Text(
            r##"{"cmd":"set_profile","name":"Ctl Tester","color":"#123456"}"##.into(),
        ))
        .await
        .unwrap();
        // So are the relay commands.
        ws.send(Message::Text(r#"{"cmd":"set_relays","codes":["not a code"]}"#.into()))
            .await
            .unwrap();
        ws.send(Message::Text(r#"{"cmd":"relay_test","code":"not a code","id":"t1"}"#.into()))
            .await
            .unwrap();
        // A real command queues for the extension's poll.
        ws.send(Message::Text(r#"{"cmd":"browse"}"#.into()))
            .await
            .unwrap();

        // Drain like the extension tick would.
        let cmd = tokio::time::timeout(Duration::from_secs(5), async {
            loop {
                if let Some(s) = ffi_poll() {
                    return s;
                }
                tokio::time::sleep(Duration::from_millis(20)).await;
            }
        })
        .await
        .expect("command never queued");
        let v: Value = serde_json::from_str(&cmd).unwrap();
        assert_eq!(v["cmd"], "browse");
        assert!(ffi_poll().is_none(), "server-side commands must not reach the queue");

        // Every client gets the relay message on connect, and again when a
        // test finishes: the garbage code tests as "invalid".
        let tested = tokio::time::timeout(Duration::from_secs(5), async {
            loop {
                let m = ws.next().await.unwrap().unwrap();
                let v: Value = serde_json::from_str(m.to_text().unwrap()).unwrap();
                if v["type"] == "chat" || v["type"] == "notes" {
                    continue;
                }
                assert_eq!(v["type"], "relay", "unexpected frame {v}");
                if v["test"]["id"] == "t1" && v["test"]["outcome"] == "invalid" {
                    return v;
                }
            }
        })
        .await
        .expect("relay test result never arrived");
        assert_eq!(tested["status"], serde_json::json!([]));

        // State published by the extension reaches the app.
        let state = r#"{"type":"state","mode":"idle"}"#;
        let cs = std::ffi::CString::new(state).unwrap();
        reamesh::reamesh_ctl_publish(cs.as_ptr());
        let got = tokio::time::timeout(Duration::from_secs(5), async {
            loop {
                let m = ws.next().await.unwrap().unwrap().to_text().unwrap().to_string();
                if !m.contains(r#""type":"chat""#) && !m.contains(r#""type":"notes""#) {
                    return m;
                }
            }
        })
        .await
        .expect("no state broadcast");
        assert_eq!(got, state);

        // A late joiner gets the last state replayed right after the hello.
        let (mut ws2, _) =
            tokio_tungstenite::connect_async(authed(port))
                .await
                .unwrap();
        let _hello = ws2.next().await.unwrap().unwrap();
        let replay = tokio::time::timeout(Duration::from_secs(5), ws2.next())
            .await
            .expect("no replay")
            .unwrap()
            .unwrap();
        assert_eq!(replay.to_text().unwrap(), state);
        let relay = tokio::time::timeout(Duration::from_secs(5), ws2.next())
            .await
            .expect("no relay replay")
            .unwrap()
            .unwrap();
        let v: Value = serde_json::from_str(relay.to_text().unwrap()).unwrap();
        assert_eq!(v["type"], "relay");
        // Chat and notes always come, also when there are none: that tells the
        // app that the extension has them.
        for kind in ["chat", "notes"] {
            let v = next_frame(&mut ws2).await;
            assert_eq!(v["type"], kind);
        }
    });
}

type Ws = tokio_tungstenite::WebSocketStream<tokio_tungstenite::MaybeTlsStream<tokio::net::TcpStream>>;

async fn next_frame(ws: &mut Ws) -> Value {
    let m = tokio::time::timeout(Duration::from_secs(10), ws.next())
        .await
        .expect("no frame")
        .unwrap()
        .unwrap();
    serde_json::from_str(m.to_text().unwrap()).unwrap()
}

/// The next frame of `kind` that `wanted` accepts.
async fn frame(ws: &mut Ws, kind: &str, wanted: impl Fn(&Value) -> bool) -> Value {
    loop {
        let v = next_frame(ws).await;
        if v["type"] == kind && wanted(&v) {
            return v;
        }
    }
}

async fn send(ws: &mut Ws, v: Value) {
    ws.send(Message::Text(v.to_string().into())).await.unwrap();
}

fn c(v: &Value) -> std::ffi::CString {
    std::ffi::CString::new(v.to_string()).unwrap()
}

fn notes_poll(h: *mut reamesh::Reamesh) -> Value {
    let p = reamesh::reamesh_notes_poll(h, 0);
    let s = unsafe { std::ffi::CStr::from_ptr(p) }.to_str().unwrap().to_string();
    reamesh::reamesh_free_string(p);
    serde_json::from_str(&s).unwrap()
}

#[test]
fn chat_and_notes_round_trip() {
    let _serial = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    let port = start_server();
    while ffi_poll().is_some() {}
    let dir = std::env::temp_dir().join(format!("reamesh-ctl-talk-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    std::fs::write(dir.join("Song.rpp"), "<REAPER_PROJECT 0.1\n>\n").unwrap();
    let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
    let none = std::ptr::null_mut();
    let id = |n: u32| format!("{n:032x}");
    rt.block_on(async {
        let (mut ws, _) = tokio_tungstenite::connect_async(authed(port)).await.unwrap();

        // Notes of the open project, no session.
        let pid = id(0xabc);
        assert!(reamesh::reamesh_notes_load(none, c(&json!({ "key": "P1", "pid": pid, "notes": {}, "chat": {} })).as_ptr()));
        let add = json!({ "op": "add", "id": id(1), "text": "snare", "place": { "t": 3, "q": 6 } });
        assert!(reamesh::reamesh_talk_cmd(none, c(&add).as_ptr()));
        assert!(!reamesh::reamesh_talk_cmd(none, std::ptr::null()));
        assert!(!reamesh::reamesh_talk_cmd(none, c(&json!({ "op": "say", "id": id(2), "text": "x" })).as_ptr()));
        reamesh::reamesh_notes_places(none, c(&json!({ id(1): { "pos": 3.5, "label": "2.1.00", "free": true } })).as_ptr());
        let v = frame(&mut ws, "notes", |v| v["items"][0]["label"] == "2.1.00").await;
        assert_eq!((&v["key"], &v["live"], &v["write"], &v["host"]), (&json!("P1"), &json!(true), &json!(true), &json!(true)));
        let n = &v["items"][0];
        assert_eq!((&n["text"], &n["pos"], &n["mine"], &n["pending"]), (&json!("snare"), &json!(3.5), &json!(true), &json!(false)));
        // A command for another project is dropped, wherever it belongs.
        send(&mut ws, json!({ "cmd": "note_done", "key": "P0", "id": id(1), "done": true })).await;
        send(&mut ws, json!({ "cmd": "note_jump", "key": "P0", "id": id(1) })).await;
        send(&mut ws, json!({ "cmd": "note_jump", "key": "P1", "id": id(1) })).await;
        send(&mut ws, json!({ "cmd": "set_chat_save", "on": true })).await;
        let queued = loop {
            match ffi_poll() {
                Some(s) => break serde_json::from_str::<Value>(&s).unwrap(),
                None => tokio::time::sleep(Duration::from_millis(20)).await,
            }
        };
        assert_eq!((&queued["cmd"], &queued["key"]), (&json!("note_jump"), &json!("P1")));
        assert_eq!(notes_poll(none)["notes"][0]["done"], false);
        assert_eq!(notes_poll(none)["chat"]["save"], true);

        // Hosting takes the notes over and saves the chat, as set.
        reamesh::set_loopback_only(true);
        let mut owner = reamesh::Reamesh::host("ctl-talk", dir.to_str().unwrap(), "Song.rpp", "").unwrap();
        let h: *mut reamesh::Reamesh = &mut *owner;
        let v = frame(&mut ws, "chat", |v| v["live"] == true).await;
        let status: Value = serde_json::from_str(&owner.status_json()).unwrap();
        let key = v["key"].clone();
        assert_eq!(key, status["session_id"]);
        assert_eq!((&v["host"], &v["saved"], &v["items"]), (&json!(true), &json!(true), &json!([])));
        send(&mut ws, json!({ "cmd": "chat_send", "key": "another", "id": id(3), "text": "dropped" })).await;
        send(&mut ws, json!({ "cmd": "chat_send", "key": key, "id": id(4), "text": "hello" })).await;
        send(&mut ws, json!({ "cmd": "note_done", "key": "P1", "id": id(1), "done": true })).await;
        let v = frame(&mut ws, "chat", |v| v["items"] != json!([])).await;
        assert_eq!((v["items"].as_array().unwrap().len(), &v["items"][0]["text"]), (1, &json!("hello")));
        let n = v["items"][0]["n"].clone();
        send(&mut ws, json!({ "cmd": "chat_read", "key": key, "n": n })).await;
        frame(&mut ws, "chat", |v| v["read"] == n).await;
        let p = notes_poll(h);
        assert_eq!((&p["notes"][0]["done"], &p["chat"]["save"]), (&json!(true), &json!(true)));
        assert!(p["chat"]["store"][format!("{}_0", id(4))].is_string());
        // A client that connects later sees the same.
        let (mut ws2, _) = tokio_tungstenite::connect_async(authed(port)).await.unwrap();
        frame(&mut ws2, "chat", |v| v["items"][0]["text"] == "hello").await;
        frame(&mut ws2, "notes", |v| v["items"][0]["done"] == true).await;

        send(&mut ws, json!({ "cmd": "chat_clear", "key": key })).await;
        frame(&mut ws, "chat", |v| v["items"] == json!([])).await;
        let p = notes_poll(h);
        assert_eq!((&p["chat"]["store"], &p["chat"]["gone"]), (&json!({}), &json!([format!("{}_0", id(4))])));
        send(&mut ws, json!({ "cmd": "set_chat_save", "on": false })).await;
        frame(&mut ws, "chat", |v| v["saved"] == false).await;

        // Over: the chat stays readable, what is written now isn't sent.
        tokio::task::spawn_blocking(move || drop(owner)).await.unwrap();
        let v = frame(&mut ws, "chat", |v| v["live"] == false).await;
        assert_eq!((&v["key"], &v["host"]), (&key, &json!(false)));
        send(&mut ws, json!({ "cmd": "chat_send", "key": key, "id": id(5), "text": "too late" })).await;
        let v = frame(&mut ws, "chat", |v| v["unsent"] != json!([])).await;
        assert_eq!(
            v["unsent"],
            json!([{ "id": id(5), "kind": "say", "text": "too late", "session": "ctl-talk", "reason": "over" }])
        );
        send(&mut ws, json!({ "cmd": "unsent_drop", "id": id(5) })).await;
        frame(&mut ws, "chat", |v| v["unsent"] == json!([])).await;
        send(&mut ws, json!({ "cmd": "chat_close", "key": key })).await;
        frame(&mut ws, "chat", |v| v["key"] == "").await;
        // The notes are the open project's again.
        send(&mut ws, json!({ "cmd": "note_delete", "key": "P1", "ids": [id(1), "nonsense"] })).await;
        frame(&mut ws, "notes", |v| v["key"] == "P1" && v["items"] == json!([])).await;
        assert_eq!(notes_poll(none)["store"], json!({ "notes": {}, "gone": [id(1)] }));
    });
    let _ = std::fs::remove_dir_all(&dir);
}

/// A window that hangs gets the newest notes when it reads on, not every state
/// it missed: with many notes a frame is over 500 KB.
#[test]
fn a_slow_window_gets_only_the_newest_notes() {
    let _serial = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    let port = start_server();
    let none = std::ptr::null_mut();
    let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
    rt.block_on(async {
        assert!(reamesh::reamesh_notes_load(none, c(&json!({ "key": "SLOW", "notes": {}, "chat": {} })).as_ptr()));
        for n in 0..300 {
            let add = json!({ "op": "add", "id": format!("{n:032x}"), "text": "\u{97F3}".repeat(500), "place": { "t": n, "q": n } });
            assert!(reamesh::reamesh_talk_cmd(none, c(&add).as_ptr()));
        }
        let (mut ws, _) = tokio_tungstenite::connect_async(authed(port)).await.unwrap();
        for step in 0..=20 {
            let places = json!({ format!("{:032x}", 0): { "pos": step, "label": "", "free": true } });
            reamesh::reamesh_notes_places(none, c(&places).as_ptr());
            tokio::time::sleep(Duration::from_millis(120)).await;
        }
        let mut frames = 0;
        loop {
            let v = frame(&mut ws, "notes", |_| true).await;
            frames += 1;
            if v["key"] == "SLOW" && v["items"][0]["pos"] == 20 {
                break;
            }
        }
        assert!(frames <= 10, "{frames} frames");
    });
}

fn ffi_poll() -> Option<String> {
    let p = reamesh::reamesh_ctl_poll();
    if p.is_null() {
        return None;
    }
    let s = unsafe { std::ffi::CStr::from_ptr(p) }
        .to_string_lossy()
        .into_owned();
    reamesh::reamesh_free_string(p);
    Some(s)
}
