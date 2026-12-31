import { getCurrentWindow, UserAttentionType } from "@tauri-apps/api/window";
import type { ExtState } from "./types";

/** Something on the way into a session waits for the user now: the plugin check, or
 *  the Lobby after a join that failed. `before` is the previous frame of this REAPER. */
export function needsUser(before: ExtState | null, now: ExtState): boolean {
  if (now.verify) return !before?.verify;
  const failed = !!now.error && (now.mode === "idle" || now.mode === "browsing");
  return before?.mode === "downloading" && failed;
}

/** The Dock icon jumps once, the taskbar button lights up, unless the user is here
 *  already. */
export function callForUser() {
  if (document.hasFocus()) return;
  try {
    getCurrentWindow().requestUserAttention(UserAttentionType.Informational).catch(() => {});
  } catch {
    // Not running inside Tauri.
  }
}
