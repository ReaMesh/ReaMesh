import { describe, expect, it, vi } from "vitest";
import { EMPTY_DRAFT, RETURN_MS, getDraft, putDraft, settleDraft } from "./drafts";

const out = { id: "a", text: "one more?", at: 1000 };
const sending = [out];
const never = () => false;

describe("settleDraft", () => {
  it("lets go of a text the core has", () => {
    expect(settleDraft({ text: "next", sending }, (id) => id === "a", 1000)).toEqual({ text: "next", sending: [] });
  });

  it("waits, then gives the text back in front of what was typed since", () => {
    const d = { text: "", sending };
    expect(settleDraft(d, never, 999 + RETURN_MS)).toBe(d);
    expect(settleDraft(d, never, 1000 + RETURN_MS)).toEqual({ text: "one more?", sending: [] });
    expect(settleDraft({ text: "next", sending }, never, 1000 + RETURN_MS).text).toBe("one more?\nnext");
  });

  it("gives several back together, in the order they went out, without the ones taken", () => {
    const d = { text: "", sending: [out, { ...out, id: "b", text: "two" }, { ...out, id: "c", text: "three", at: 4000 }] };
    const had = settleDraft(d, (id) => id === "a", 1000 + RETURN_MS);
    expect(had).toEqual({ text: "", sending: d.sending.slice(1) });
    expect(settleDraft(had, never, 4000 + RETURN_MS)).toEqual({ text: "two\nthree", sending: [] });
  });

  it("does not wait for a clock that was set back", () => {
    expect(settleDraft({ text: "", sending: [{ ...out, at: 1e12 }] }, never, 1000).text).toBe("one more?");
  });

  it("leaves a draft alone that isn't going anywhere", () => {
    expect(settleDraft(EMPTY_DRAFT, never, 1e12)).toBe(EMPTY_DRAFT);
  });
});

describe("the store", () => {
  it("keeps one draft per session, the newest eight, and no empty ones", () => {
    for (let i = 0; i < 10; i++) putDraft(`s${i}`, { text: `t${i}`, sending: [] });
    expect(getDraft("s1")).toBe(EMPTY_DRAFT);
    expect(getDraft("s2").text).toBe("t2");
    putDraft("s9", EMPTY_DRAFT);
    expect(getDraft("s9")).toBe(EMPTY_DRAFT);
    const stored = JSON.parse(localStorage.getItem("reamesh.chatDrafts")!);
    expect(Object.keys(stored)).toEqual(["s2", "s3", "s4", "s5", "s6", "s7", "s8"]);
    putDraft("", { text: "x", sending: [] });
    expect(getDraft("")).toBe(EMPTY_DRAFT);
  });

  it("reads only what it knows", async () => {
    localStorage.setItem("reamesh.chatDrafts", '{"a":7,"b":null,"c":{"text":4,"sending":{}},"d":{"text":"x","sending":[{"id":"i"},3]}}');
    vi.resetModules();
    const { getDraft: fresh } = await import("./drafts");
    for (const key of ["a", "b", "c"]) expect(fresh(key)).toEqual(EMPTY_DRAFT);
    expect(fresh("d")).toEqual({ text: "x", sending: [{ id: "i", text: "", at: 0 }] });
  });
});
