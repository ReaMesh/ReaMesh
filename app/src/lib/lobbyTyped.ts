// What was typed into the Lobby and isn't used yet. The Lobby leaves the screen for
// Settings (a page of the same window on Windows and Linux), the chat or a REAPER
// that restarts, and this brings it back as it was. In memory only, passwords being
// part of it, and gone once a session starts.

export interface LobbyTyped {
  /** What is in the invite field, null while that is closed. */
  invite: string | null;
  invitePass: string;
  hostPass: string;
}

const NOTHING: LobbyTyped = { invite: null, invitePass: "", hostPass: "" };

/** By control-server port: every REAPER has a Lobby of its own. */
const byPort = new Map<number, LobbyTyped>();

export function lobbyTyped(port: number | null): LobbyTyped {
  return (port !== null && byPort.get(port)) || NOTHING;
}

export function keepLobbyTyped(port: number | null, part: Partial<LobbyTyped>) {
  if (port !== null) byPort.set(port, { ...lobbyTyped(port), ...part });
}

export function forgetLobbyTyped(port: number) {
  byPort.delete(port);
}
