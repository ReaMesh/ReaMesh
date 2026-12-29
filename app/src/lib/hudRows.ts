// The rows below the HUD's footer: pings, messages and notes from the others, each
// for a few seconds. What is in them, how long they stay, and which one gives way.

import type { ChatMessage } from "./chat";
import type { Note } from "./notes";
import type { PingEntry } from "./types";

/** How long a row stays on screen, and how many at once. */
export const ROW_SHOW_MS = 8000;
export const ROW_MAX = 3;
/** After the pointer leaves a held row, it stays at least this much longer. */
export const ROW_LINGER_MS = 2000;

export type HudRow = { key: string; left: number } & (
  | { kind: "ping"; ping: PingEntry; kept?: boolean }
  | { kind: "message"; msg: ChatMessage }
  | { kind: "note"; note: Note }
);

export const messageRow = (msg: ChatMessage): HudRow => ({
  kind: "message",
  key: msg.id,
  left: ROW_SHOW_MS,
  msg,
});

/** One row per person: a newer note takes the place of their last one. */
export const noteRow = (note: Note): HudRow => ({
  kind: "note",
  key: `note:${note.who}`,
  left: ROW_SHOW_MS,
  note,
});

export function addRows(rows: HudRow[], fresh: HudRow[]): HudRow[] {
  let next = rows;
  for (const row of fresh) {
    next = next.some((r) => r.key === row.key)
      ? next.map((r) => (r.key === row.key ? row : r))
      : [...next, row];
  }
  return next.slice(-ROW_MAX);
}

/** `ms` have passed. A ping's time runs in any case, it is about this moment; a
 *  message or a note counts only while the row can be `seen`. */
export function tickRows(rows: HudRow[], ms: number, seen: boolean): HudRow[] {
  return rows
    .map((r) => (r.kind === "ping" || seen ? { ...r, left: r.left - ms } : r))
    .filter((r) => r.left > 0);
}

/** The pointer has left the rows. */
export function releaseRows(rows: HudRow[]): HudRow[] {
  return rows.map((r) => (r.left < ROW_LINGER_MS ? { ...r, left: ROW_LINGER_MS } : r));
}

/** The rows as the frames have them now: a cleared message, one that has been
 *  read, a deleted note and a ticked off one go, a changed note shows its new
 *  text and place. */
export function currentRows(rows: HudRow[], messages: ChatMessage[], read: number, notes: Note[]): HudRow[] {
  let same = true;
  const next = rows.flatMap((r): HudRow[] => {
    if (r.kind === "message") {
      if (r.msg.n > read && messages.some((m) => m.id === r.msg.id)) return [r];
    } else if (r.kind === "note") {
      const note = notes.find((x) => x.id === r.note.id);
      if (note === r.note) return [r];
      if (note && !note.done) {
        same = false;
        return [{ ...r, note }];
      }
    } else return [r];
    same = false;
    return [];
  });
  return same ? rows : next;
}

/** Up to which of the host's numbers a list has been looked through, for the
 *  others' entries and for one's own. `key` says which list. */
export interface Marks {
  key: string;
  theirs: number;
  own: number;
}

export const marksAt = (key: string, n: number): Marks => ({ key, theirs: n, own: n });

/** Everything up to `n` is history, looked through or not. */
export const marksFrom = (m: Marks, n: number): Marks => ({
  key: m.key,
  theirs: Math.max(m.theirs, n),
  own: Math.max(m.own, n),
});

/** What a new frame brought: the others' entries in the host's order, and whether
 *  the host has confirmed one of one's own. With `hold` (this user is recording)
 *  the others' wait for a later frame. */
export function sift<T extends { who: string }>(
  items: T[],
  nr: (x: T) => number,
  marks: Marks,
  me: string,
  hold: boolean,
): { fresh: T[]; confirmed: boolean; marks: Marks } {
  const top = items.reduce((n, x) => Math.max(n, nr(x)), 0);
  return {
    fresh: hold
      ? []
      : items.filter((x) => x.who !== me && nr(x) > marks.theirs).sort((a, b) => nr(a) - nr(b)),
    confirmed: items.some((x) => x.who === me && nr(x) > marks.own),
    marks: {
      key: marks.key,
      theirs: hold ? marks.theirs : Math.max(marks.theirs, top),
      own: Math.max(marks.own, top),
    },
  };
}
