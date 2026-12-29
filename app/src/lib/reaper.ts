// REAPER on this machine while it isn't connected: what it still needs before
// it can answer, and what the app can do about it. Shared by the first-run
// setup and the waiting screen.

import { useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { openPath } from "@tauri-apps/plugin-opener";
import { toast } from "sonner";
import { scanSoon } from "@/lib/connection";
import { t } from "@/lib/i18n";
import { isMac } from "@/lib/platform";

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

/** What REAPER needs, polled once the extension is `installed`; undefined until
 *  the first answer. `launch` starts REAPER and counts as `wait` right away. */
export function useReaper(installed = true) {
  const [need, setNeed] = useState<ReaperNeed>();
  const launchedAt = useRef(0);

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
          if (n !== "open") launchedAt.current = 0;
          setNeed(Date.now() - launchedAt.current < LAUNCH_MS ? "wait" : n);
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
    try {
      // macOS has one canonical bundle path; on Windows and Linux the program's
      // location varies by install, so the backend resolves it (the webview can't).
      if (isMac) await openPath("/Applications/REAPER.app");
      else await invoke("launch_reaper");
    } catch {
      toast.error(t("couldntOpenReaper"));
      return;
    }
    launchedAt.current = Date.now();
    setNeed("wait");
    scanSoon();
  };

  return { need, launch };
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
