// What is typed into the chat but not sent yet, one draft per session. Kept in
// localStorage, so the Chat screen and the HUD share it and a rebuilt HUD window
// still has it. A sent text leaves the field at once and is let go of only when the
// core has it; if that never happens it comes back.

import { useEffect, useSyncExternalStore } from "react";
import { cleanMessage, entries, messageTooLong, newId, num, str, type ChatFrame } from "./chat";

const KEY = "reamesh.chatDrafts";
/** The core answers within a few frames; past this the text goes back. */
export const RETURN_MS = 5000;
/** Sessions whose drafts are kept. */
const KEEP = 8;

interface Sending {
  id: string;
  text: string;
  at: number;
}

export interface Draft {
  text: string;
  /** Gone out, not seen in a frame yet; the oldest first. */
  sending: Sending[];
}

export const EMPTY_DRAFT: Draft = { text: "", sending: [] };

/** `d` without the texts the core has. Those it never got go back into the field
 *  together, once none may still be taken: so they keep their order. */
export function settleDraft(d: Draft, taken: (id: string) => boolean, now: number): Draft {
  const sending = d.sending.filter((s) => !taken(s.id));
  if (sending.some((s) => Math.abs(now - s.at) < RETURN_MS)) {
    return sending.length === d.sending.length ? d : { text: d.text, sending };
  }
  if (d.sending.length === 0) return d;
  return { text: [...sending.map((s) => s.text), d.text].filter(Boolean).join("\n"), sending: [] };
}

type Drafts = Record<string, Draft>;

function read(): Drafts {
  try {
    const v = JSON.parse(localStorage.getItem(KEY) ?? "{}") as Record<string, Partial<Draft> | null>;
    return Object.fromEntries(
      Object.entries(v ?? {}).map(([key, d]) => [
        key,
        {
          text: str(d?.text),
          sending: entries<Sending>(d?.sending).map((s) => ({ id: s.id, text: str(s.text), at: num(s.at) })),
        },
      ]),
    );
  } catch {
    return {};
  }
}

let current = read();
const listeners = new Set<() => void>();

export function getDraft(key: string): Draft {
  return current[key] ?? EMPTY_DRAFT;
}

export function putDraft(key: string, d: Draft) {
  if (!key || d === getDraft(key)) return;
  const { [key]: _old, ...rest } = current;
  const next = Object.entries(rest);
  // The newest last, so the oldest go first.
  if (d.text || d.sending.length) next.push([key, d]);
  current = Object.fromEntries(next.slice(-KEEP));
  try {
    localStorage.setItem(KEY, JSON.stringify(current));
  } catch {
    // Storage full or blocked: the draft lasts as long as this window.
  }
  listeners.forEach((l) => l());
}

if (typeof window !== "undefined") {
  window.addEventListener("storage", (e) => {
    if (e.key !== KEY) return;
    current = read();
    listeners.forEach((l) => l());
  });
}

/** The chat's text field: what stands in it, and sending it. */
export function useChatDraft(chat: ChatFrame | null | undefined, send: (cmd: Record<string, unknown>) => void) {
  const key = chat?.key ?? "";
  const draft = useSyncExternalStore(
    (cb) => {
      listeners.add(cb);
      return () => listeners.delete(cb);
    },
    () => getDraft(key),
  );
  useEffect(() => {
    if (!chat || draft.sending.length === 0) return;
    const taken = (id: string) => [chat.items, chat.pending, chat.unsent].some((l) => l.some((x) => x.id === id));
    const settle = () => putDraft(key, settleDraft(getDraft(key), taken, Date.now()));
    settle();
    const id = setTimeout(settle, Math.max(0, draft.sending[draft.sending.length - 1].at + RETURN_MS - Date.now()) + 50);
    return () => clearTimeout(id);
  }, [chat, draft, key]);

  return {
    text: draft.text,
    setText: (text: string) => putDraft(key, { ...getDraft(key), text }),
    /** The id it went out under; null when there was nothing to send or it is too long. */
    submit: (): string | null => {
      const { text: typed, sending } = getDraft(key);
      const text = cleanMessage(typed);
      if (!chat?.live || !text || messageTooLong(text)) return null;
      const id = newId();
      putDraft(key, { text: "", sending: [...sending, { id, text, at: Date.now() }] });
      send({ cmd: "chat_send", key, id, text });
      return id;
    },
  };
}
