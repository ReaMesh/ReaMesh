// Connection manager: keeps a WebSocket to every running REAPER instance's
// ReaMesh control server (ports 47415-47418, one per instance) and exposes
// them as a tiny external store for React.
//
// Session state stays in the extension; this module only transports it.
// Commands go out as JSON ({cmd:"host"|"join"|"leave"|"browse"|"set_profile"});
// the extension streams back one `state` message whenever anything changes.

import { useSyncExternalStore } from "react";
import { invoke } from "@tauri-apps/api/core";
import { normalizeRelay, normalizeState, type ExtState, type Instance } from "./types";
import { getProfile } from "./profile";
import { getOverlaySettings, subscribeOverlaySettings } from "./overlaySettings";
import { changedPorts, ctlListening, openCtlSocket, type CtlStamps } from "./ctlSocket";
import { getRelays, noteRelayInfo, subscribeRelays } from "./relays";
import { getHiddenRelays, noteRelayLists, subscribeHiddenRelays } from "./relayLists";
import { getMediaFolder, subscribeMediaFolder } from "./mediaFolder";
import { getChatSave, onChatSaveSwitched } from "./chatSave";
import { getJoinOwnTab, subscribeJoinOwnTab } from "./joinTab";
import { subscribeLang, t } from "./i18n";
import { normalizeChat } from "./chat";
import { normalizeNotes } from "./notes";
import { noteDeletesFrame } from "./noteDeletes";
import { kicksFrame } from "./kicks";
import { PROTO } from "./version";

const ALL_PORTS = [47415, 47416, 47417, 47418];
/** `watchPorts` finds a starting REAPER at once; this scan is for what it can't
 *  see: another instance while one is connected, an extension without a token. */
const RETRY_MS = 2000;
/** Retry unused ports less often after repeated refusals. This avoids
 *  unnecessary wakeups and loopback TIME_WAIT entries when fewer than four
 *  REAPER instances are running. */
const BACKOFF_AFTER = 3;
const BACKOFF_MS = 10000;
/** After "Open REAPER", scan this often for this long, so the extension is
 *  picked up as soon as it binds its port. */
const FAST_SCAN_MS = 500;
const FAST_SCAN_FOR_MS = 15000;

// VITE_CTL_PORT pins this window to one REAPER instance. Without it,
// scan all control ports and offer an instance switcher.
const pinnedPort = Number(import.meta.env.VITE_CTL_PORT) || 0;
const PORTS = pinnedPort ? [pinnedPort] : ALL_PORTS;

interface StoreState {
  instances: Instance[];
  activePort: number | null;
}

const sockets = new Map<number, WebSocket>();
/** Ports whose connection attempt has no socket yet, with the attempt's number:
 *  a newer attempt on the same port replaces it. */
const opening = new Map<number, number>();
let attempts = 0;
const live = new Map<number, Instance>();
let activePort: number | null = null;
let snapshot: StoreState = { instances: [], activePort: null };
const listeners = new Set<() => void>();
let started = false;
/** Consecutive failed connects per port, and the wall-clock time we may next
 *  retry it. Reset the moment a port answers. */
const failures = new Map<number, { count: number; nextAt: number }>();

// `normalizeState` (version-skew hardening of the state frame) lives in
// lib/types.ts next to the frame's shape, where it is unit-testable without
// pulling this module's Tauri wiring into the test runner.

function emit() {
  // Stable instance order (by port) so the UI never reshuffles.
  snapshot = {
    instances: [...live.values()].sort((a, b) => a.port - b.port),
    activePort,
  };
  listeners.forEach((l) => l());
}

function ensureActive() {
  if (activePort !== null && live.has(activePort)) return;
  const first = [...live.keys()].sort((a, b) => a - b)[0];
  activePort = first ?? null;
}

/** `fresh`: an extension just opened this port, so neither the backoff nor an
 *  attempt from before that counts. */
function connect(port: number, fresh = false) {
  if (sockets.has(port)) return;
  if (!fresh) {
    if (opening.has(port)) return;
    const fail = failures.get(port);
    // The backoff only spares unused ports while some REAPER is connected; with
    // none, the app is waiting for one and every port is worth the fast cadence.
    if (live.size > 0 && fail && fail.count >= BACKOFF_AFTER && Date.now() < fail.nextAt) return;
  }
  const attempt = ++attempts;
  opening.set(port, attempt);
  void openPort(port, () => opening.get(port) === attempt);
}

