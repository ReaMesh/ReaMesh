// The rows below the HUD's footer as they come and go: what the frames bring goes
// in, time takes it out again. The rules are in lib/hudRows.ts.

import { useEffect, useRef, useState } from "react";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { newest, type ChatFrame } from "@/lib/chat";
import {
  ROW_SHOW_MS,
  addRows,
  currentRows,
  marksAt,
  marksFrom,
  messageRow,
  noteRow,
  releaseRows,
  sift,
  tickRows,
  type HudRow,
  type Marks,
} from "@/lib/hudRows";
import type { NotesFrame } from "@/lib/notes";
import type { ExtState } from "@/lib/types";

const TICK_MS = 250;
/** How long an icon shows the check that says the host has it. */
const CHECK_MS = 1500;

/** The HUD's window hides while REAPER isn't in front. */
async function onScreen(): Promise<boolean> {
  try {
    return (await getCurrentWindow().isVisible()) !== false;
  } catch {
    return true; // Plain-browser development has no Tauri window API.
  }
}

export function useHudRows(
  state: ExtState | null,
  chat: ChatFrame | null,
  notes: NotesFrame | null,
  collapsed: boolean,
  /** The chat field is open, with the last messages below it. */
  chatOpen: boolean,
) {
  const [rows, setRows] = useState<HudRow[]>([]);
  // The remaining times move on in here without a render.
  const live = useRef<HudRow[]>([]);
  const update = (next: HudRow[]) => {
    live.current = next;
    setRows(next);
  };

  // Each ping shows once (keyed by its time + id, so a REAPER restart's fresh
  // ids can't collide with old ones). Nothing of it is ever written into the
  // project.
  const seenPings = useRef(new Set<string>());
  const pings = state?.pings;
  useEffect(() => {
    if (!pings?.length) return;
    const fresh: HudRow[] = [];
    for (const ping of pings) {
      const key = `${ping.at}:${ping.id}`;
      if (seenPings.current.has(key)) continue;
      seenPings.current.add(key);
      // A HUD that connects late shows only what is still current.
      if (Date.now() - ping.at < ROW_SHOW_MS) fresh.push({ kind: "ping", key, left: ROW_SHOW_MS, ping });
    }
    if (fresh.length) update(addRows(live.current, fresh));
  }, [pings]);

  // What is there when the HUD comes up is history. Recording, the others'
  // messages and notes wait for the end of the take.
  const recording = !!state?.recording;
  const [checked, setChecked] = useState<"chat" | "note" | null>(null);
  const chatMarks = useRef<Marks | null>(null);
  const history = useRef(0);
  useEffect(() => {
    if (!chat) return;
    if (chatMarks.current?.key !== chat.key) {
      chatMarks.current = marksAt(chat.key, Math.max(chat.read, newest(chat)));
      history.current = chat.read;
      return;
    }
    // Somebody who has just joined gets what the host already had a moment later:
    // its first word puts the read mark beyond anything that was here.
    if (chat.read > chatMarks.current.own) {
      chatMarks.current = marksAt(chat.key, chat.read);
      history.current = chat.read;
    }
    const got = sift(chat.items, (m) => m.n, chatMarks.current, chat.me, recording);
    chatMarks.current = got.marks;
    const fresh = got.fresh.filter((m) => m.n > chat.read);
    if (fresh.length && !chatOpen) update(addRows(live.current, fresh.map(messageRow)));
    if (got.confirmed) setChecked("chat");
  }, [chat, recording, chatOpen]);

  // A note counts by the number it was added with: a tick or a move is no news. An
  // own one still on its way only has the number it would get.
  const noteMarks = useRef<Marks | null>(null);
  const read = chat?.read;
  useEffect(() => {
    if (!notes || read === undefined) return;
    const items = notes.items.filter((x) => !x.pending);
    if (noteMarks.current?.key !== notes.key) {
      noteMarks.current = marksAt(notes.key, items.reduce((n, x) => Math.max(n, x.first), read));
      return;
    }
    const marks = marksFrom(noteMarks.current, history.current);
    const got = sift(items, (x) => x.first, marks, notes.me, recording);
    noteMarks.current = got.marks;
    const fresh = got.fresh.filter((x) => !x.done);
    if (fresh.length) update(addRows(live.current, fresh.map(noteRow)));
    if (got.confirmed) setChecked("note");
  }, [notes, read, recording]);

  useEffect(() => {
    let next = currentRows(live.current, chat?.items ?? [], chat?.read ?? 0, notes?.items ?? []);
    if (chatOpen && next.some((r) => r.kind === "message")) next = next.filter((r) => r.kind !== "message");
    if (next !== live.current) update(next);
  }, [chat, notes, chatOpen]);

  useEffect(() => {
    if (!checked) return;
    const id = setTimeout(() => setChecked(null), CHECK_MS);
    return () => clearTimeout(id);
  }, [checked]);

  const held = useRef(false);
  const some = rows.length > 0;
  useEffect(() => {
    if (!some) {
      held.current = false; // gone from under the pointer
      return;
    }
    let last = performance.now();
    const id = setInterval(async () => {
      const now = performance.now();
      const ms = now - last;
      last = now;
      if (held.current) return;
      const seen = !collapsed && (await onScreen());
      const next = tickRows(live.current, ms, seen);
      if (next.length !== live.current.length) update(next);
      else live.current = next;
    }, TICK_MS);
    return () => clearInterval(id);
  }, [some, collapsed]);

  return {
    rows,
    checked,
    /** The pointer rests on the rows: they stay. */
    hold: () => {
      held.current = true;
    },
    release: () => {
      held.current = false;
      live.current = releaseRows(live.current);
    },
    /** This ping has become a marker. */
    keep: (key: string) =>
      update(live.current.map((r) => (r.key === key && r.kind === "ping" ? { ...r, kept: true } : r))),
  };
}
