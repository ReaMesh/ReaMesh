import { beforeAll, describe, expect, it } from "vitest";
import { setLangPref } from "./i18n";
import type { LastSession } from "./lastSession";
import { talkOff } from "./talkOff";
import type { ExtState, LogEntry } from "./types";

const frame = (over: Partial<ExtState> = {}) => ({ mode: "browsing", log: [], ...over }) as unknown as ExtState;
const entry = (code: string, params = {}): LogEntry => ({ code, params, text: code });
const last = (reason: LogEntry | null): LastSession => ({ name: "Nightfall", reason, dir: "", linked: false });

describe("talkOff", () => {
  beforeAll(() => setLangPref("en"));

  it("names the way back while there is one", () => {
    const log = [entry("reconnecting", { name: "Nightfall" })];
    const back = { text: "Reconnecting to “Nightfall”…", waiting: true };
    expect(talkOff(frame({ reconnecting: true, log }), last(entry("host_lost")), false)).toEqual(back);
    expect(talkOff(frame({ mode: "downloading", log }), last(entry("host_lost")), false)).toEqual(back);
  });

  it("says why the session ended", () => {
    const text = (l: LastSession | null) => talkOff(frame(), l, false)?.text;
    expect(text(last(entry("host_ended")))).toBe("The host ended the session.");
    expect(text(last(null))).toBe("You left the session");
    // The host's own session, or one nobody remembers.
    expect(text(null)).toBe("The session is over");
  });

  it("speaks up during a session only about a host that can't do it", () => {
    expect(talkOff(frame({ mode: "client" }), null, false)).toBeNull();
    expect(talkOff(frame({ mode: "client" }), null, true)).toEqual({ text: "Host needs to update ReaMesh", waiting: false });
  });
});
