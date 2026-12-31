// REAPER on this machine while it isn't connected: what it still needs before
// it can answer, and what the app can do about it. Shared by the first-run
// setup and the waiting screen.

import { useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { toast } from "sonner";
import { scanSoon } from "@/lib/connection";
import { t } from "@/lib/i18n";

/** What REAPER needs before it can answer:
 *  - `open`: it isn't running;
 *  - `restart`: it was already running when the extension went in, and REAPER
 *    loads extensions only at startup;
 *  - `wait`: it runs with the extension and should answer any moment. */
export type ReaperNeed = "open" | "restart" | "wait";

async function reaperNeed(): Promise<ReaperNeed> {
  const pid = await invoke<number | null>("reaper_pid");
  if (pid == null) return "open";
  return (await invoke<boolean>("extension_stale", { pid })) ? "restart" : "wait";
}

const NEED_POLL_MS = 1000;
/** How long a REAPER started from here may take to show up as a process. */
const LAUNCH_MS = 8000;
/** After this long without an answer, there is something to press again. */
export const SLOW_START_MS = 8000;
/** Even a REAPER that scans many plugins has answered by now: one that hasn't
 *  waits on a dialog, or its extension never loaded. */
export const NO_ANSWER_MS = 25_000;

/** When REAPER was started from here, until it shows up as a process. */
let launchedAt = 0;
const launching = () => Date.now() - launchedAt < LAUNCH_MS;

/** Start REAPER. False, with a message to the user, when that failed. */
export async function launchReaper(): Promise<boolean> {
  launchedAt = Date.now();
  try {
    // Where the program is varies by install, so the backend looks for it.
    await invoke("launch_reaper");
  } catch {
    launchedAt = 0;
    toast.error(t("couldntOpenReaper"));
    return false;
  }
  scanSoon();
  return true;
}

/** Whether a REAPER is running, and so may answer any moment. Yes where the
 *  backend can't tell (a browser preview). */
export async function reaperRunning(): Promise<boolean> {
  try {
    return (await invoke<number | null>("reaper_pid")) !== null;
  } catch {
    return true;
  }
}

const OPEN_KEY = "reamesh.openReaper";

/** Whether the app opens REAPER when it starts. Off unless turned on in
 *  Settings, and read only at that moment, so no window has to follow it. */
export function opensReaper(): boolean {
  try {
    return localStorage.getItem(OPEN_KEY) === "1";
  } catch {
    return false;
  }
}

export function setOpensReaper(on: boolean) {
  try {
    if (on) localStorage.setItem(OPEN_KEY, "1");
    else localStorage.removeItem(OPEN_KEY);
  } catch {
    // Private window or full storage: it stays as it was.
  }
}

/** What REAPER needs, polled once the extension is `installed`; undefined until
 *  the first answer. `launch` starts REAPER and counts as `wait` right away. */
export function useReaper(installed = true) {
  const [need, setNeed] = useState<ReaperNeed | undefined>(() => (launching() ? "wait" : undefined));

  useEffect(() => {
    if (!installed) {
      setNeed(undefined);
      return;
    }
    let live = true;
    const check = () =>
      reaperNeed()
        .then((n) => {
          if (!live) return;
          if (n !== "open") launchedAt = 0;
          setNeed(launching() ? "wait" : n);
        })
        .catch(() => {});
    check();
    const id = setInterval(check, NEED_POLL_MS);
    return () => {
      live = false;
      clearInterval(id);
    };
  }, [installed]);

  const launch = async () => {
    if (await launchReaper()) setNeed("wait");
  };

  return { need, launch };
}

/** The folder of the portable REAPER that is running, null without one. */
export async function portableReaper(): Promise<string | null> {
  try {
    return (await invoke<string | null>("portable_reaper")) ?? null;
  } catch {
    return null;
  }
}

/** Bring the running REAPER to the front. */
export function showReaper() {
  invoke("focus_reaper", { pid: 0 }).catch(() => {});
}

/** Poll the marker written when the extension is loaded but all control ports
 *  are occupied. Without it, this state looks like a missing extension. */
export function usePortTrouble(): boolean {
  const [portless, setPortless] = useState(false);
  useEffect(() => {
    let alive = true;
    const check = () =>
      invoke<boolean>("port_trouble")
        .then((v) => {
          if (alive) setPortless(!!v);
        })
        .catch(() => {});
    check();
    const id = setInterval(check, 7000);
    return () => {
      alive = false;
      clearInterval(id);
    };
  }, []);
  return portless;
}
