import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { UNDO_MS, deleteNotes, hiddenNotes, noteDeletesFrame, undoCount, undoDeletes } from "./noteDeletes";
import { normalizeNotes, notesWritable, splitNotes } from "./notes";

const note = (id: string, over: Record<string, unknown> = {}) => ({ id, n: 1, text: id, pos: 1, ...over });
const frame = (items: unknown[], over: Record<string, unknown> = {}) =>
  normalizeNotes({ key: "p1", me: "me", live: true, write: true, items, ...over });

describe("normalizeNotes", () => {
  it("orders by place, then id, and puts notes without a place last", () => {
    const { items } = frame([note("d", { pos: null }), note("c"), note("b", { pos: 9 }), note("a"), note("e", { pos: "x" })]);
    expect(items.map((x) => x.id)).toEqual(["a", "c", "b", "d", "e"]);
  });
});

describe("notesWritable", () => {
  it("needs a project and a host that takes notes", () => {
    expect(notesWritable(frame([]))).toBe(true);
    expect(notesWritable(frame([], { write: false }))).toBe(false);
    expect(notesWritable(frame([], { live: false }))).toBe(false);
    expect(notesWritable(frame([], { key: "" }))).toBe(false);
    expect(notesWritable(undefined)).toBe(false);
  });
});

it("splits open from done, without the deleted ones", () => {
  const { open, done } = splitNotes(frame([note("a"), note("b", { done: true }), note("c")]).items, new Set(["c"]));
  expect([open, done].map((l) => l.map((x) => x.id))).toEqual([["a"], ["b"]]);
});

describe("deleting with a way back", () => {
  beforeEach(() => void vi.useFakeTimers());
  afterEach(() => {
    noteDeletesFrame(1, null);
    vi.useRealTimers();
  });
  const start = (ids: string[]) => {
    const send = vi.fn();
    deleteNotes(1, "p1", ids, send);
    return send;
  };

  it("hides at once and sends when the time to undo is over", () => {
    const send = start(["a", "b"]);
    expect([...hiddenNotes()]).toEqual(["a", "b"]);
    vi.advanceTimersByTime(UNDO_MS - 1);
    expect(send).not.toHaveBeenCalled();
    expect(undoCount(1, "p1")).toBe(2);
    vi.advanceTimersByTime(1);
    expect(send).toHaveBeenCalledWith(["a", "b"]);
    expect(undoCount(1, "p1")).toBe(0);
    // Still hidden until the frame agrees.
    noteDeletesFrame(1, frame([note("b")]));
    expect(hiddenNotes().size).toBe(2);
    noteDeletesFrame(1, frame([]));
    expect(hiddenNotes().size).toBe(0);
  });

  it("brings them back on undo, and never sends", () => {
    const send = start(["a"]);
    undoDeletes(1, "p1");
    vi.advanceTimersByTime(UNDO_MS * 4);
    expect(hiddenNotes().size).toBe(0);
    expect(send).not.toHaveBeenCalled();
  });

  it("takes further ones along, with one undo for all", () => {
    const a = start(["a"]);
    vi.advanceTimersByTime(UNDO_MS - 1);
    const b = start(["b", "c"]);
    vi.advanceTimersByTime(UNDO_MS - 1);
    expect(undoCount(1, "p1")).toBe(3);
    undoDeletes(1, "p1");
    vi.advanceTimersByTime(UNDO_MS * 4);
    expect(hiddenNotes().size).toBe(0);
    expect(a).not.toHaveBeenCalled();
    expect(b).not.toHaveBeenCalled();

    start(["a"]);
    const last = start(["b"]);
    vi.advanceTimersByTime(UNDO_MS);
    expect(last.mock.calls).toEqual([[["a", "b"]]]);
    // What went out stays out: the next undo is only about what came after it.
    start(["c"]);
    expect(undoCount(1, "p1")).toBe(1);
    undoDeletes(1, "p1");
    expect([...hiddenNotes()]).toEqual(["a", "b"]);
  });

  it("is off when another project comes up or REAPER goes", () => {
    const a = start(["a"]);
    noteDeletesFrame(2, null); // another REAPER
    noteDeletesFrame(1, frame([note("a")]));
    expect(hiddenNotes().size).toBe(1);
    noteDeletesFrame(1, frame([note("a")], { key: "p2" }));
    expect(hiddenNotes().size).toBe(0);
    const b = start(["a"]);
    noteDeletesFrame(1, null);
    vi.advanceTimersByTime(UNDO_MS);
    expect(a).not.toHaveBeenCalled();
    expect(b).not.toHaveBeenCalled();
  });

  it("shows a note again whose deletion the host refused", () => {
    start(["a"]);
    vi.advanceTimersByTime(UNDO_MS);
    expect(hiddenNotes().size).toBe(1);
    vi.advanceTimersByTime(10_000);
    expect(hiddenNotes().size).toBe(0);
  });
});
