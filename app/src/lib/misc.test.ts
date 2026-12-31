import { beforeEach, describe, expect, it } from "vitest";
import { inkFor, isLight } from "./colors";
import { formatBytes, formatPercent, reaperVersionKey, splitPath, tildePath, timeLeft } from "./format";
import { installError, tooOldReaper, type ReaperStatus } from "./install";
import { familiarFirst, hostSeenCount, recordHostJoin } from "./knownHosts";
import { localizeLogEntry, newEntries } from "./log";
import { DEFAULT_CUSTOM_FOLDER, cleanRelativeFolder as cleanFolder, expandFolderTemplate } from "./mediaFolder";
import { setLangPref } from "./i18n";
import { PALETTE, clipName } from "./profile";
import { initials, nameNumber, normalizeState, type Peer } from "./types";

describe("initials", () => {
  it("is the name's first letter, uppercased", () => {
    expect(initials("Daniel Weiss")).toBe("D");
    expect(initials("daniel")).toBe("D");
    expect(initials("  ana")).toBe("A");
    expect(initials("  ")).toBe("?");
  });
  it("never splits an astral character into surrogates", () => {
    expect(initials("🎸 Player")).toBe("🎸");
    expect(initials("🎸🎤")).toBe("🎸");
  });
});

describe("tildePath", () => {
  it("shortens the home folder and nothing else", () => {
    expect(tildePath("/Users/ana/Library/Application Support/REAPER")).toBe("~/Library/Application Support/REAPER");
    expect(tildePath("/home/ana/.config/REAPER")).toBe("~/.config/REAPER");
    expect(tildePath("/Users/Shared/REAPER")).toBe("/Users/Shared/REAPER");
    expect(tildePath("/Volumes/Work/Users/ana/REAPER")).toBe("/Volumes/Work/Users/ana/REAPER");
    expect(tildePath("C:\\Users\\ana\\AppData\\Roaming\\REAPER")).toBe("C:\\Users\\ana\\AppData\\Roaming\\REAPER");
  });
});

describe("splitPath", () => {
  it("cuts at a separator, so no folder name is torn apart", () => {
    expect(splitPath("~/Library/Application Support/REAPER")).toEqual(["~/Library/Application Support", "/REAPER"]);
    expect(splitPath("C:\\Users\\ana\\AppData\\Roaming\\REAPER")).toEqual(["C:\\Users\\ana", "\\AppData\\Roaming\\REAPER"]);
  });
  it("leaves a short path whole and still ends a very long name", () => {
    expect(splitPath("~/.config/REAPER")).toEqual(["", "~/.config/REAPER"]);
    const long = "/Volumes/" + "x".repeat(60);
    expect(splitPath(long)).toEqual([long.slice(0, -26), "x".repeat(26)]);
    expect(splitPath("/Volumes/Work/Audio/REAPER portable/").join("")).toBe("/Volumes/Work/Audio/REAPER portable/");
  });
});

describe("clipName", () => {
  it("counts characters as they are seen", () => {
    expect(clipName("Ana")).toBe("Ana");
    expect(clipName("a".repeat(40))).toBe("a".repeat(32));
    expect(clipName("🎸".repeat(32))).toBe("🎸".repeat(32));
  });
  it("never cuts one in half and keeps to what the core stores", () => {
    const family = "👨‍👩‍👧‍👦"; // seven code points
    expect(clipName(family.repeat(20))).toBe(family.repeat(9));
  });
});

