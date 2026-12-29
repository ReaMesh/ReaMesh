// The question before a join: the join screen's first page. The Lobby puts it here
// once the host answered its check, and App shows the join screen for it, so the
// Lobby is gone by then. One at a time. The password it holds never leaves memory.

import { useSyncExternalStore } from "react";
import type { Mode, SessionPreview } from "./types";

export interface JoinQuestion {
  /** The REAPER that joins. */
  port: number | null;
  session: string;
  name: string;
  /** What the `join` command names the session by. */
  target: { session_id: string } | { ticket: string };
  pass: string;
  /** The host's lasting peer id, and the name and colour it goes by. */
  hostId: string;
  hostName?: string;
  hostColor?: string;
  /** The announced size, for a host whose answer lacks it. */
  bytes?: number;
  /** Found on a relay's list: which relays, and the operator's name for the
   *  host's key. The host's name is its own word, this is the relay's. */
  via?: { names: string; keyLabel: string };
  /** The invite code as it was typed; this way may run over the host's relay. */
  code?: string;
  /** What the host said comes along (null from an old one). */
  preview?: SessionPreview | null;
}

/** asking: nobody has answered yet. sent: REAPER has been told to join.
 *  under way: REAPER is at it, the question is history. */
export type JoinStage = "asking" | "sent" | "under way";

export type JoinAsk = JoinQuestion & { stage: JoinStage };

let ask: JoinAsk | null = null;
let left: { ask: JoinAsk; at: number } | null = null;
const listeners = new Set<() => void>();

function set(next: JoinAsk | null) {
  if (next === ask) return;
  ask = next;
  listeners.forEach((l) => l());
}

export function askToJoin(question: JoinQuestion) {
  left = null;
  set({ ...question, stage: "asking" });
}

export function joinSent() {
  if (ask) set({ ...ask, stage: "sent" });
}

/** Back to the Lobby, which finds what was typed there as it was. */
export function dropAsk() {
  if (ask?.stage === "asking") left = { ask, at: Date.now() };
  set(null);
}

/** What the question comes to when its REAPER is in `mode`; `gone` = that REAPER is. */
export function askAfter(now: JoinAsk | null, mode: Mode | "gone"): JoinAsk | null {
  if (!now) return null;
  const waits = mode === "idle" || mode === "browsing";
  if (now.stage === "asking") return waits ? now : null;
  // The join has begun: its host stays on the screen until the end of it.
  if (mode === "downloading") return now.stage === "sent" ? { ...now, stage: "under way" } : now;
  return waits && now.stage === "sent" ? now : null;
}

export function followAsk(mode: Mode | "gone") {
  set(askAfter(ask, mode));
}

/** The screens take a moment to change. Later the Lobby starts fresh. */
const BACK_MS = 1500;

/** The question that was just left, for the Lobby to pick up where it was. */
export function justLeft(): JoinAsk | null {
  return left && Date.now() - left.at < BACK_MS ? left.ask : null;
}

export function useJoinAsk(): JoinAsk | null {
  return useSyncExternalStore(
    (l) => {
      listeners.add(l);
      return () => listeners.delete(l);
    },
    () => ask,
  );
}
