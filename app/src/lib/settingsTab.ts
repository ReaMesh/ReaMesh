// Which topic of Settings shows. It is kept for the next time Settings opens,
// and any screen can open Settings at the topic it is about.

import { useSyncExternalStore } from "react";
import { invoke } from "@tauri-apps/api/core";
import { emit, listen } from "@tauri-apps/api/event";

export const SETTINGS_TABS = ["general", "reaper", "display", "network", "help"] as const;
export type SettingsTab = (typeof SETTINGS_TABS)[number];

const KEY = "reamesh.settingsTab";
const isTab = (v: unknown): v is SettingsTab => SETTINGS_TABS.includes(v as SettingsTab);

const listeners = new Set<() => void>();
let current: SettingsTab | null = null;

function getSettingsTab(): SettingsTab {
  if (current) return current;
  let kept: string | null = null;
  try {
    kept = localStorage.getItem(KEY);
  } catch {
    // Storage unavailable: start at the first topic.
  }
  return (current = isTab(kept) ? kept : "general");
}

export function setSettingsTab(tab: SettingsTab) {
  current = tab;
  listeners.forEach((l) => l());
  try {
    localStorage.setItem(KEY, tab);
  } catch {
    // Storage unavailable: the choice holds until the window closes.
  }
}

export function useSettingsTab(): SettingsTab {
  return useSyncExternalStore((cb) => {
    listeners.add(cb);
    return () => listeners.delete(cb);
  }, getSettingsTab);
}

// On macOS Settings is a window of its own, and it may be open already.
listen<unknown>("settings-tab", ({ payload }) => {
  if (isTab(payload)) setSettingsTab(payload);
}).catch(() => {});

export function openSettings(tab: SettingsTab) {
  setSettingsTab(tab);
  emit("settings-tab", tab).catch(() => {});
  invoke("open_settings").catch(() => {});
}
