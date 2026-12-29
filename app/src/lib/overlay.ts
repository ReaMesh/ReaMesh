// Thin wrappers over the Tauri backend that opens/closes the floating presence
// overlay window. Both swallow errors so the plain-browser dev build (no Tauri
// backend) and any transient window race never surface to the user.

import { invoke } from "@tauri-apps/api/core";

/** Open (or re-target) the presence HUD for one REAPER instance.
 *
 *  `port` selects the roster source. `pid` selects the matching REAPER window
 *  when multiple instances are open. */
export function openOverlay(port: number, pid: number | null) {
  invoke("open_overlay", { port, pid }).catch(() => {});
}

export function closeOverlay() {
  invoke("close_overlay").catch(() => {});
}

const MESSAGE_KEY = "reamesh.hudMessage";
/** A HUD window is up well within this. */
const MESSAGE_WAIT_MS = 10_000;

/** For the HUD that is about to come up for this REAPER: open the chat field. */
export function askHudMessage(port: number) {
  try {
    localStorage.setItem(MESSAGE_KEY, JSON.stringify({ port, at: Date.now() }));
  } catch {
    // Storage blocked: the HUD comes up without the field.
  }
}

/** Whether that was asked of this HUD; true only once. */
export function takeHudMessage(port: number): boolean {
  try {
    const asked = JSON.parse(localStorage.getItem(MESSAGE_KEY) ?? "null");
    if (asked?.port !== port) return false;
    localStorage.removeItem(MESSAGE_KEY);
    return Date.now() - asked.at < MESSAGE_WAIT_MS;
  } catch {
    return false;
  }
}

/** Tell the backend which REAPERs are in a session, so the quit handler can
 *  leave/stop each one (and confirm, if hosting) before the app exits.
 *  `transfer`: files are on their way that quitting would cut off. */
export function setSessionState(sessions: { port: number; hosting: boolean; transfer: boolean }[]) {
  invoke("set_session_state", { sessions }).catch(() => {});
}
