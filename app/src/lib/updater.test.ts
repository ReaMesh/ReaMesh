import { describe, expect, it, vi } from "vitest";

vi.mock("@tauri-apps/api/event", () => ({ listen: async () => () => {} }));
vi.mock("./connection", () => ({}));

import { updateBroke, updateFailedKey, type UpdateState } from "./updater";

const at = (over: Partial<UpdateState>): UpdateState => ({
  phase: "failed",
  version: "1.5.0",
  progress: 0,
  can_restart: false,
  ...over,
});

describe("a failed update", () => {
  it("is told apart from a check without an answer", () => {
    for (const failed of ["download", "install"] as const) {
      expect(updateBroke(at({ failed }))).toBe(true);
      expect(updateFailedKey(at({ failed }))).toBe("updateFailed");
    }
    for (const failed of ["check", null, undefined] as const) {
      expect(updateBroke(at({ failed }))).toBe(false);
      expect(updateFailedKey(at({ failed }))).toBe("updateCheckFailed");
    }
  });

  it("is over once another check runs", () => {
    expect(updateBroke(at({ phase: "checking", failed: "download" }))).toBe(false);
  });
});
