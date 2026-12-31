import { afterEach, describe, expect, it, vi } from "vitest";
import {
  askAfter,
  askToJoin,
  dropAsk,
  followAsk,
  joinSent,
  justLeft,
  missingRoom,
  otherName,
  type JoinAsk,
  type JoinStage,
} from "./joinAsk";

const question = { port: 1, session: "s", name: "Song", target: { session_id: "s" }, pass: "pw", hostId: "h" };
const at = (stage: JoinStage): JoinAsk => ({ ...question, stage });

describe("askAfter", () => {
  it("waits for an answer as long as REAPER does nothing else", () => {
    const asking = at("asking");
    expect(askAfter(asking, "browsing")).toBe(asking);
    expect(askAfter(asking, "idle")).toBe(asking);
    // A rejoin, a host started in REAPER, or REAPER closed.
    for (const mode of ["downloading", "hosting", "client", "gone"] as const) expect(askAfter(asking, mode)).toBeNull();
  });
  it("keeps the host on the screen while the join runs", () => {
    const sent = at("sent");
    expect(askAfter(sent, "browsing")).toBe(sent);
    expect(askAfter(sent, "downloading")?.stage).toBe("under way");
    const running = at("under way");
    expect(askAfter(running, "downloading")).toBe(running);
  });
  it("doesn't ask again after a join that failed or arrived", () => {
    for (const mode of ["browsing", "idle", "client", "gone"] as const) expect(askAfter(at("under way"), mode)).toBeNull();
  });
});

describe("justLeft", () => {
  afterEach(() => void vi.useRealTimers());

  it("gives back what was typed, whether the question was cancelled or the join refused", () => {
    askToJoin(question);
    dropAsk();
    expect(justLeft()?.pass).toBe("pw");
    askToJoin(question);
    expect(justLeft()).toBeNull();
    joinSent();
    dropAsk();
    expect(justLeft()?.pass).toBe("pw");
  });

  it("gives it back after a join that failed, not after one that arrived", () => {
    for (const [mode, pass] of [["idle", "pw"], ["browsing", "pw"], ["client", undefined], ["gone", undefined]] as const) {
      askToJoin(question);
      joinSent();
      followAsk("downloading");
      expect(justLeft()).toBeNull();
      followAsk(mode);
      expect(justLeft()?.pass).toBe(pass);
    }
  });

  it("holds it for a card that has to be found again, but not for an invite", () => {
    vi.useFakeTimers();
    const fail = (code?: string) => {
      askToJoin({ ...question, code });
      joinSent();
      followAsk("downloading");
      followAsk("idle");
      vi.advanceTimersByTime(5000);
    };
    fail();
    expect(justLeft()?.pass).toBe("pw");
    vi.advanceTimersByTime(20_000);
    expect(justLeft()).toBeNull();
    fail("reamesh://join/s");
    expect(justLeft()).toBeNull();
  });

  it("forgets it when something else is on its way to the Lobby", () => {
    askToJoin(question);
    dropAsk(false);
    expect(justLeft()).toBeNull();
  });
});

describe("missingRoom", () => {
  it("counts what the download leaves free, and never says nothing is missing", () => {
    expect(missingRoom({ needed: 2_000_000_000, free: 1_000_000_000 })).toBe(1_269_000_000);
    expect(missingRoom({ needed: 0, free: 256 * 1024 * 1024 })).toBe(1_000_000);
  });
});

describe("otherName", () => {
  it("is only worth a line when it isn't the name on the screen", () => {
    expect(otherName("Lena", "Ben")).toBe("Lena");
    expect(otherName("ben ", "Ben")).toBe("");
    expect(otherName("", "Ben")).toBe("");
    expect(otherName(undefined, "Ben")).toBe("");
    // Two devices claim the session: the host has no name then.
    expect(otherName("Lena", "")).toBe("Lena");
  });
});
