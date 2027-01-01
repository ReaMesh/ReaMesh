// Where a session you join opens in REAPER: in a tab of its own (the default),
// or in the tab in front, in place of the project there. The extension does the
// opening; this is the user's choice, kept in localStorage (shared by every
// window, Settings on macOS included) and sent to each extension on connect and
// on change.

import { useSyncExternalStore } from "react";

const KEY = "reamesh.joinOwnTab";

function read(): boolean {
  try {
    return localStorage.getItem(KEY) !== "0";
  } catch {
    return true;
  }
}

let current = read();
const listeners = new Set<() => void>();

export function subscribeJoinOwnTab(cb: () => void): () => void {
  listeners.add(cb);
  return () => listeners.delete(cb);
}

if (typeof window !== "undefined") {
  window.addEventListener("storage", (e) => {
    if (e.key !== KEY) return;
    current = read();
    listeners.forEach((l) => l());
  });
}

export const getJoinOwnTab = () => current;

export function useJoinOwnTab(): boolean {
  return useSyncExternalStore(subscribeJoinOwnTab, getJoinOwnTab);
}

export function setJoinOwnTab(on: boolean) {
  if (on === current) return;
  current = on;
  try {
    localStorage.setItem(KEY, on ? "1" : "0");
  } catch {
    // Storage blocked: the choice lasts until the app closes.
  }
  listeners.forEach((l) => l());
}
