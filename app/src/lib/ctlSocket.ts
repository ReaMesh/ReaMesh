// Opens a WebSocket to the extension's control server on `port`.
//
// The server only accepts a connection that presents its per-run token as the
// WebSocket subprotocol `reamesh.<token>`. The token sits in a file only this
// user can read; the app backend hands it over (`ctl_token`), so a web page
// that merely knows the port has no way in.

import { invoke } from "@tauri-apps/api/core";

export async function openCtlSocket(port: number): Promise<WebSocket> {
  let token: string | null = null;
  try {
    token = (await invoke<string | null>("ctl_token", { port })) ?? null;
  } catch {
    token = null;
  }
  const url = `ws://127.0.0.1:${port}`;
  // Without a token (an extension from before the token, or a browser
  // preview against a stand-in server) connect plainly: an extension that
  // wants a token then only sends its `hello`, marked `auth: false`, which is
  // still enough to show a version mismatch (see connection.ts).
  return token ? new WebSocket(url, [`reamesh.${token}`]) : new WebSocket(url);
}

/** Whether anything listens on `port`. Without the backend (a browser preview)
 *  there is no telling, so the socket has to be tried. */
export async function ctlListening(port: number): Promise<boolean> {
  try {
    return (await invoke<boolean>("ctl_listening", { port })) !== false;
  } catch {
    return true;
  }
}

/** When each port's token file was last written (`ctl_changed` in the backend). */
export type CtlStamps = Record<string, string>;

/** The ports whose token file is new in `now`: an extension just opened them. */
export function changedPorts(seen: CtlStamps, now: CtlStamps): number[] {
  return Object.keys(now)
    .filter((port) => now[port] !== seen[port])
    .map(Number);
}
