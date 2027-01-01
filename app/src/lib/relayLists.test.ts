import { describe, expect, it } from "vitest";
import { hostListNote, hostVisibleText, mergeTicket, relaySections, relayTrouble, viaNames, workingRelays } from "./relayLists";
import type { RelayCode } from "./relay";
import type { RelayInfo, RelayList, RelayListEntry, RelayStatus, RelayTest, SessionAd } from "./types";
import { setLangPref } from "./i18n";

const relay = (peer: string, label: string): RelayCode => ({
  code: `reamesh://relay/${peer}`,
  peer,
  ips: ["203.0.113.5"],
  dns: "",
  tcp: 4001,
  quic: 4001,
  label,
  list: false,
});

const entry = (over: Partial<RelayListEntry> = {}): RelayListEntry => ({
  session_id: "s1",
  session_name: "Podcast",
  owner: "lena",
  owner_name: "Lena",
  owner_color: "#ee7fcf",
  auth: false,
  files: 2,
  bytes: 100,
  proto: 7,
  version: "1.2.0",
  ticket: "reamesh://join/s1?p=lena&a=&x=aa&r=band~1.1.1.1~1~1",
  key_label: "lena",
  ...over,
});

const list = (over: Partial<RelayList> = {}): RelayList => ({
  state: "ok",
  reason: "",
  enabled: true,
  budget_used: false,
  count: 0,
  entries: [],
  ...over,
});

const lan = (over: Partial<SessionAd> = {}): SessionAd => ({
  session_id: "s1",
  session_name: "Podcast",
  project_file: "p.rpp",
  owner: "lena",
  auth: false,
  ...over,
});

const band = relay("band", "Bandrelay");
const studio = relay("studio", "Studio");

describe("relaySections", () => {
  it("shows nothing for a relay without sessions", () => {
    const { sections } = relaySections([band], { band: list() }, []);
    expect(sections).toEqual([]);
  });

  it("shows nothing for a relay without a list, whatever it's doing", () => {
    const lists = { band: list({ enabled: false, entries: [entry()] }), studio: list({ enabled: false, state: "down" }) };
    expect(relaySections([band, studio], lists, []).sections).toEqual([]);
  });

  it("keeps a relay's section once someone hosts there, in the settings' order", () => {
    const lists = {
      band: list({ entries: [entry()] }),
      studio: list({ entries: [entry({ session_id: "s2", owner: "noa" })] }),
    };
    const { sections } = relaySections([studio, band], lists, []);
    expect(sections.map((s) => s.name)).toEqual(["Studio", "Bandrelay"]);
    expect(sections[1].rows[0].session.session_name).toBe("Podcast");
    expect(sections[1].rows[0].session.project_file).toBe("");
  });

  it("drops the empty relay and keeps the full one", () => {
    const lists = { band: list({ entries: [entry()] }), studio: list() };
    const { sections } = relaySections([band, studio], lists, []);
    expect(sections.map((s) => s.name)).toEqual(["Bandrelay"]);
  });

  it("says when a relay with a list has a problem, even without sessions", () => {
    const lists = {
      band: list({ state: "down", entries: [] }),
      studio: list({ state: "refused", reason: "bad_key" }),
    };
    const { sections } = relaySections([band, studio], lists, []);
    expect(sections.map((s) => s.problem)).toEqual(["down", "refused"]);
    const expired = relaySections([band], { band: list({ state: "refused", reason: "expired" }) }, []);
    expect(expired.sections[0].problem).toBe("expired");
  });

  it("stays quiet while connecting", () => {
    expect(relaySections([band], { band: list({ state: "connecting" }) }, []).sections).toEqual([]);
  });

  it("carries the used-up budget with the section", () => {
    const { sections } = relaySections([band], { band: list({ budget_used: true, entries: [entry()] }) }, []);
    expect(sections[0].budgetUsed).toBe(true);
  });

  it("lets the local network win over a relay", () => {
    const { sections, contested } = relaySections([band], { band: list({ entries: [entry()] }) }, [lan()]);
    expect(sections).toEqual([]);
    expect(contested.size).toBe(0);
  });

  it("keeps the relay's row while the host is only answering a check from it", () => {
    const { sections } = relaySections(
      [band],
      { band: list({ entries: [entry()] }) },
      [lan({ direct: true })],
    );
    expect(sections[0].rows).toHaveLength(1);
  });

  it("marks a session two hosts claim, on the relay row and for the local one", () => {
    const { sections, contested } = relaySections(
      [band],
      { band: list({ entries: [entry({ owner: "mallory" })] }) },
      [lan()],
    );
    expect(contested.has("s1")).toBe(true);
    expect(sections[0].rows[0].session.contested).toBe(true);
  });

  it("shows a session on two relays once, with both ways in", () => {
    const lists = {
      band: list({ entries: [entry()] }),
      studio: list({ entries: [entry({ ticket: "reamesh://join/s1?p=lena&a=&x=aa&r=studio~2.2.2.2~1~1", key_label: "other" })] }),
    };
    const { sections } = relaySections([band, studio], lists, []);
    expect(sections).toHaveLength(1);
    const row = sections[0].rows[0];
    expect(row.via).toEqual(["Bandrelay", "Studio"]);
    expect(row.keyLabel).toBe("lena");
    expect(row.ticket).toContain("r=band~");
    expect(row.ticket).toContain("r=studio~");
  });

  it("marks one session id with two hosts on two relays", () => {
    const lists = {
      band: list({ entries: [entry()] }),
      studio: list({ entries: [entry({ owner: "mallory" })] }),
    };
    const { sections } = relaySections([band, studio], lists, []);
    expect(sections).toHaveLength(1);
    expect(sections[0].rows[0].session.contested).toBe(true);
    expect(sections[0].rows[0].session.owner).toBe("lena");
  });
});

