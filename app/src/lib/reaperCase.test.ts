import { describe, expect, it, vi } from "vitest";

vi.mock("@tauri-apps/api/event", () => ({ listen: async () => () => {} }));

import type { ReaperStatus } from "./install";
import { reaperCase } from "./reaperCase";
import type { Instance } from "./types";

const status = (over: Partial<ReaperStatus> = {}): ReaperStatus => ({
  reaperFound: true,
  isReaperDir: true,
  resourcePath: "/REAPER",
  userPlugins: "/REAPER/UserPlugins",
  installed: true,
  upToDate: true,
  preinstalled: null,
  reaperVersion: "7.74",
  ...over,
});
const answering = (unsupported?: { version: string; min: string }) =>
  ({ port: 47415, state: { mode: "browsing", unsupported } }) as unknown as Instance;

describe("reaperCase", () => {
  it("offers the extension only to a REAPER that can run it", () => {
    const none = { installed: false, upToDate: false };
    expect(reaperCase(status(none), null, false, undefined)).toBe("missing");
    expect(reaperCase(status({ ...none, reaperVersion: null }), null, false, undefined)).toBe("missing");
    expect(reaperCase(status({ ...none, reaperVersion: "7.08" }), null, false, undefined)).toBe("tooOld");
    expect(reaperCase(status({ upToDate: false, reaperVersion: "7.08" }), null, false, "open")).toBe("tooOld");
  });

  it("asks about the folder first", () => {
    expect(reaperCase(status({ isReaperDir: false, reaperVersion: "7.08" }), null, false, undefined)).toBe("folder");
    expect(reaperCase(status({ reaperFound: false }), null, false, undefined)).toBe("notFound");
  });

  it("believes a REAPER that answers over the folder", () => {
    expect(reaperCase(status({ reaperVersion: "7.08" }), answering(), false, undefined)).toBe("connected");
    expect(reaperCase(status(), answering({ version: "7.08", min: "7.12" }), false, undefined)).toBe("tooOld");
  });
});
