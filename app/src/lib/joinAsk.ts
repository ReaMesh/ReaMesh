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

/** Back to the Lobby, which finds what was typed there as it was, unless something
 *  else is on its way there. */
export function dropAsk(keep = true) {
  if (ask) left = keep ? { ask, at: Date.now() } : null;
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
  const next = askAfter(ask, mode);
  // The join failed or was cancelled: that leads back to the Lobby as well.
  if (!next && (mode === "idle" || mode === "browsing")) dropAsk();
  else set(next);
}

/** The screens take a moment to change. Later the Lobby starts fresh. */
const BACK_MS = 1500;
/** After a join REAPER looks for the sessions anew, so their cards come later. */
const FOUND_AGAIN_MS = 20_000;

/** The question that was just left, for the Lobby to pick up where it was. */
export function justLeft(): JoinAsk | null {
  if (!left) return null;
  const waits = left.ask.stage === "under way" && left.ask.code === undefined;
  return Date.now() - left.at < (waits ? FOUND_AGAIN_MS : BACK_MS) ? left.ask : null;
}

/** The free space a download leaves on the disk (`DISK_RESERVE` in the core). */
const RESERVE = 256 * 1024 * 1024;

/** How much room is missing for the project, in whole megabytes. */
export function missingRoom({ needed = 0, free = 0 }: Pick<SessionPreview, "needed" | "free">): number {
  return Math.max(1, Math.ceil((needed + RESERVE - free) / 1e6)) * 1e6;
}

/** What a relay calls the host, when that isn't the name the host goes by. */
export function otherName(keyLabel: string | undefined, hostName: string): string {
  const label = keyLabel?.trim() ?? "";
  return label.toLowerCase() === hostName.trim().toLowerCase() ? "" : label;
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