describe("installError", () => {
  setLangPref("en");
  it("has a sentence for the reasons the backend names", () => {
    expect(installError("no_permission: Permission denied (os error 13)")).toMatch(/can't write to this folder/);
    expect(installError("folder_gone: /x")).toMatch(/doesn't exist/);
    expect(installError("in_use: a (and: b)")).toMatch(/Quit REAPER/);
  });
  it("passes on what it has none for", () => {
    expect(installError("other: No space left on device")).toBe("That didn't work: No space left on device");
    expect(installError("plain text")).toBe("That didn't work: plain text");
  });
});

describe("tooOldReaper", () => {
  const status = (reaperVersion: string | null) => ({ reaperVersion }) as ReaperStatus;
  it("knows an older one and never guesses", () => {
    expect(tooOldReaper(status("7.08"))).toBe("7.08");
    expect(tooOldReaper(status("6.83"))).toBe("6.83");
    expect(tooOldReaper(status("7.12"))).toBeUndefined();
    expect(tooOldReaper(status("7.74"))).toBeUndefined();
    expect(tooOldReaper(status(null))).toBeUndefined();
  });
});

describe("formatBytes", () => {
  it("picks sensible units", () => {
    expect(formatBytes(0, "en")).toBe("0 B");
    expect(formatBytes(999, "en")).toBe("999 B");
    expect(formatBytes(1_000, "en")).toBe("1 kB");
    expect(formatBytes(412_000_000, "en")).toBe("412 MB");
    expect(formatBytes(1_300_000_000, "en")).toBe("1.30 GB");
  });
  it("localizes the decimal separator", () => {
    expect(formatBytes(1_300_000_000, "de")).toBe("1,30 GB");
  });
});

describe("formatPercent", () => {
  it("writes the sign the way the language does", () => {
    expect(formatPercent(0.46, "en")).toBe("46%");
    expect(formatPercent(0.46, "de")).toBe("46\u00a0%");
  });
  it("says 100 % only when it is done", () => {
    expect(formatPercent(0.999, "en")).toBe("99%");
    expect(formatPercent(1, "en")).toBe("100%");
    expect(formatPercent(0.29, "en")).toBe("29%");
    expect(formatPercent(1.2, "en")).toBe("100%");
  });
});

describe("timeLeft", () => {
  it("says it in a unit that fits", () => {
    expect(timeLeft(10, 100)).toEqual({ unit: "s", n: 1 });
    expect(timeLeft(8900, 100)).toEqual({ unit: "s", n: 89 });
    expect(timeLeft(9000, 100)).toEqual({ unit: "min", n: 2 });
    expect(timeLeft(89 * 60, 1)).toEqual({ unit: "min", n: 89 });
    expect(timeLeft(90 * 60, 1)).toEqual({ unit: "h", n: 1.5 });
    expect(timeLeft(664 * 60, 1)).toEqual({ unit: "h", n: 11 });
  });
  it("says nothing without a rate or a rest", () => {
    expect(timeLeft(100, 0)).toBeNull();
    expect(timeLeft(0, 100)).toBeNull();
  });
});

describe("reaperVersionKey", () => {
  it("orders releases as decimals", () => {
    expect(reaperVersionKey("7.0")).toBeLessThan(reaperVersionKey("7.07"));
    expect(reaperVersionKey("7.07")).toBeLessThan(reaperVersionKey("7.12"));
    expect(reaperVersionKey("5.11")).toBeLessThan(reaperVersionKey("5.111"));
    expect(reaperVersionKey("5.111")).toBeLessThan(reaperVersionKey("5.12"));
  });
  it("ignores build suffixes and rejects non-versions", () => {
    expect(reaperVersionKey("7.43+dev0601")).toBe(reaperVersionKey("7.43"));
    expect(reaperVersionKey("")).toBe(-1);
  });
});

describe("inkFor", () => {
  it("puts dark ink on light backgrounds and light ink on dark ones", () => {
    expect(inkFor("#e8d35c")).toBe("rgba(0,0,0,0.82)"); // gold → dark text
    expect(inkFor("#101013")).toBe("#ffffff"); // near-black → light text
    expect(inkFor(undefined)).toBe("rgba(0,0,0,0.8)"); // unparseable → default
    expect(inkFor("#abc")).toBe(inkFor("#aabbcc")); // short hex expands
  });
  it("is dark on every color of the palette", () => {
    expect(PALETTE.filter((c) => !isLight(c))).toEqual([]);
  });
});

describe("normalizeState", () => {
  it("forces the array fields to arrays under version skew", () => {
    const s = normalizeState({ mode: "client", peers: null, sessions: "x", log: undefined });
    expect(s.peers).toEqual([]);
    expect(s.sessions).toEqual([]);
    expect(s.log).toEqual([]);
  });
  it("keeps real arrays intact", () => {
    const s = normalizeState({ mode: "client", peers: [{ id: "a" }], sessions: [], log: [] });
    expect(s.peers).toHaveLength(1);
  });
});

describe("knownHosts", () => {
  // removeItem, not clear(): the runtime's built-in localStorage (Node's
  // experimental Web Storage) may not implement clear().
  beforeEach(() => localStorage.removeItem("reamesh.knownHosts"));
  it("counts joins per host peer id", () => {
    expect(hostSeenCount("peerA")).toBe(0);
    recordHostJoin("peerA");
    expect(hostSeenCount("peerA")).toBe(1);
    recordHostJoin("peerA");
    recordHostJoin("peerB");
    expect(hostSeenCount("peerA")).toBe(2);
    expect(hostSeenCount("peerB")).toBe(1);
    expect(hostSeenCount("")).toBe(0);
  });
  it("survives corrupted storage", () => {
    localStorage.setItem("reamesh.knownHosts", "{not json");
    expect(hostSeenCount("peerA")).toBe(0);
    recordHostJoin("peerA");
    expect(hostSeenCount("peerA")).toBe(1);
  });
});

describe("newEntries", () => {
  const log = (codes: string) => [...codes].map((code) => ({ code, text: code }));
  const since = (before: string, now: string) =>
    newEntries(log(before), log(now)).map((e) => e.code).join("");

  it("finds what was added, also when the oldest entries have gone", () => {
    expect(since("abc", "abc")).toBe("");
    expect(since("abc", "abcde")).toBe("de");
    expect(since("abc", "bcd")).toBe("d");
    expect(since("ab", "abab")).toBe("ab");
    expect(since("abb", "abbb")).toBe("b");
    expect(since("", "ab")).toBe("ab");
    expect(since("abc", "xy")).toBe("xy");
  });
});

describe("localizeLogEntry", () => {
  it("renders progressive-join events by code", () => {
    expect(
      localizeLogEntry({ code: "progressive_open", params: { count: 12 }, text: "fallback" }),
    ).toContain("12");
    expect(
      localizeLogEntry({ code: "loading_readonly", text: "fallback" }),
    ).not.toBe("fallback");
    expect(localizeLogEntry({ code: "media_ready", text: "fallback" })).not.toBe("fallback");
  });
  it("renders plugin arrivals with whatever context is known", () => {
    expect(
      localizeLogEntry({
        code: "plugin_added",
        params: { plugin: "Pro-Q 3", track: "Drums", by: "Dan" },
        text: "fallback",
      }),
    ).toContain("Pro-Q 3");
    expect(
      localizeLogEntry({ code: "plugin_added", params: { plugin: "Serum" }, text: "f" }),
    ).toContain("Serum");
    expect(
      localizeLogEntry({ code: "plugins_added", params: { count: 7, track: "Bus" }, text: "f" }),
    ).toContain("7");
  });
  it("renders pings with and without a sharer", () => {
    expect(
      localizeLogEntry({ code: "ping_received", params: { name: "Chorus", by: "Ana" }, text: "f" }),
    ).toContain("Ana");
    expect(
      localizeLogEntry({ code: "ping_received", params: { name: "Chorus" }, text: "f" }),
    ).toContain("Chorus");
  });
  it("falls back to the wire text for unknown codes", () => {
    expect(localizeLogEntry({ code: "brand_new_code", text: "raw english" })).toBe("raw english");
    expect(localizeLogEntry("plain string")).toBe("plain string");
  });
});


describe("expandFolderTemplate", () => {
  const at = new Date(2026, 2, 7, 9, 5);
  const v = { project: "Night/fall: mix", author: "", at };
  it("fills in the placeholders like the extension does", () => {
    expect(expandFolderTemplate("Media/$project", v)).toBe("Media/Night-fall- mix");
    expect(expandFolderTemplate("$date $time", v)).toBe("2026-03-07 09-05");
    expect(expandFolderTemplate("$year/$month/$day", v)).toBe("2026/03/07");
    expect(expandFolderTemplate("Media/$author", v)).toBe("Media");
    expect(expandFolderTemplate("Take $author/x", v)).toBe("Take/x");
    expect(expandFolderTemplate("$unknown", v)).toBe("$unknown");
    expect(cleanFolder(expandFolderTemplate("Media/$project", v))).toBe("Media/Night-fall- mix");
  });
});

describe("DEFAULT_CUSTOM_FOLDER", () => {
  it("names the folder after the project, plain Media without one", () => {
    const at = new Date(2026, 2, 7);
    expect(expandFolderTemplate(DEFAULT_CUSTOM_FOLDER, { project: "Nightfall", author: "", at })).toBe("Nightfall Media");
    expect(expandFolderTemplate(DEFAULT_CUSTOM_FOLDER, { project: "", author: "", at })).toBe("Media");
  });
});

describe("nameNumber", () => {
  const peer = (id: string, name: string): Peer => ({
    id,
    name,
    color: "#ffffff",
    is_self: false,
    is_owner: false,
  });
  it("leaves unique names alone", () => {
    const ps = [peer("a", "Ben"), peer("b", "Lena")];
    expect(ps.map((p) => nameNumber(p, ps))).toEqual([null, null]);
  });
  it("numbers the same name by peer id, whatever the list order", () => {
    const ps = [peer("c", "Ben"), peer("a", "ben "), peer("b", "Ben")];
    expect(ps.map((p) => nameNumber(p, ps))).toEqual([3, null, 2]);
    const rev = [...ps].reverse();
    expect(rev.map((p) => nameNumber(p, rev))).toEqual([2, null, 3]);
  });
});

describe("familiarFirst", () => {
  beforeEach(() => localStorage.clear());
  it("puts hosts joined before first and keeps the rest in order", () => {
    recordHostJoin("b");
    recordHostJoin("c");
    recordHostJoin("c");
    expect(familiarFirst(["a", "b", "d", "c"], (x) => x)).toEqual(["c", "b", "a", "d"]);
  });
});
