import { describe, expect, it } from "vitest";
import { forgetLobbyTyped, keepLobbyTyped, lobbyTyped } from "./lobbyTyped";

describe("what was typed into the Lobby", () => {
  it("is kept per REAPER until a session starts there", () => {
    keepLobbyTyped(1, { invite: "reamesh://join/a", invitePass: "one" });
    keepLobbyTyped(1, { hostPass: "two" });
    expect(lobbyTyped(1)).toEqual({ invite: "reamesh://join/a", invitePass: "one", hostPass: "two" });
    expect(lobbyTyped(2)).toEqual({ invite: null, invitePass: "", hostPass: "" });
    forgetLobbyTyped(1);
    expect(lobbyTyped(1)).toEqual(lobbyTyped(2));
  });

  it("never reaches the disk", () => {
    const before = JSON.stringify(localStorage);
    keepLobbyTyped(1, { hostPass: "secret" });
    expect(JSON.stringify(localStorage)).toBe(before);
    forgetLobbyTyped(1);
  });

  it("belongs to no REAPER while there is none", () => {
    keepLobbyTyped(null, { hostPass: "secret" });
    expect(lobbyTyped(null).hostPass).toBe("");
  });
});
