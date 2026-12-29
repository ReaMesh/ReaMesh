// Whether hosting saves the session's chat in the project. The core does the
// saving; this is the user's choice, off by default, kept in localStorage (shared
// by every window, Settings on macOS included) and sent to each extension on
// connect and by the window it was switched in.

import { useSyncExternalStore } from "react";

const KEY = "reamesh.chatSave";

function read(): boolean {
  try {
    return localStorage.getItem(KEY) === "1";
  } catch {
    return false;
  }
}

let current = read();
const listeners = new Set<() => void>();
const switched = new Set<() => void>();

function subscribe(cb: () => void): () => void {
  listeners.add(cb);
  return () => listeners.delete(cb);
}

/** Only where the user switched it: every window hears of the change, and one of
 *  them has to pass it on. */
export function onChatSaveSwitched(cb: () => void) {
  switched.add(cb);
}

if (typeof window !== "undefined") {
  window.addEventListener("storage", (e) => {
    if (e.key !== KEY) return;
    current = read();
    listeners.forEach((l) => l());
  });
}

export const getChatSave = () => current;

export function useChatSave(): boolean {
  return useSyncExternalStore(subscribe, getChatSave);
}

export function setChatSave(on: boolean) {
  if (on === current) return;
  current = on;
  try {
    localStorage.setItem(KEY, on ? "1" : "0");
  } catch {
    // Storage blocked: the choice lasts until the app closes.
  }
  listeners.forEach((l) => l());
  switched.forEach((l) => l());
}
