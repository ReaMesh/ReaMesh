// Deleting notes with a way back: the rows go at once, the command goes out a few
// seconds later. Until then "Undo" is all it takes, and what is deleted meanwhile
// comes along. If the app closes or another project comes up in REAPER in that
// time, nothing was deleted.

import { useSyncExternalStore } from "react";

export const UNDO_MS = 5000;
/** A deletion that went out keeps its rows hidden until the frame agrees, or this
 *  long: the host may have refused it. */
const CONFIRM_MS = 10_000;

interface Batch {
  port: number;
  key: string;
  ids: string[];
  sent: boolean;
  timer: ReturnType<typeof setTimeout>;
}

let batches: Batch[] = [];
let hidden: ReadonlySet<string> = new Set();
const listeners = new Set<() => void>();

function update(next: Batch[]) {
  batches = next;
  hidden = new Set(next.flatMap((b) => b.ids));
  listeners.forEach((l) => l());
}

function drop(b: Batch) {
  if (!batches.includes(b)) return;
  clearTimeout(b.timer);
  update(batches.filter((x) => x !== b));
}

/** What can still be undone in this project. */
const waiting = (port: number, key: string) =>
  batches.find((b) => !b.sent && b.port === port && b.key === key);

/** Takes the notes off the list and sends their deletion UNDO_MS after the last one. */
export function deleteNotes(port: number, key: string, ids: string[], send: (ids: string[]) => void) {
  const before = waiting(port, key);
  if (before) clearTimeout(before.timer);
  const batch: Batch = {
    port,
    key,
    ids: [...(before?.ids ?? []), ...ids],
    sent: false,
    timer: setTimeout(() => {
      batch.sent = true;
      batch.timer = setTimeout(() => drop(batch), CONFIRM_MS);
      update(batches);
      send(batch.ids);
    }, UNDO_MS),
  };
  update([...batches.filter((b) => b !== before), batch]);
}

/** Brings back everything that has not been sent yet. */
export function undoDeletes(port: number, key: string) {
  const b = waiting(port, key);
  if (b) drop(b);
}

/** A new `notes` frame of this REAPER, `null` when it is gone: deletions made in
 *  another project are off, and those the frame agrees with are done. */
export function noteDeletesFrame(port: number, frame: { key: string; items: { id: string }[] } | null) {
  for (const b of [...batches]) {
    if (b.port !== port) continue;
    if (frame?.key !== b.key) drop(b);
    else if (b.sent && !frame.items.some((x) => b.ids.includes(x.id))) drop(b);
  }
}

function subscribe(cb: () => void): () => void {
  listeners.add(cb);
  return () => listeners.delete(cb);
}

export const hiddenNotes = () => hidden;

export function useHiddenNotes(): ReadonlySet<string> {
  return useSyncExternalStore(subscribe, hiddenNotes);
}

/** How many notes an undo would bring back. */
export const undoCount = (port: number, key: string) => waiting(port, key)?.ids.length ?? 0;

export function useUndoCount(port: number, key: string): number {
  return useSyncExternalStore(subscribe, () => undoCount(port, key));
}
