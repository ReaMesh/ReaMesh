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

/** Tell the backend which REAPERs are in a session, so the quit handler can
 *  leave/stop each one (and confirm, if hosting) before the app exits.
 *  `transfer`: files are on their way that quitting would cut off. */
export function setSessionState(sessions: { port: number; hosting: boolean; transfer: boolean }[]) {
  invoke("set_session_state", { sessions }).catch(() => {});
}
