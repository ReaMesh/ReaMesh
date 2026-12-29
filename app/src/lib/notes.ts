// The project's notes as the extension's core reports them (the `notes` frame): the
// running session's, or without one those of the project open in REAPER. They are
// written in REAPER; the app lists them, ticks them off and deletes them.

import { entries, num, str, withText, type Unsent } from "./chat";

export interface Note {
  /** The host's running number, new with every change; `first` is the one the
   *  note was added with. */
  n: number;
  first: number;
  id: string;
  who: string;
  name: string;
  color: string;
  ts: number;
  text: string;
  done: boolean;
  /** Project seconds, and the same in this user's ruler format. Missing until
   *  the extension has placed it. */
  pos: number | null;
  label: string;
  /** Not on an item. */
  free: boolean;
  mine: boolean;
  /** An own change the host hasn't confirmed yet. */
  pending: boolean;
}

export interface NotesFrame {
  /** Names the open project; "" = none. */
  key: string;
  me: string;
  /** Changes are taken right now. */
  live: boolean;
  /** False when the host is too old for notes. */
  write: boolean;
  /** This user may delete everybody's: the host, or no session. */
  host: boolean;
  items: Note[];
  unsent: Unsent[];
}

export function normalizeNotes(msg: Record<string, unknown>): NotesFrame {
  return {
    key: str(msg.key),
    me: str(msg.me),
    live: msg.live === true,
    write: msg.write === true,
    host: msg.host === true,
    items: entries<Note>(msg.items)
      .map((x) => ({
        ...withText(x),
        who: str(x.who),
        name: str(x.name),
        color: str(x.color),
        label: str(x.label),
        first: num(x.first),
        pos: typeof x.pos === "number" ? x.pos : null,
      }))
      .sort(byPlace),
    unsent: entries<Unsent>(msg.unsent).map(withText),
  };
}

/** In the order of the song; the id decides between two at one place. */
export function byPlace(a: Pick<Note, "pos" | "id">, b: Pick<Note, "pos" | "id">): number {
  const at = (a.pos ?? Infinity) - (b.pos ?? Infinity);
  if (at) return at || 0;
  return a.id < b.id ? -1 : a.id > b.id ? 1 : 0;
}

/** Notes can be written and changed: the session's host takes them, or there is no
 *  session. Without this the HUD keeps "Ping with a note". */
export const notesWritable = (notes: NotesFrame | undefined | null): notes is NotesFrame =>
  !!notes?.key && notes.live && notes.write;

/** Open and done notes, without the ones a deletion has already taken off. */
export function splitNotes(items: Note[], hidden: ReadonlySet<string>): { open: Note[]; done: Note[] } {
  const shown = items.filter((x) => !hidden.has(x.id));
  return { open: shown.filter((x) => !x.done), done: shown.filter((x) => x.done) };
}
