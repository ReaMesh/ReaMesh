import { describe, expect, it } from "vitest";
import {
  chatBlocks,
  chatShown,
  lastLine,
  linkParts,
  messageTooLong,
  newId,
  newest,
  normalizeChat,
  shownUnsent,
  unreadMessages,
  type ChatMessage,
  type Unsent,
} from "./chat";

const at = Date.UTC(2026, 0, 5, 20, 14);
const say = (n: number, who: string, text = `m${n}`, over: Partial<ChatMessage> = {}): ChatMessage => ({
  n,
  id: `id${n}`,
  who,
  name: who === "me" ? "Ben" : "Lena",
  color: "#7ed27e",
  ts: at + n * 1000,
  text,
  ...over,
});
const chat = (over: Record<string, unknown> = {}) =>
  normalizeChat({ key: "s1", me: "me", live: true, items: [], ...over });
const BEN = { name: "Ben", color: "#7ed27e" };

describe("normalizeChat", () => {
  it("fills in what an odd frame leaves out", () => {
    const c = normalizeChat({ key: 7, items: "x", pending: [null, { id: "a" }], old: ["Sam", 3] });
    expect(c).toMatchObject({ key: "", live: false, read: 0, items: [], unsent: [], old: ["Sam", ""] });
    expect(c.pending).toHaveLength(1);
  });

  it("has text where text belongs, whatever a message brings", () => {
    const c = normalizeChat({ key: "s1", items: [{ id: "a", text: 4, name: null, ts: "x" }], unsent: [{ id: "u", kind: "say" }] });
    expect(c.items[0]).toEqual({ id: "a", n: 0, who: "", name: "", color: "", ts: 0, text: "" });
    expect(c.unsent[0].text).toBe("");
    expect(lastLine(c, "Ben")).toEqual({ name: "", text: "" });
  });

  it("puts the messages into the host's order", () => {
    expect(chat({ items: [say(3, "l"), say(1, "me")] }).items.map((m) => m.n)).toEqual([1, 3]);
  });
});

describe("chatShown", () => {
  it("needs someone to write to, or something to read", () => {
    expect(chatShown(chat(), 0)).toBe(false);
    expect(chatShown(chat(), 1)).toBe(true);
    expect(chatShown(chat({ live: false }), 1)).toBe(false);
    expect(chatShown(chat({ live: false, items: [say(1, "l")] }), 0)).toBe(true);
    expect(chatShown(chat({ key: "", items: [say(1, "l")] }), 1)).toBe(false);
    expect(chatShown(undefined, 1)).toBe(false);
  });
});

describe("unread", () => {
  it("counts the others' messages above the mark", () => {
    const c = chat({ read: 2, items: [say(1, "l"), say(2, "l"), say(3, "me"), say(4, "l")] });
    expect(unreadMessages(c).map((m) => m.n)).toEqual([4]);
    expect(newest(c)).toBe(4);
    expect(newest(chat())).toBe(0);
  });
});

describe("chatBlocks", () => {
  it("puts one person's lines under one name until someone else writes or time passes", () => {
    const items = [
      say(1, "me"),
      say(2, "l"),
      say(3, "l"),
      say(4, "l", "later", { ts: at + 6 * 60_000 }),
      say(5, "me"),
    ];
    expect(chatBlocks(chat({ items }), BEN).map((b) => b.lines.length)).toEqual([1, 2, 1, 1]);
  });

  it("tells two people with one name apart, and a new name of one person", () => {
    const items = [say(1, "l"), say(2, "x"), say(3, "x", "hi", { name: "Alex" })];
    expect(chatBlocks(chat({ items }), BEN)).toHaveLength(3);
  });

  it("ends with the own messages on their way, each only once", () => {
    const pending = [
      { id: "id1", ts: at, text: "m1" },
      { id: "p", ts: at + 2000, text: "on its way" },
    ];
    const [block, ...rest] = chatBlocks(chat({ items: [say(1, "me")], pending }), BEN);
    expect(rest).toEqual([]);
    expect(block.lines).toEqual([
      { id: "id1", text: "m1", pending: false },
      { id: "p", text: "on its way", pending: true },
    ]);
  });

  it("parts what is new from what was seen, but not from nothing", () => {
    const items = [say(1, "l"), say(2, "l"), say(3, "l"), say(4, "me")];
    const parts = (fresh: string) => chatBlocks(chat({ items }), BEN, fresh).map((b) => [b.key, !!b.fresh]);
    expect(parts("id2")).toEqual([["id1", false], ["id2", true], ["id4", false]]);
    expect(parts("id4")).toEqual([["id1", false], ["id4", true]]);
    expect(parts("id1")).toEqual([["id1", false], ["id4", false]]);
    expect(parts("gone")).toEqual([["id1", false], ["id4", false]]);
  });
});

describe("lastLine", () => {
  it("is the newest message on one line", () => {
    expect(lastLine(chat(), "Ben")).toBeNull();
    const items = [say(1, "l", "hold the line\nlet it break ")];
    expect(lastLine(chat({ items }), "Ben")).toEqual({ name: "Lena", text: "hold the line let it break" });
    const pending = [{ id: "p", ts: at, text: "yes" }];
    expect(lastLine(chat({ items, pending }), "Ben")).toEqual({ name: "Ben", text: "yes" });
  });
});

describe("shownUnsent", () => {
  const u = (kind: Unsent["kind"], reason: Unsent["reason"]) =>
    ({ id: kind + reason, kind, text: "x", session: "Nightfall", reason }) as Unsent;

  it("holds back what may still go out", () => {
    const list = [u("say", "over"), u("say", "size"), u("add", "full")];
    expect(shownUnsent(list, ["say"], false).map((x) => x.reason)).toEqual(["size"]);
    expect(shownUnsent(list, ["say"], true).map((x) => x.reason)).toEqual(["over", "size"]);
    expect(shownUnsent(list, ["add", "text"], false).map((x) => x.reason)).toEqual(["full"]);
  });
});

describe("messageTooLong", () => {
  it("counts bytes, without the space around the text", () => {
    expect(messageTooLong("a".repeat(4096) + "\n ")).toBe(false);
    expect(messageTooLong("a".repeat(4097))).toBe(true);
    expect(messageTooLong("ü".repeat(2049))).toBe(true);
  });
});

describe("linkParts", () => {
  const links = (s: string) => linkParts(s).filter((p) => p.href).map((p) => p.text);

  it("keeps every character", () => {
    const s = "see https://a.example/x?y=1, or http://b.example.\nthanks";
    expect(linkParts(s).map((p) => p.text).join("")).toBe(s);
    expect(links(s)).toEqual(["https://a.example/x?y=1", "http://b.example"]);
  });

  it("leaves brackets around an address out, and those in it alone", () => {
    expect(links("(https://a.example/x)")).toEqual(["https://a.example/x"]);
    expect(links("https://a.example/x_(y)")).toEqual(["https://a.example/x_(y)"]);
  });

  it("takes web addresses only", () => {
    expect(links("file:///etc/hosts javascript:alert(1) www.a.example https://")).toEqual([]);
  });
});

it("makes ids the core accepts", () => {
  expect(newId()).toMatch(/^[0-9a-f]{32}$/);
  expect(newId()).not.toBe(newId());
});
