// The backend passes a failed file operation on in the system's words, "Access is
// denied. (os error 5)". What the usual ones come down to, to go into a sentence of
// the app's own.

import { t } from "./i18n";
import { isWindows } from "./platform";

type Why = "whyNoAccess" | "whyInUse" | "whyGone";

// The same number means something else on the other side: 5 is a read error on a Mac.
const WINDOWS: Record<number, Why> = { 2: "whyGone", 3: "whyGone", 5: "whyNoAccess", 19: "whyNoAccess", 32: "whyInUse", 33: "whyInUse" };
const UNIX: Record<number, Why> = { 1: "whyNoAccess", 2: "whyGone", 13: "whyNoAccess", 16: "whyInUse", 30: "whyNoAccess" };

/** Names of its own the backend gives the same things. */
const OWN: Record<string, Why> = { "invalid project folder": "whyGone", "not a folder": "whyGone" };

export function osReason(e: unknown, windows = isWindows): string {
  const text = String(e);
  const code = /\(os error (\d+)\)/.exec(text)?.[1];
  const why = OWN[text] ?? (code && (windows ? WINDOWS : UNIX)[Number(code)]);
  if (why) return t(why);
  // The Trash wraps what the system said into its own notation.
  const said = /description: "((?:[^"\\]|\\.)*)"/.exec(text)?.[1];
  return said ? said.replace(/\\(.)/g, "$1") : text;
}
