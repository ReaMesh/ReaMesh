// The Lobby's "last session" block: which session just ended or never began, why,
// and where the guest's copy of it is. A module store, since the Lobby remounts on every screen
// change and the frame that says why is gone by the next one. One per REAPER
// instance. Cleared by a new session or the block's X.

import { useSyncExternalStore } from "react";
import { shownUnsent, type ChatFrame } from "./chat";
import type { ExtState, LogEntry } from "./types";

export interface LastSession {
  name: string;
  /** Why it ended; null = the guest left by themselves. */
  reason: LogEntry | null;
  /** The guest's copy (absolute folder); "" when there is none to offer. */
  dir: string;
  /** That folder is a linked copy of the user's, not a temporary one. */
  linked: boolean;
}

/** A way back that ended with the session's folder itself: the block shows why. */
const COPY_REFUSALS = ["local_copy_changed", "linked_copy_missing", "linked_copy_foreign"];
const RETRY_ENDINGS = new Set([
  "reconnect_failed",
  "host_lost",
  "linked_copy_busy",
  "linked_copy_unsaved",
  "linked_copy_open",
  ...COPY_REFUSALS,
]);

/** The core won't take that folder as it is: only the join question can go on. */
export const isCopyRefusal = (reason: LogEntry | null) =>
  !!reason && COPY_REFUSALS.includes(reason.code);

/** The one way back into that session its row offers, if there is one: straight in, or
 *  through the join question, which is what a refused folder needs. */
export function wayBack(
  reason: LogEntry | null,
  canReconnect: boolean,
  canAsk: boolean,
): "reconnect" | "join" | null {
  if (isCopyRefusal(reason) && canAsk) return "join";
  return canReconnect ? "reconnect" : null;
}

/** An end nobody needs to look into: the host's own farewell, or this user going to
 *  another project in REAPER. */
export const isCalmEnd = (reason: LogEntry | null) =>
  !!reason && ["host_ended", "project_changed"].includes(reason.code);

/** What the extension is doing at first when the host vanishes: retrying, with
 *  no error to read the reason from. It shows when that fails some other way. */
const HOST_LOST: LogEntry = { code: "host_lost", params: {}, text: "Lost the connection to the host." };

/** The block's answer to one state frame. `before` is the previous frame of this
 *  instance, null when there is none to compare with. */
export function lastSessionAfter(
  before: ExtState | null,
  now: ExtState,
  block: LastSession | null,
): LastSession | null {
  if (now.mode === "hosting" || now.mode === "client") return null;
  const wasGuest = before?.mode === "client";
  if (wasGuest || before?.mode === "hosting") {
    const lost = now.reconnecting || now.mode === "downloading";
    const reason = now.error ?? (lost ? HOST_LOST : null);
    // A host stopping is no news; only a session that ended on its own is.
    if (!wasGuest && !reason) return null;
    // Still loading: that folder isn't a whole copy of anything yet.
    const whole = !before.loading;
    return {
      name: before.session,
      reason,
      dir: wasGuest && whole ? (before.session_dir ?? "") : "",
      linked: wasGuest && !!before.session_linked,
    };
  }
  // A join of something new. A rejoin comes straight from the retry.
  if (now.mode === "downloading" && before?.mode === "browsing" && !before.reconnecting) return null;
  // The retry gave up or was cancelled: same session, newer reason.
  if (block && now.error && RETRY_ENDINGS.has(now.error.code)) {
    return { ...block, reason: now.error };
  }
  // A join that failed on the way. The way back into the block's own session isn't
  // one: that keeps the reason it ended for.
  if (before?.mode === "downloading" && now.error && before.session && before.session !== block?.name) {
    return { name: before.session, reason: now.error, dir: "", linked: false };
  }
  return block;
}

/** This frame begins another session, not a way back into the last one. */
export function startsSession(before: ExtState | null, now: ExtState): boolean {
  const busy = (s: ExtState) => s.mode === "hosting" || s.mode === "client" || s.mode === "downloading";
  return !!before && !busy(before) && !before.reconnecting && busy(now);
}

const byPort = new Map<number, LastSession>();
const listeners = new Set<() => void>();

export function getLastSession(port: number): LastSession | null {
  return byPort.get(port) ?? null;
}

export function setLastSession(port: number, value: LastSession | null) {
  if (value) byPort.set(port, value);
  else byPort.delete(port);
  listeners.forEach((l) => l());
}

export function useLastSession(port: number | null): LastSession | null {
  return useSyncExternalStore(
    (l) => {
      listeners.add(l);
      return () => listeners.delete(l);
    },
    () => (port == null ? null : getLastSession(port)),
  );
}

// The chat of that session has a row of its own, which can be put away too. The chat
// itself stays with the extension until the next session, so what is remembered here
// is only which one not to show: also across a restart of the app, REAPER has it still.
const HIDDEN_KEY = "reamesh.hiddenChat";

function readHidden(): Record<string, string> {
  try {
    const v = JSON.parse(localStorage.getItem(HIDDEN_KEY) ?? "null") as unknown;
    return v && typeof v === "object" ? (v as Record<string, string>) : {};
  } catch {
    return {};
  }
}

let hidden = readHidden();

function writeHidden(next: Record<string, string>) {
  hidden = next;
  try {
    localStorage.setItem(HIDDEN_KEY, JSON.stringify(next));
  } catch {
    // Without storage it stays away until the app closes.
  }
  listeners.forEach((l) => l());
}

export function hideChat(port: number, key: string) {
  writeHidden({ ...hidden, [port]: key });
}

/** In a session again: its chat gets its row back when that ends, also when it is
 *  the same one. */
export function unhideChat(port: number) {
  if (!(port in hidden)) return;
  const { [port]: _, ...rest } = hidden;
  writeHidden(rest);
}

export function useHiddenChat(port: number | null): string {
  return useSyncExternalStore(
    (l) => {
      listeners.add(l);
      return () => listeners.delete(l);
    },
    () => (port == null ? "" : (hidden[port] ?? "")),
  );
}

/** Whether the last session's chat has something to show. One that was put away comes
 *  back for a message that never went out: this row is the only way to it. */
export function lastChatShows(
  chat: Pick<ChatFrame, "key" | "items" | "unsent">,
  hiddenKey: string,
  between: boolean,
): boolean {
  if (shownUnsent(chat.unsent, ["say"], between).length > 0) return true;
  return chat.items.length > 0 && (!hiddenKey || chat.key !== hiddenKey);
}
