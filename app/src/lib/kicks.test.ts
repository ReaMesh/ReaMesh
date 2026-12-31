import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { dropKick, kickLater, kicksFrame, kicksWaiting, undoKicks } from "./kicks";
import { UNDO_MS } from "./noteDeletes";
import type { ExtState, Peer } from "./types";

const roster = (...ids: string[]) =>
  ({ mode: "hosting", peers: ids.map((id) => ({ id }) as Peer) }) as Pick<ExtState, "mode" | "peers">;

describe("removing someone", () => {
  let sent: string[];
  const send = (id: string) => void sent.push(id);
  beforeEach(() => {
    vi.useFakeTimers();
    sent = [];
  });
  afterEach(() => {
    undoKicks(1);
    undoKicks(2);
    vi.useRealTimers();
  });

  it("goes out once the time to undo is over", () => {
    kickLater(1, "ben", send);
    vi.advanceTimersByTime(UNDO_MS - 1);
    expect(kicksWaiting(1)).toEqual(["ben"]);
    expect(sent).toEqual([]);
    vi.advanceTimersByTime(1);
    expect(sent).toEqual(["ben"]);
    expect(kicksWaiting(1)).toEqual([]);
  });

  it("never goes out after an undo", () => {
    kickLater(1, "ben", send);
    undoKicks(1);
    vi.advanceTimersByTime(UNDO_MS * 2);
    expect(kicksWaiting(1)).toEqual([]);
    expect(sent).toEqual([]);
  });

  it("takes a second person along, each of them once", () => {
    kickLater(1, "ben", send);
    vi.advanceTimersByTime(UNDO_MS - 1);
    kickLater(1, "cleo", send);
    kickLater(1, "ben", send);
    vi.advanceTimersByTime(UNDO_MS - 1);
    expect(sent).toEqual([]);
    vi.advanceTimersByTime(1);
    expect(sent).toEqual(["cleo", "ben"]);
  });

  it("is settled for whoever leaves or is blocked meanwhile, not for the others", () => {
    kickLater(1, "ben", send);
    kickLater(1, "cleo", send);
    kickLater(1, "dana", send);
    kicksFrame(1, roster("cleo", "dana", "eli"));
    expect(kicksWaiting(1)).toEqual(["cleo", "dana"]);
    dropKick(1, "dana");
    // Back within the time: as a new guest.
    kicksFrame(1, roster("ben", "cleo", "dana"));
    vi.advanceTimersByTime(UNDO_MS);
    expect(sent).toEqual(["cleo"]);
  });

  it("is settled by the end of the session and by REAPER going", () => {
    kickLater(1, "ben", send);
    kicksFrame(1, { ...roster("ben"), mode: "idle" });
    expect(kicksWaiting(1)).toEqual([]);
    kickLater(1, "ben", send);
    kicksFrame(1, null);
    vi.advanceTimersByTime(UNDO_MS);
    expect(sent).toEqual([]);
  });

  it("keeps the sessions of two REAPERs apart", () => {
    kickLater(1, "ben", send);
    kickLater(2, "cleo", send);
    kicksFrame(2, null);
    vi.advanceTimersByTime(UNDO_MS);
    expect(sent).toEqual(["ben"]);
  });
});
