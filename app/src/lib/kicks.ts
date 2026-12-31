// Removing someone from the session with a way back: they stay for a few seconds,
// then the command goes out. Until then "Undo" is all it takes. Whoever leaves by
// themselves in that time, and the end of the session, settle it without one; so
// does closing the app, which ends the session it hosts.

import { useSyncExternalStore } from "react";
import { UNDO_MS } from "./noteDeletes";
import type { ExtState } from "./types";

interface Waiting {
  ids: string[];
  timer: ReturnType<typeof setTimeout>;
}

const NOBODY: string[] = [];
const byPort = new Map<number, Waiting>();
const listeners = new Set<() => void>();

function put(port: number, next: Waiting | null) {
  const before = byPort.get(port);
  if (before && before.timer !== next?.timer) clearTimeout(before.timer);
  if (next) byPort.set(port, next);
  else if (!byPort.delete(port)) return;
  listeners.forEach((l) => l());
}

/** Removes `id` UNDO_MS from now, together with those who are still waiting. */
export function kickLater(port: number, id: string, send: (id: string) => void) {
  const ids = [...kicksWaiting(port).filter((x) => x !== id), id];
  const timer = setTimeout(() => {
    const now = kicksWaiting(port);
    put(port, null);
    now.forEach(send);
  }, UNDO_MS);
  put(port, { ids, timer });
}

/** Everybody still waiting stays. */
export const undoKicks = (port: number) => put(port, null);

/** Keeps those `stays` is true for, and the time they have. */
function keep(port: number, stays: (id: string) => boolean) {
  const w = byPort.get(port);
  const ids = w?.ids.filter(stays);
  if (!w || !ids || ids.length === w.ids.length) return;
  put(port, ids.length > 0 ? { ...w, ids } : null);
}

/** Something else happens to this person: they are blocked instead. */
export const dropKick = (port: number, id: string) => keep(port, (x) => x !== id);

/** A new `state` frame of this REAPER, `null` when it is gone. */
export function kicksFrame(port: number, state: Pick<ExtState, "mode" | "peers"> | null) {
  keep(port, (id) => state?.mode === "hosting" && state.peers.some((p) => p.id === id));
}

/** The ids of those about to be removed, in the order they were picked. */
export const kicksWaiting = (port: number | null): string[] =>
  (port != null && byPort.get(port)?.ids) || NOBODY;

export function useKicks(port: number | null): string[] {
  return useSyncExternalStore(
    (cb) => {
      listeners.add(cb);
      return () => listeners.delete(cb);
    },
    () => kicksWaiting(port),
  );
}
