// The session chat as the extension's core reports it (the `chat` frame), and what
// the Chat screen, its rows and the HUD work out from it. The core holds the
// messages; the app keeps nothing of them.

import type { Peer } from "./types";

/** A message is refused beyond this (UTF-8 bytes), never cut. */
export const MAX_MESSAGE_BYTES = 4096;
/** The same person again within this long goes under the same name and time. */
const BLOCK_GAP_MS = 5 * 60_000;

export interface ChatMessage {
  /** The host's running number, shared with the notes. */
  n: number;
  /** 32 lower-case hex digits, made by the sender. */
  id: string;
  /** The sender's install; `me` in the frame is this one's. */
  who: string;
  name: string;
  color: string;
  /** Unix ms. */
  ts: number;
  text: string;
}

/** An own message the host hasn't confirmed yet. */
export interface PendingMessage {
  id: string;
  ts: number;
  text: string;
}

/** An own message, note or note text that never reached the others. */
export interface Unsent {
  id: string;
  kind: "say" | "add" | "text";
  text: string;
  /** Where a note belongs, in this user's ruler format. */
  label?: string;
  session: string;
  reason: "over" | "gone" | "closed" | "full" | "size" | "rights";
}

export interface ChatFrame {
  /** The session id, also after its end; "" = no chat to show. */
  key: string;
  me: string;
  /** In a session right now whose host takes messages. */
  live: boolean;
  /** This user may clear the chat. */
  host: boolean;
  /** In a session whose host is too old for the chat. */
  host_old: boolean;
  /** The host saves the chat in the project. */
  saved: boolean;
  /** Hosting without saving it, while the project still has a chat from an earlier
   *  session. Nobody sees that one, but guests get it with the file. */
  stored: boolean;
  /** Up to this number everything has been seen. */
  read: number;
  /** Guests whose ReaMesh is too old for the chat, by name. */
  old: string[];
  items: ChatMessage[];
  pending: PendingMessage[];
  unsent: Unsent[];
}

export const str = (v: unknown) => (typeof v === "string" ? v : "");
export const num = (v: unknown) => (typeof v === "number" && Number.isFinite(v) ? v : 0);

/** The entries of a frame's list that have an id. */
export function entries<T extends { id: string }>(v: unknown): T[] {
  return Array.isArray(v) ? (v.filter((x) => x && typeof x === "object" && str(x.id)) as T[]) : [];
}

export const withText = <T extends { text: string }>(x: T): T => ({ ...x, text: str(x.text) });

export function normalizeChat(msg: Record<string, unknown>): ChatFrame {
  return {
    key: str(msg.key),
    me: str(msg.me),
    live: msg.live === true,
    host: msg.host === true,
    host_old: msg.host_old === true,
    saved: msg.saved === true,
    stored: msg.stored === true,
    read: num(msg.read),
    old: Array.isArray(msg.old) ? msg.old.map(str) : [],
    items: entries<ChatMessage>(msg.items)
      .map((m) => ({ ...withText(m), n: num(m.n), who: str(m.who), name: str(m.name), color: str(m.color), ts: num(m.ts) }))
      .sort((a, b) => a.n - b.n),
    pending: entries<PendingMessage>(msg.pending).map(withText),
    unsent: entries<Unsent>(msg.unsent).map(withText),
  };
}

/** The chat has something to say or to look at: its row and the HUD's icon show. */
export function chatShown(chat: ChatFrame | undefined | null, others: number): boolean {
  if (!chat?.key) return false;
  return (chat.live && others > 0) || chat.items.length > 0 || chat.pending.length > 0;
}

export function unreadMessages(chat: ChatFrame): ChatMessage[] {
  return chat.items.filter((m) => m.n > chat.read && m.who !== chat.me);
}

/** What `chat_read` reports once everything here has been seen. */
export function newest(chat: ChatFrame): number {
  return chat.items.reduce((n, m) => Math.max(n, m.n), 0);
}

export interface ChatLine {
  id: string;
  text: string;
  pending: boolean;
}

