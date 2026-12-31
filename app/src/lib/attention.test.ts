import { describe, expect, it } from "vitest";
import { needsUser } from "./attention";
import type { ExtState } from "./types";

const frame = (over: Partial<ExtState>) => ({ mode: "downloading", error: null, ...over }) as ExtState;
const error = { code: "download_stalled", params: {}, text: "" };
const verify = { extras: [], listed: true };

describe("needsUser", () => {
  it("calls once when the plugin check comes up", () => {
    expect(needsUser(frame({}), frame({ verify }))).toBe(true);
    expect(needsUser(null, frame({ verify }))).toBe(true);
    expect(needsUser(frame({ verify }), frame({ verify }))).toBe(false);
  });
  it("calls when a join failed, not when it was cancelled or arrived", () => {
    expect(needsUser(frame({}), frame({ mode: "idle", error }))).toBe(true);
    expect(needsUser(frame({}), frame({ mode: "idle" }))).toBe(false);
    expect(needsUser(frame({}), frame({ mode: "client" }))).toBe(false);
    expect(needsUser(frame({ mode: "idle", error }), frame({ mode: "idle", error }))).toBe(false);
  });
});