describe("mergeTicket", () => {
  it("adds only the relays it doesn't name yet", () => {
    const a = "reamesh://join/s1?p=x&a=&r=band~1~1~1";
    expect(mergeTicket(a, "reamesh://join/s1?p=x&a=&r=band~1~1~1")).toBe(a);
    expect(mergeTicket(a, "reamesh://join/s1?p=x&a=&r=studio~2~1~1")).toBe(`${a}&r=studio~2~1~1`);
  });
});

describe("the host card's line", () => {
  it("names where the session shows, in German and English", () => {
    setLangPref("de");
    expect(hostVisibleText([band], [])).toBe("Sichtbar in deinem Netzwerk und über Bandrelay");
    expect(hostVisibleText([band, studio], [])).toBe("Sichtbar in deinem Netzwerk und über 2 Relays");
    expect(hostVisibleText([band, studio], ["band"])).toBe("Sichtbar in deinem Netzwerk und über Studio");
    expect(hostVisibleText([band, studio], ["band", "studio"])).toBe("Nur in deinem Netzwerk sichtbar");
    expect(hostVisibleText([band, studio, relay("x", "Proberaum")], [])).toBe(
      "Sichtbar in deinem Netzwerk und über 3 Relays",
    );
    expect(viaNames(["Bandrelay", "Studio"])).toBe("Bandrelay und Studio");
    setLangPref("en");
    expect(hostVisibleText([band], [])).toBe("Visible on your network and via Bandrelay");
    expect(hostVisibleText([band, studio], [])).toBe("Visible on your network and via 2 relays");
    expect(hostVisibleText([band, studio], ["band", "studio"])).toBe("Only visible on your network");
    expect(viaNames(["Bandrelay", "Studio"])).toBe("Bandrelay and Studio");
  });

  it("leaves out a relay the session doesn't show on", () => {
    setLangPref("en");
    const line = (lists: Record<string, RelayList>) => hostVisibleText(workingRelays([band, studio], lists), []);
    expect(line({ band: list(), studio: list({ state: "down" }) })).toBe(
      "Visible on your network and via Bandrelay",
    );
    expect(line({ band: list({ state: "refused" }), studio: list({ state: "down" }) })).toBe(
      "Only visible on your network",
    );
    // Not heard of yet, or on the way there.
    expect(line({ band: list({ state: "connecting" }) })).toBe("Visible on your network and via 2 relays");
  });

  it("explains itself by password and choice", () => {
    setLangPref("de");
    expect(hostListNote([band], [], false)).toBe("Wer dort einen Code hat, sieht die Session und kann beitreten.");
    expect(hostListNote([band], [], true)).toBe(
      "Wer dort einen Code hat, sieht die Session. Zum Beitreten braucht es das Passwort.",
    );
    expect(hostListNote([band], ["band"], true)).toBe(
      "Die Session bleibt aus den Listen. Einladen geht weiter per Link.",
    );
  });
});

describe("relayTrouble", () => {
  const frame = (over: Partial<RelayInfo> = {}): RelayInfo => ({ status: [], test: null, info: {}, lists: {}, ...over });
  const status = (state: RelayStatus["state"], reason = ""): RelayInfo =>
    frame({ status: [{ peer: "band", state, reason } as RelayStatus] });
  const test = (outcome: string): RelayTest => ({ id: "1", peer: "band", outcome });

  it("says nothing without a reason to", () => {
    expect(relayTrouble("band", null, undefined)).toBe("");
    expect(relayTrouble("band", frame({ lists: { band: list() } }), undefined)).toBe("");
    expect(relayTrouble("band", status("reserved"), undefined)).toBe("");
    expect(relayTrouble("band", frame({ lists: { studio: list({ state: "down" }) } }), undefined)).toBe("");
  });

  it("notices a relay that is out of reach", () => {
    expect(relayTrouble("band", frame({ lists: { band: list({ state: "down" }) } }), undefined)).toBe("unreachable");
    expect(relayTrouble("band", status("retrying", "timeout"), undefined)).toBe("timeout");
  });

  it("waits out a connection that was only just lost", () => {
    expect(relayTrouble("band", status("retrying", "lost"), undefined)).toBe("");
    expect(relayTrouble("band", frame({ lists: { band: list({ state: "connecting" }) } }), undefined)).toBe("");
  });

  it("passes on why a relay refuses", () => {
    expect(relayTrouble("band", status("refused", "expired"), undefined)).toBe("expired");
    expect(relayTrouble("band", frame({ lists: { band: list({ state: "refused" }) } }), undefined)).toBe("refused");
    expect(relayTrouble("band", frame({ info: { band: { reason: "banned" } } }), undefined)).toBe("banned");
  });

  it("believes the last test first, once it is through", () => {
    const down = frame({ lists: { band: list({ state: "down" }) } });
    expect(relayTrouble("band", down, test("testing"))).toBe("unreachable");
    expect(relayTrouble("band", down, test("ok"))).toBe("");
    expect(relayTrouble("band", frame(), test("full"))).toBe("full");
    expect(relayTrouble("band", frame(), test("unreachable"))).toBe("unreachable");
  });
});
