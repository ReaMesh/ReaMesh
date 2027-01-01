// What someone puts into the Lobby's invite field: the link itself, the whole chat
// message around it, or something else that was at hand, like a relay code.

import { RELAY_PREFIX, parseRelayCode } from "./relay";
import { TICKET_PREFIX, decodeTicket, type TicketInfo } from "./ticket";

export type InviteText =
  /** Nothing yet, or only the first letters of a link. */
  | { kind: "empty" }
  | { kind: "link"; link: string; ticket: TicketInfo }
  | { kind: "relay"; code: string }
  | { kind: "none" };

/** What a link is made of, everything else in it being percent-encoded. */
const NOT_IN_LINK = /[^A-Za-z0-9\-._~%?&=,:/]/;

/** The sentence's punctuation after a link that stands at the end of it. */
const trimEnd = (link: string) => link.replace(/[.,:;!?]+$/, "");

/** Whether `next`, after a line break or a space, still belongs to `link`, which is
 *  complete without it: chat and email break long links. Only a piece with a link's
 *  own signs in it, or the lone rest of a port or a host name at the very end. */
function goesOn(link: string, next: string, last: boolean): boolean {
  if (/[&=~]/.test(next)) return true;
  if (!last) return false;
  if (/[&?][tq]=\d+$/.test(link)) return /^\d+$/.test(next);
  // A host name that can't be whole yet: its last part is missing or a single letter.
  const host = /~([A-Za-z0-9.-]*)$/.exec(link)?.[1];
  return host !== undefined && /^[a-z0-9.-]+$/.test(next) && (next.includes(".") || /(^|[.-])\w?$/.test(host));
}

/** The first text behind `prefix` that `read` accepts. */
function find<T>(text: string, prefix: string, read: (link: string) => T | null): { link: string; value: T } | null {
  const lower = text.toLowerCase();
  for (let at = lower.indexOf(prefix); at >= 0; at = lower.indexOf(prefix, at + 1)) {
    const pieces = text.slice(at).split(/\s+/).filter(Boolean);
    let link = "";
    let found: { link: string; value: T } | null = null;
    for (let i = 0; i < pieces.length; i++) {
      const cut = pieces[i].search(NOT_IN_LINK);
      const piece = cut < 0 ? pieces[i] : pieces[i].slice(0, cut);
      if (found && !goesOn(link, piece, i === pieces.length - 1)) break;
      link += piece;
      const whole = trimEnd(link);
      const value = read(whole);
      if (value !== null) found = { link: whole, value };
      if (cut >= 0) break;
    }
    if (found) return found;
  }
  return null;
}

export function readInvite(text: string): InviteText {
  const bare = text.replace(/\s+/g, "");
  if (TICKET_PREFIX.startsWith(bare.toLowerCase())) return { kind: "empty" };
  // A link broken inside its first letters only turns up with the breaks gone.
  for (const t of [text, bare]) {
    const invite = find(t, TICKET_PREFIX, decodeTicket);
    if (invite) return { kind: "link", link: invite.link, ticket: invite.value };
  }
  for (const t of [text, bare]) {
    const relay = find(t, RELAY_PREFIX, parseRelayCode);
    if (relay) return { kind: "relay", code: relay.link };
  }
  return { kind: "none" };
}