async function openPort(port: number, current: () => boolean) {
  let ws: WebSocket | null = null;
  try {
    if ((await ctlListening(port)) && current()) ws = await openCtlSocket(port);
  } catch {
    ws = null;
  }
  if (!current()) {
    ws?.close();
    return;
  }
  opening.delete(port);
  if (ws) attach(port, ws);
  else noteFailure(port);
}

let stamps: CtlStamps = {};
let watching = false;

/** While no REAPER is connected, connect the moment an extension opens a port,
 *  however REAPER was started. */
async function watchPorts() {
  if (watching) return;
  watching = true;
  try {
    while (live.size === 0) {
      const now = await invoke<CtlStamps | undefined>("ctl_changed", { seen: stamps });
      if (!now) return;
      for (const port of changedPorts(stamps, now)) if (PORTS.includes(port)) connect(port, true);
      stamps = now;
    }
  } catch {
    // No backend (a browser preview): the scan has to find it.
  } finally {
    watching = false;
  }
}

function attach(port: number, ws: WebSocket) {
  sockets.set(port, ws);

  ws.onopen = () => {
    failures.delete(port);
    live.set(port, { port });
    ensureActive();
    sendProfile(port);
    sendTint(port);
    sendCursors(port);
    sendHud(port);
    sendRelays(port);
    sendRelayListing(port);
    sendMediaFolder(port);
    sendJoinTab(port);
    sendAskTexts(port);
    sendNotes(port);
    sendChatSave(port);
    emit();
  };
  ws.onmessage = (ev) => {
    let msg: Record<string, unknown>;
    try {
      msg = JSON.parse(String(ev.data));
    } catch {
      return;
    }
    const inst = live.get(port) ?? { port };
    if (msg.type === "hello") {
      // Greeted without the run token (`auth: false`): the extension only
      // says which build it is. A build of another protocol stays, so the
      // version-mismatch screen can name it; one of ours is useless without
      // the token, so drop it and fetch the token again on the next scan.
      if (msg.auth === false && msg.proto === PROTO) {
        ws.close();
        return;
      }
      inst.pid = Number(msg.pid) || undefined;
      inst.version = typeof msg.version === "string" ? msg.version : undefined;
      inst.proto = typeof msg.proto === "number" ? msg.proto : undefined;
    } else if (msg.type === "state") {
      inst.state = normalizeState(msg);
      kicksFrame(port, inst.state);
    } else if (msg.type === "busy") {
      // Watchdog from the control server: REAPER's main thread stopped
      // ticking (usually a modal dialog waiting for an answer over there).
      inst.busy = Boolean(msg.busy);
    } else if (msg.type === "action") {
      // A REAMESH_* action pressed in REAPER that the app carries out (show
      // the window, flip a setting). Not state: nothing to store.
      const action = typeof msg.action === "string" ? msg.action : "";
      const show = typeof msg.show === "boolean" ? msg.show : undefined;
      for (const l of actionListeners) l({ action, show, port });
      return;
    } else if (msg.type === "chat") {
      inst.chat = normalizeChat(msg);
    } else if (msg.type === "notes") {
      inst.notes = normalizeNotes(msg);
      noteDeletesFrame(port, inst.notes);
    } else if (msg.type === "relay") {
      // The hosting run's relay reservations, the latest relay test and what
      // the relays said about themselves.
      inst.relay = normalizeRelay(msg);
      noteRelayInfo(inst.relay.info);
      noteRelayLists(inst.relay.lists);
    }
    live.set(port, inst);
    ensureActive();
    emit();
  };
  ws.onclose = () => {
    sockets.delete(port);
    noteDeletesFrame(port, null);
    kicksFrame(port, null);
    // Only a port that never answered counts toward the backoff; an instance
    // that was live and went away deserves the fast cadence back.
    if (live.delete(port)) {
      failures.delete(port);
      ensureActive();
      emit();
    } else {
      noteFailure(port);
    }
    void watchPorts();
  };
  ws.onerror = () => ws.close();
}

