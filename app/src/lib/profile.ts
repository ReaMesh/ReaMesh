// Local profile: a display name and identity color, persisted on this
// machine only (no accounts). Sent to every REAPER instance on connect and
// whenever it changes; the extension gossips it to session peers as a
// presence beacon.

import { useSyncExternalStore } from "react";
import { emit, listen } from "@tauri-apps/api/event";

export interface Profile {
  name: string;
  color: string;
}

/** Identity palette for the dark theme. */
export const PALETTE = [
  "#f06464", // coral
  "#f0a05a", // amber
  "#e8d35c", // gold
  "#7ed27e", // green
  "#5cc8c8", // teal
  "#6aa6f0", // blue
  "#9d8cf0", // violet
  "#e87ec8", // pink
];

/** What the colors are called, in the palette's order. */
export const PALETTE_NAMES = [
  "colorRed",
  "colorOrange",
  "colorYellow",
  "colorGreen",
  "colorTurquoise",
  "colorBlue",
  "colorPurple",
  "colorPink",
] as const;

const NAME_MAX = 32;
/** The core keeps no more code points of a name (`clamp_profile`). */
const NAME_MAX_POINTS = 64;
const graphemes = "Segmenter" in Intl ? new Intl.Segmenter(undefined, { granularity: "grapheme" }) : undefined;

/** A name no longer than it may be, counted in characters as they are seen: an
 *  emoji is one, whatever it is made of, and is never cut in half. */
export function clipName(name: string): string {
  let out = "";
  let count = 0;
  let points = 0;
  for (const segment of graphemes ? Array.from(graphemes.segment(name), (g) => g.segment) : name) {
    points += [...segment].length;
    if (++count > NAME_MAX || points > NAME_MAX_POINTS) break;
    out += segment;
  }
  return out;
}

const KEY = "reamesh.profile";

export function getProfile(): Profile {
  if (current) return current;
  return (current = readProfile());
}

/** Subscribe a component to profile edits made anywhere in the window. */
export function useProfile(): Profile {
  return useSyncExternalStore(
    (cb) => {
      listeners.add(cb);
      return () => listeners.delete(cb);
    },
    getProfile,
  );
}

function readProfile(): Profile {
  try {
    const raw = localStorage.getItem(KEY);
    if (raw) {
      const p = JSON.parse(raw);
      if (typeof p.name === "string" && typeof p.color === "string") return p;
    }
  } catch {
    // fall through to default
  }
  // Persist the initial random color so reconnects and other REAPER instances
  // use the same identity color.
  const p: Profile = {
    name: "",
    color: PALETTE[Math.floor(Math.random() * PALETTE.length)],
  };
  try {
    saveProfile(p);
  } catch {
    // localStorage unavailable: at least this call is self-consistent
  }
  return p;
}

// One in-memory copy so the Lobby's name card and Settings stay in step.
let current: Profile | null = null;
const listeners = new Set<() => void>();

export function saveProfile(p: Profile) {
  current = p;
  listeners.forEach((l) => l());
  try {
    localStorage.setItem(KEY, JSON.stringify(p));
  } catch {
    // storage unavailable/full: the in-memory profile still reaches the extension
  }
}

// The Lobby and the macOS Settings window both edit the profile, and each
// window keeps its own copy: an edit is announced to the others. A window skips
// its own announcement, which can arrive after a newer keystroke.
const WINDOW_ID = Math.random().toString(36).slice(2);

export function announceProfile(p: Profile) {
  emit("profile-changed", { from: WINDOW_ID, profile: p }).catch(() => {});
}

listen<{ from: string; profile: Profile }>("profile-changed", (e) => {
  if (e.payload.from === WINDOW_ID) return;
  current = e.payload.profile;
  listeners.forEach((l) => l());
}).catch(() => {});
