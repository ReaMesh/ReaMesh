import { describe, expect, it } from "vitest";
import { askAfter, askToJoin, dropAsk, joinSent, justLeft, type JoinAsk, type JoinStage } from "./joinAsk";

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
  it("gives a question back that was cancelled, not one that was answered", () => {
    askToJoin(question);
    dropAsk();
    expect(justLeft()?.pass).toBe("pw");
    askToJoin(question);
    expect(justLeft()).toBeNull();
    joinSent();
    dropAsk();
    expect(justLeft()).toBeNull();
  });
});