function noteFailure(port: number) {
  const count = (failures.get(port)?.count ?? 0) + 1;
  failures.set(port, { count, nextAt: Date.now() + BACKOFF_MS });
}

const scan = () => PORTS.forEach((port) => connect(port));
let fastTimer: ReturnType<typeof setInterval> | null = null;

/** Scan every FAST_SCAN_MS for a while, ignoring the backoff: REAPER was just
 *  launched from the app and will open its control port any moment. */
export function scanSoon() {
  failures.clear();
  if (fastTimer) clearInterval(fastTimer);
  const until = Date.now() + FAST_SCAN_FOR_MS;
  fastTimer = setInterval(() => {
    if (Date.now() >= until) {
      clearInterval(fastTimer!);
      fastTimer = null;
      return;
    }
    scan();
  }, FAST_SCAN_MS);
  scan();
}

export function startScanning() {
  if (started) return;
  started = true;
  scan();
  void watchPorts();
  setInterval(scan, RETRY_MS);
  // Lock marks, cursors and notes are drawn by the extension, so push those toggles to
  // every connected instance whenever they change (the initial values ride
  // ws.onopen).
  subscribeOverlaySettings(() => {
    const { tint, cursors, shareCursor } = getOverlaySettings();
    if (tint !== lastTintSent) {
      lastTintSent = tint;
      for (const p of sockets.keys()) sendTint(p);
    }
    const c = `${cursors}:${shareCursor}`;
    if (c !== lastCursorsSent) {
      lastCursorsSent = c;
      for (const p of sockets.keys()) sendCursors(p);
    }
    const { hud } = getOverlaySettings();
    if (hud !== lastHudSent) {
      lastHudSent = hud;
      for (const p of sockets.keys()) sendHud(p);
    }
    const { notes } = getOverlaySettings();
    if (notes !== lastNotesSent) {
      lastNotesSent = notes;
      for (const p of sockets.keys()) sendNotes(p);
    }
  });
}

// Relays changed in Settings: every extension gets the new list.
subscribeRelays(() => {
  for (const p of sockets.keys()) sendRelays(p);
});

/** Hand the configured relays (codes, keys included: the extension needs
 *  them to authenticate) to one extension. */
export function sendRelays(port: number) {
  send({ cmd: "set_relays", codes: getRelays().map((c) => c.code) }, port);
}

// The user took a session off a relay's list, or put it back. A running
// hosting run acts on it at once.
subscribeHiddenRelays(() => {
  for (const p of sockets.keys()) sendRelayListing(p);
});

/** Which relays' lists this install's sessions stay off. Until an extension has
 *  heard this, it lists nothing. */
export function sendRelayListing(port: number) {
  send({ cmd: "relay_listing", hidden: getHiddenRelays() }, port);
}

// Where hosting puts copied media: every extension follows the choice at once.
subscribeMediaFolder(() => {
  for (const p of sockets.keys()) sendMediaFolder(p);
});

export function sendMediaFolder(port: number) {
  const { mode, folder } = getMediaFolder();
  send({ cmd: "set_media_folder", mode, folder: folder.trim() }, port);
}

// Where the next joined session opens: every extension follows the choice at once.
subscribeJoinOwnTab(() => {
  for (const p of sockets.keys()) sendJoinTab(p);
});

export function sendJoinTab(port: number) {
  send({ cmd: "set_join_tab", own: getJoinOwnTab() }, port);
}

// REAPER asks before something there ends the session, in this app's language.
subscribeLang(() => {
  for (const p of sockets.keys()) sendAskTexts(p);
});

export function sendAskTexts(port: number) {
  send(
    {
      cmd: "set_ask_texts",
      stay: t("reaperAskStay"),
      host: { title: t("reaperAskHostTitle"), body: t("reaperAskHostBody"), leave: t("stopHosting") },
      guest: { title: t("reaperAskGuestTitle"), body: t("reaperAskGuestBody"), leave: t("leaveSession") },
      host_quit: {
        title: t("reaperAskHostQuitTitle"),
        body: t("reaperAskHostQuitBody"),
        leave: t("stopHosting"),
      },
      guest_quit: {
        title: t("reaperAskGuestQuitTitle"),
        body: t("reaperAskGuestQuitBody"),
        leave: t("leaveSession"),
      },
    },
    port,
  );
}

