import { describe, expect, it } from "vitest";
import type { ChatMessage } from "./chat";
import {
  ROW_LINGER_MS,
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
} from "./hudRows";
import type { Note } from "./notes";

const msg = (n: number, who = "l") => ({ n, id: `m${n}`, who, text: `m${n}` }) as ChatMessage;
const note = (id: string, first: number, who = "l", over: Partial<Note> = {}) =>
  ({ id, first, n: first, who, text: id, done: false, ...over }) as Note;
const ping: HudRow = { kind: "ping", key: "p", left: ROW_SHOW_MS, ping: { id: 1, name: "Ben", by: "Ben", color: "", pos: 0, label: "", at: 0, self: false } };
const keys = (rows: HudRow[]) => rows.map((r) => r.key);

describe("addRows", () => {
  it("keeps the newest three", () => {
    expect(keys(addRows([ping], [messageRow(msg(1)), messageRow(msg(2)), messageRow(msg(3))]))).toEqual(["m1", "m2", "m3"]);
  });

  it("puts a person's newer note in the place of their last one", () => {
    const rows = addRows([], [noteRow(note("a", 1)), messageRow(msg(2)), noteRow(note("b", 3)), noteRow(note("c", 4, "x"))]);
    expect(rows.map((r) => (r.kind === "note" ? r.note.id : r.key))).toEqual(["b", "m2", "c"]);
  });
});

describe("time", () => {
  it("runs for a ping in any case, for the rest only while they can be seen", () => {
    const rows = tickRows([ping, messageRow(msg(1))], ROW_SHOW_MS, false);
    expect(keys(rows)).toEqual(["m1"]);
    expect(rows[0].left).toBe(ROW_SHOW_MS);
    expect(tickRows(rows, ROW_SHOW_MS, true)).toEqual([]);
  });

  it("leaves a row a moment after the pointer has gone", () => {
    const [row] = releaseRows([{ ...ping, left: 100 }]);
    expect(row.left).toBe(ROW_LINGER_MS);
    expect(releaseRows([ping])[0].left).toBe(ROW_SHOW_MS);
  });
});

describe("currentRows", () => {
  const a = note("a", 1);
  const rows = [ping, messageRow(msg(1)), noteRow(a)];

  it("is the same list while nothing changed", () => {
    expect(currentRows(rows, [msg(1)], 0, [a])).toBe(rows);
  });

  it("drops what was read, cleared, deleted or ticked off", () => {
    expect(keys(currentRows(rows, [msg(1)], 1, [a]))).toEqual(["p", "note:l"]);
    expect(keys(currentRows(rows, [], 0, []))).toEqual(["p"]);
    expect(keys(currentRows(rows, [msg(1)], 0, [note("a", 1, "l", { done: true })]))).toEqual(["p", "m1"]);
  });

  it("shows a note's new text and keeps its time", () => {
    const [row] = currentRows([{ ...noteRow(a), left: 500 }], [], 0, [note("a", 1, "l", { text: "new" })]);
    expect(row).toMatchObject({ left: 500, note: { text: "new" } });
  });
});

describe("sift", () => {
  const n = (m: ChatMessage) => m.n;

  it("finds the others' news once, and the host's word on an own one", () => {
    const got = sift([msg(3), msg(2, "me"), msg(1)], n, marksAt("k", 1), "me", false);
    expect(got.fresh.map(n)).toEqual([3]);
    expect(got.confirmed).toBe(true);
    const again = sift([msg(3), msg(2, "me"), msg(1)], n, got.marks, "me", false);
    expect(again).toMatchObject({ fresh: [], confirmed: false });
  });

  it("keeps the others' news for the end of a take", () => {
    const held = sift([msg(1), msg(2, "me")], n, marksAt("k", 0), "me", true);
    expect(held).toMatchObject({ fresh: [], confirmed: true });
    const after = sift([msg(1), msg(2, "me"), msg(3)], n, held.marks, "me", false);
    expect(after.fresh.map(n)).toEqual([1, 3]);
    expect(after.confirmed).toBe(false);
  });

  it("leaves out what was there before one joined", () => {
    const got = sift([msg(1), msg(2, "me"), msg(3)], n, marksFrom(marksAt("k", 0), 2), "me", false);
    expect(got.fresh.map(n)).toEqual([3]);
    expect(got.confirmed).toBe(false);
    expect(marksFrom({ key: "k", theirs: 1, own: 7 }, 4)).toEqual({ key: "k", theirs: 4, own: 7 });
  });
});