/** One person's lines in a row, under one name and time. */
export interface ChatBlock {
  key: string;
  who: string;
  name: string;
  color: string;
  ts: number;
  lines: ChatLine[];
  /** From here on nothing had been seen; never on the first one. */
  fresh?: boolean;
}

/** The list as it is shown: the host's order, then the own messages on their way.
 *  The message `fresh` begins a block of its own, also in the middle of one. */
export function chatBlocks(
  chat: Pick<ChatFrame, "items" | "pending" | "me">,
  self: { name: string; color: string },
  fresh = "",
): ChatBlock[] {
  const blocks: ChatBlock[] = [];
  let last = 0;
  const add = (m: Omit<ChatMessage, "n">, pending: boolean) => {
    const b = blocks[blocks.length - 1];
    const same = b && b.who === m.who && b.name === m.name && b.color === m.color;
    const cut = !!b && m.id === fresh;
    if (same && !cut && Math.abs(m.ts - last) < BLOCK_GAP_MS) {
      b.lines.push({ id: m.id, text: m.text, pending });
    } else {
      blocks.push({
        key: m.id,
        who: m.who,
        name: m.name,
        color: m.color,
        ts: m.ts,
        lines: [{ id: m.id, text: m.text, pending }],
        ...(cut && { fresh: true }),
      });
    }
    last = m.ts;
  };
  for (const m of chat.items) add(m, false);
  const known = new Set(chat.items.map((m) => m.id));
  for (const p of chat.pending) {
    if (!known.has(p.id)) add({ ...p, who: chat.me, ...self }, true);
  }
  return blocks;
}

/** Who wrote a message or a note, for their face. */
export const author = (m: { who: string; name: string; color: string }): Peer => ({
  id: m.who,
  name: m.name,
  color: /^#[0-9a-fA-F]{6}$/.test(m.color) ? m.color : "#8a8a8a",
  is_self: false,
  is_owner: false,
});

/** The newest message as one line, for the chat's row. */
export function lastLine(chat: ChatFrame, selfName: string): { name: string; text: string } | null {
  const own = chat.pending[chat.pending.length - 1];
  const last = chat.items[chat.items.length - 1];
  if (own) return { name: selfName, text: oneLine(own.text) };
  return last ? { name: last.name, text: oneLine(last.text) } : null;
}

export const oneLine = (text: string) => text.replace(/\s+/g, " ").trim();

/** The "not sent" lines a screen shows. What waited for a session's end counts
 *  only once there is no way back into it: `between` = in none, not reconnecting. */
export function shownUnsent(unsent: Unsent[], kinds: Unsent["kind"][], between: boolean): Unsent[] {
  return unsent.filter((u) => kinds.includes(u.kind) && (u.reason !== "over" || between));
}

/** A message as it goes out: "" when there is nothing to send. */
export const cleanMessage = (text: string) => text.replace(/\r\n?/g, "\n").trim();

export const messageTooLong = (text: string) =>
  new TextEncoder().encode(cleanMessage(text)).length > MAX_MESSAGE_BYTES;

export function newId(): string {
  const bytes = crypto.getRandomValues(new Uint8Array(16));
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
}

/** A message's text in pieces, web addresses apart from the rest. */
export function linkParts(text: string): { text: string; href?: string }[] {
  const parts: { text: string; href?: string }[] = [];
  let at = 0;
  for (const m of text.matchAll(/https?:\/\/[^\s<>"]+/gi)) {
    let url = m[0];
    // The sentence's punctuation, and a closing bracket the address didn't open.
    for (;;) {
      const end = url[url.length - 1];
      const loose = end === ")" && !url.includes("(");
      if (!loose && !".,;:!?'".includes(end)) break;
      url = url.slice(0, -1);
    }
    let href: string;
    try {
      href = new URL(url).href;
    } catch {
      continue;
    }
    if (m.index > at) parts.push({ text: text.slice(at, m.index) });
    parts.push({ text: url, href });
    at = m.index + url.length;
  }
  if (at < text.length) parts.push({ text: text.slice(at) });
  return parts;
}
