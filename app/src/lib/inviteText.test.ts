import { describe, expect, it } from "vitest";
import { readInvite } from "./inviteText";

const PEER = "12D3KooWQYhTNQdmr3ArTeUHRYzFg94BKyTkoWBDWez9kSCVe2Xo";
const RELAY = "12D3KooWDpJ7As7BWAwRMfu1VU2WCqNjvq387JEYKDBj4kx6nXTN";
const LINK = `reamesh://join/abc123-9f?n=Late%20Night%20Mix&s=1&p=${PEER}&a=192.168.1.7&t=54001&q=54002`;
const RELAYED = `${LINK}&r=${RELAY}~203.0.113.5~4001~4001~relay.example.org`;
const CODE = `reamesh://relay/${RELAY}?a=203.0.113.5&t=4001&k=${"ab".repeat(32)}&n=Band`;

const linkIn = (text: string) => {
  const r = readInvite(text);
  return r.kind === "link" ? r.link : r.kind;
};

describe("readInvite", () => {
  it("takes the link itself", () => {
    expect(readInvite(LINK)).toMatchObject({ kind: "link", link: LINK, ticket: { name: "Late Night Mix" } });
    expect(linkIn(`  ${RELAYED}\n`)).toBe(RELAYED);
  });

  it("finds the link in a message", () => {
    expect(linkIn(`Hey, komm rein: ${LINK} bis gleich!`)).toBe(LINK);
    expect(linkIn(`${LINK}\nPasswort: 1234`)).toBe(LINK);
    expect(linkIn(`Join here (${LINK}).`)).toBe(LINK);
    expect(linkIn(`Hier ist er: ${LINK}.`)).toBe(LINK);
    expect(linkIn(`<${LINK}>`)).toBe(LINK);
    expect(linkIn(`${RELAYED} bis gleich`)).toBe(RELAYED);
    expect(linkIn(`${RELAYED}.\nDanke`)).toBe(RELAYED);
    expect(linkIn(`${RELAYED} Danke`)).toBe(RELAYED);
    expect(linkIn(`${LINK} 20 Uhr?`)).toBe(LINK);
  });

  it("puts a wrapped link back together, wherever it broke", () => {
    for (const link of [LINK, RELAYED]) {
      // The very end of a host name can't be told from the next word.
      const end = link === RELAYED ? link.length - 1 : link.length;
      for (let i = 1; i < end; i++) {
        expect(linkIn(`${link.slice(0, i)}\n${link.slice(i)}`), link.slice(0, i)).toBe(link);
      }
    }
    expect(linkIn(`Hi!\n${LINK.slice(0, 70)}\n${LINK.slice(70)}\nBis gleich`)).toBe(LINK);
  });

  it("passes over a broken link to a good one", () => {
    expect(linkIn(`reamesh://join/abc oder ${LINK}`)).toBe(LINK);
  });

  it("knows a relay code from an invite", () => {
    expect(readInvite(CODE)).toEqual({ kind: "relay", code: CODE });
    expect(readInvite(`Unser Relay: ${CODE}`)).toEqual({ kind: "relay", code: CODE });
    // Both in one message: the invite is what the field is for.
    expect(linkIn(`${CODE}\n${LINK}`)).toBe(LINK);
  });

  it("holds back while a link is being typed", () => {
    for (const text of ["", " ", "r", "ReaMesh:", "reamesh://join/"]) {
      expect(readInvite(text).kind).toBe("empty");
    }
    for (const text of ["hallo", "reamesh://join/abc", "https://reamesh.com", "reamesh://relay/abc"]) {
      expect(readInvite(text).kind).toBe("none");
    }
  });
});