// Saving the chat in the project was switched on or off here. Off, a running
// session's host also takes what is saved out of the project; a choice merely
// passed on when connecting never does that.
onChatSaveSwitched(() => {
  const on = getChatSave();
  for (const p of sockets.keys()) send({ cmd: "set_chat_save", on, ...(!on && { forget: true }) }, p);
});

/** Until an extension has heard this, it doesn't save the chat. */
export function sendChatSave(port: number) {
  send({ cmd: "set_chat_save", on: getChatSave() }, port);
}

let lastTintSent: boolean | null = null;
let lastCursorsSent: string | null = null;
let lastHudSent: boolean | null = null;
let lastNotesSent: boolean | null = null;

/** A REAMESH_* action from REAPER for the app to carry out. */
export interface ExtAction {
  action: string;
  show?: boolean;
  /** The REAPER it was pressed in. */
  port: number;
}
const actionListeners = new Set<(a: ExtAction) => void>();

/** Listen for actions pressed in REAPER. Only the main window should: every
 *  window has its own connection and gets each one. */
export function onExtAction(cb: (a: ExtAction) => void): () => void {
  actionListeners.add(cb);
  return () => actionListeners.delete(cb);
}

/** Tell the extension whether the HUD is on (its toggle action shows it). */
export function sendHud(port: number) {
  send({ cmd: "set_hud", on: getOverlaySettings().hud }, port);
}

/** Tell the extension whether to show and share mouse cursors in REAPER. */
export function sendCursors(port: number) {
  const { cursors, shareCursor } = getOverlaySettings();
  send({ cmd: "set_cursors", show: cursors, share: shareCursor }, port);
}

/** Tell the extension whether to show the project's notes in the arrange view. */
export function sendNotes(port: number) {
  send({ cmd: "set_notes", show: getOverlaySettings().notes }, port);
}

/** Tell the extension whether to mark items someone else is editing. */
export function sendTint(port?: number) {
  const cmd = { cmd: "set_tint", on: getOverlaySettings().tint };
  if (port !== undefined) {
    send(cmd, port);
  } else {
    for (const p of sockets.keys()) send(cmd, p);
  }
}

export function send(cmd: Record<string, unknown>, port?: number) {
  const target = port ?? activePort;
  if (target === null) return;
  const ws = sockets.get(target);
  if (ws && ws.readyState === WebSocket.OPEN) ws.send(JSON.stringify(cmd));
}

/** To every REAPER this window is connected to. */
export function sendAll(cmd: Record<string, unknown>) {
  for (const p of sockets.keys()) send(cmd, p);
}

/** Until every connected REAPER's state says it is `done`, or the time is up. */
export function waitForInstances(done: (state: ExtState) => boolean, timeoutMs: number): Promise<void> {
  return new Promise((resolve) => {
    const check = () => {
      if ([...live.values()].every((i) => !i.state || done(i.state))) finish();
    };
    const finish = () => {
      clearTimeout(timer);
      listeners.delete(check);
      resolve();
    };
    const timer = setTimeout(finish, timeoutMs);
    listeners.add(check);
    check();
  });
}

export function sendProfile(port?: number) {
  const { name, color } = getProfile();
  const cmd = { cmd: "set_profile", name, color };
  if (port !== undefined) {
    send(cmd, port);
  } else {
    for (const p of sockets.keys()) send(cmd, p);
  }
}

export function getActivePort(): number | null {
  return activePort;
}

export function setActivePort(port: number) {
  if (live.has(port)) {
    activePort = port;
    emit();
  }
}

export function getConnections(): StoreState {
  return snapshot;
}

export function useConnections(): StoreState {
  return useSyncExternalStore(
    (cb) => {
      listeners.add(cb);
      return () => listeners.delete(cb);
    },
    () => snapshot,
  );
}

export function useActiveInstance(): Instance | null {
  const { instances, activePort: active } = useConnections();
  return instances.find((i) => i.port === active) ?? null;
}
