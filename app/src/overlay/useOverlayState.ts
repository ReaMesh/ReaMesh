// Read state from the exact REAPER instance selected by the main window. The
// overlay sends only what its own controls do (jump, follow, ping, a message);
// session controls stay in the main window.

import { useCallback, useEffect, useRef, useState } from "react";
import { normalizeChat, type ChatFrame } from "@/lib/chat";
import { normalizeNotes, type NotesFrame } from "@/lib/notes";
import { normalizeState, type ExtState } from "@/lib/types";
import { openCtlSocket } from "@/lib/ctlSocket";

const RETRY_MS = 1500;

export function useOverlayState(
  port: number | null,
  /** Takes the actions pressed in that REAPER. */
  onAction: { current: (action: string) => void },
): {
  state: ExtState | null;
  /** null: this extension has none (an older one). */
  chat: ChatFrame | null;
  notes: NotesFrame | null;
  connected: boolean;
  send: (cmd: Record<string, unknown>) => void;
} {
  const [state, setState] = useState<ExtState | null>(null);
  const [chat, setChat] = useState<ChatFrame | null>(null);
  const [notes, setNotes] = useState<NotesFrame | null>(null);
  const [connected, setConnected] = useState(false);
  const wsRef = useRef<WebSocket | null>(null);

  useEffect(() => {
    if (!port) return;
    let ws: WebSocket | null = null;
    let retry: number | undefined;
    let closed = false;

    const schedule = () => {
      retry = window.setTimeout(open, RETRY_MS);
    };

    const open = async () => {
      try {
        ws = await openCtlSocket(port);
      } catch {
        if (!closed) schedule();
        return;
      }
      // Unmounted (or the port changed) while the token was being fetched.
      if (closed) {
        ws.close();
        return;
      }
      wsRef.current = ws;
      ws.onopen = () => setConnected(true);
      ws.onmessage = (ev) => {
        try {
          const msg = JSON.parse(String(ev.data)) as Record<string, unknown>;
          // Same version-skew hardening the main window's socket applies: the
          // frame comes from a separately-versioned process, and a `peers` that
          // isn't an array would take the whole HUD down on render.
          if (msg.type === "state") setState(normalizeState(msg));
          else if (msg.type === "chat") setChat(normalizeChat(msg));
          else if (msg.type === "notes") setNotes(normalizeNotes(msg));
          else if (msg.type === "action") onAction.current(String(msg.action));
        } catch {
          /* ignore malformed frames */
        }
      };
      ws.onclose = () => {
        setConnected(false);
        if (wsRef.current === ws) wsRef.current = null;
        if (!closed) schedule();
      };
      ws.onerror = () => ws?.close();
    };

    open();
    return () => {
      closed = true;
      if (retry) clearTimeout(retry);
      wsRef.current = null;
      ws?.close();
    };
  }, [port, onAction]);

  const send = useCallback((cmd: Record<string, unknown>) => {
    const ws = wsRef.current;
    if (ws && ws.readyState === WebSocket.OPEN) ws.send(JSON.stringify(cmd));
  }, []);

  return { state, chat, notes, connected, send };
}
