// Where hosting puts media it copies into the project (files the project uses
// from outside its folder). The extension does the copying; this is the
// user's choice, kept in localStorage (shared by every window, Settings on
// macOS included) and sent to each extension on connect and on change.

import { useSyncExternalStore } from "react";

export type MediaFolderMode = "reaper" | "beside" | "custom";

export interface MediaFolder {
  /** reaper: the project's own media path in REAPER, else `DEFAULT_MEDIA_FOLDER`;
   *  beside: next to the project file; custom: `folder`, inside the project. */
  mode: MediaFolderMode;
  /** For `custom`: a folder relative to the project, placeholders allowed.
   *  Empty or invalid falls back to `DEFAULT_CUSTOM_FOLDER`. */
  folder: string;
}

export const DEFAULT_MEDIA_FOLDER = "Media";
/** An own folder left empty: "Nightfall Media" next to Nightfall.rpp
 *  (`kDefaultCustomFolder` in the extension). */
export const DEFAULT_CUSTOM_FOLDER = "$project Media";

const KEY = "reamesh.mediaFolder";
const DEFAULTS: MediaFolder = { mode: "reaper", folder: "" };
const MODES: MediaFolderMode[] = ["reaper", "beside", "custom"];

function read(): MediaFolder {
  try {
    const v = JSON.parse(localStorage.getItem(KEY) ?? "null") as Partial<MediaFolder> | null;
    if (!v || typeof v !== "object") return DEFAULTS;
    return {
      mode: MODES.includes(v.mode as MediaFolderMode) ? (v.mode as MediaFolderMode) : "reaper",
      folder: typeof v.folder === "string" ? v.folder : "",
    };
  } catch {
    return DEFAULTS;
  }
}

let current = read();
const listeners = new Set<() => void>();

function subscribe(cb: () => void): () => void {
  listeners.add(cb);
  return () => listeners.delete(cb);
}

// The other window changed it: follow, so this window's screen and its next
// connect agree with what was chosen there.
if (typeof window !== "undefined") {
  window.addEventListener("storage", (e) => {
    if (e.key !== KEY) return;
    current = read();
    listeners.forEach((l) => l());
  });
}

export function subscribeMediaFolder(cb: () => void): () => void {
  return subscribe(cb);
}

/** For sending: as stored, in case the other window changed it last. A folder
 *  that leaves the project isn't sent, which makes it the default one. */
export function getMediaFolder(): MediaFolder {
  const stored = read();
  return leavesProject(stored.folder) ? { ...stored, folder: "" } : stored;
}

export function useMediaFolder(): MediaFolder {
  return useSyncExternalStore(subscribe, () => current);
}

export function setMediaFolder(patch: Partial<MediaFolder>) {
  current = { ...current, ...patch };
  try {
    localStorage.setItem(KEY, JSON.stringify(current));
  } catch {
    // Private window or full storage: the choice lasts until the app closes.
  }
  listeners.forEach((l) => l());
}

/** A folder relative to the project, '/'-joined, or "" when `s` isn't one.
 *  Mirrors `cleanRelativeFolder` in the extension, which has the last word. */
export function cleanRelativeFolder(s: string): string {
  if (!s || s.length > 240 || s[0] === "/" || s[0] === "\\") return "";
  const parts: string[] = [];
  for (const part of s.split(/[/\\]/)) {
    if (part === "") continue;
    if (part === "." || part === ".." || part.endsWith(".") || part.endsWith(" ")) return "";
    // Control characters and what Windows can't put in a name.
    // eslint-disable-next-line no-control-regex
    if (/[\u0000-\u001f:*?"<>|]/.test(part)) return "";
    parts.push(part);
  }
  return parts.join("/");
}

/** Whether a folder as typed, its placeholders still in it, points out of the
 *  project: a full path (`/x`, `\\server`, `~`, `C:`) or one with a `..` in it.
 *  Asked before the placeholders are filled in, because filling them in tidies
 *  a leading separator and a `..` away and would make folders inside the
 *  project of them. */
export function leavesProject(typed: string): boolean {
  const s = typed.trim();
  return /^([/\\~]|[a-z]:)/i.test(s) || s.split(/[/\\]/).some((part) => part.trim() === "..");
}

/** The placeholders a custom folder may use. Filled in by the extension when
 *  hosting starts (`expandFolderTemplate` in reamesh.cpp); the app only previews
 *  them. */
export const FOLDER_VARS = ["project", "author", "date", "year", "month", "day", "time"] as const;
export type FolderVar = (typeof FOLDER_VARS)[number];
/** The ones worth a button. The parts of a date are for those who know them. */
export const FOLDER_CHIPS = ["project", "author", "date", "time"] as const satisfies readonly FolderVar[];

export interface FolderValues {
  project: string;
  author: string;
  at: Date;
}

/** A placeholder's value as part of one folder name. */
const namePart = (v: string) =>
  // eslint-disable-next-line no-control-regex
  v.replace(/[\u0000-\u001f/\\:*?"<>|]/g, "-");

/** Mirrors `expandFolderTemplate` in the extension: placeholders filled in,
 *  and names left empty or ending in a space or dot by them tidied up. */
export function expandFolderTemplate(tpl: string, v: FolderValues): string {
  const two = (n: number) => String(n).padStart(2, "0");
  const d = v.at;
  const values: Record<FolderVar, string> = {
    project: namePart(v.project),
    author: namePart(v.author),
    date: `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())}`,
    year: String(d.getFullYear()),
    month: two(d.getMonth() + 1),
    day: two(d.getDate()),
    time: `${two(d.getHours())}-${two(d.getMinutes())}`,
  };
  const out = tpl.replace(/\$(project|author|date|year|month|day|time)/g, (_, k: FolderVar) => values[k]);
  return out
    .split(/[/\\]/)
    .map((part) => part.replace(/^ +/, "").replace(/[. ]+$/, ""))
    .filter(Boolean)
    .join("/");
}
