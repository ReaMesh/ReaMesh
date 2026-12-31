// Tailscale, the way to work together without being in one network (or having a
// relay): whether it is on here, and the steps for it, which are in Settings →
// Network and can be opened from the setup and any other screen.

import { useEffect, useState, useSyncExternalStore } from "react";
import { invoke } from "@tauri-apps/api/core";
import { emit, listen } from "@tauri-apps/api/event";
import { openSettings } from "@/lib/settingsTab";

export const TAILSCALE_DOWNLOAD = "https://tailscale.com/download";
/** Where the host shares the computer with someone. */
export const TAILSCALE_MACHINES = "https://console.tailscale.com/admin/machines";

const POLL_MS = 3000;

let on = false;

/** Asked again and again while its steps are in sight, so the first one is done
 *  the moment Tailscale is. */
export function useTailscale(): boolean {
  const [now, setNow] = useState(on);
  useEffect(() => {
    let alive = true;
    const ask = () =>
      invoke<boolean>("tailscale_active")
        .then((v) => {
          on = !!v;
          if (alive) setNow(on);
        })
        .catch(() => {}); // plain-browser development: no backend
    ask();
    const id = setInterval(ask, POLL_MS);
    return () => {
      alive = false;
      clearInterval(id);
    };
  }, []);
  return now;
}

/* ---------- the steps in Settings ---------- */

const KEY = "reamesh.tailscaleSteps";

const listeners = new Set<() => void>();
let open: boolean | null = null;

function stepsOpen(): boolean {
  if (open === null) {
    try {
      open = localStorage.getItem(KEY) === "1";
    } catch {
      open = false; // storage unavailable
    }
  }
  return open;
}

export function setStepsOpen(v: boolean) {
  open = v;
  listeners.forEach((l) => l());
  try {
    localStorage.setItem(KEY, v ? "1" : "0");
  } catch {
    // Storage unavailable: it holds until the window closes.
  }
}

export function useStepsOpen(): boolean {
  return useSyncExternalStore((cb) => {
    listeners.add(cb);
    return () => listeners.delete(cb);
  }, stepsOpen);
}

// On macOS Settings is a window of its own, and it may be open already.
listen("tailscale-steps", () => setStepsOpen(true)).catch(() => {});

/** Settings, at how to reach someone outside this network. */
export function showTailscaleSteps() {
  setStepsOpen(true);
  emit("tailscale-steps").catch(() => {});
  openSettings("network");
}
