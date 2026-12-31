import { useEffect, useState, useSyncExternalStore } from "react";
import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
import { MIN_REAPER, reaperVersionKey } from "@/lib/format";
import { t } from "@/lib/i18n";

// Extension-install plumbing: the Tauri backend checks REAPER's resource
// folder and copies the bundled reaper_reamesh.dylib into UserPlugins.
// The custom REAPER folder (portable installs) is persisted backend-side so
// every window (the main one and the macOS Settings window) shares one source
// of truth; we cache it here for synchronous reads in render.

export interface ReaperStatus {
  reaperFound: boolean;
  isReaperDir: boolean;
  resourcePath: string;
  userPlugins: string;
  installed: boolean;
  upToDate: boolean;
  /** Version of a newer build's extension, pre-installed from a downloaded
   *  update before this app restarted into it. */
  preinstalled: string | null;
  /** The REAPER this folder belongs to, as "7.74"; null when that can't be
   *  told without starting it. */
  reaperVersion: string | null;
}

/** What to say when the folder or the extension couldn't be changed. The
 *  backend names the reason in front of the system's own words, which are only
 *  shown for a reason there is no sentence for. */
export function installError(e: unknown): string {
  const [, code, detail] = /^([a-z_]+): ([^]*)$/.exec(String(e)) ?? [];
  switch (code) {
    case "no_permission":
      return t("installNoPermission");
    case "folder_gone":
      return t("installFolderGone");
    case "in_use":
      return t("installInUse");
    case "app_incomplete":
      return t("installAppIncomplete");
    default:
      return t("installFailed", { reason: detail ?? String(e) });
  }
}

/** The version of a REAPER that is too old for the extension, known before
 *  anything is installed into it. */
export function tooOldReaper(status: ReaperStatus): string | undefined {
  const version = status.reaperVersion;
  if (!version) return undefined;
  const key = reaperVersionKey(version);
  return key >= 0 && key < reaperVersionKey(MIN_REAPER) ? version : undefined;
}

let cachedPath: string | null = null;

// Loads the persisted override into the cache. Call once before the first
// refreshStatus, and again whenever the backend reports a change.
export async function loadReaperPath(): Promise<void> {
  try {
    cachedPath = (await invoke<string | null>("get_reaper_path")) ?? null;
  } catch {
    cachedPath = null;
  }
}

export function getReaperPath(): string | null {
  return cachedPath;
}

// A folder change or a removal in another window (the macOS Settings window).
listen("reaper-config-changed", () => {
  loadReaperPath().then(refreshStatus);
}).catch(() => {});

export async function setReaperPath(path: string | null): Promise<void> {
  // Mirror only what the backend actually stored: a failed write must not
  // leave the UI believing in a custom folder the backend never adopted.
  // Callers surface the error.
  await invoke("set_reaper_path", { path });
  cachedPath = path;
}

// undefined = not checked yet; null = backend unavailable (plain-browser dev),
// which skips onboarding rather than blocking the app.
let status: ReaperStatus | null | undefined;
const listeners = new Set<() => void>();

function emit() {
  for (const l of listeners) l();
}

export async function refreshStatus(): Promise<ReaperStatus | null> {
  try {
    status = await invoke<ReaperStatus>("reaper_status");
  } catch {
    status = null;
  }
  emit();
  return status;
}

/** Copy the bundled extension into UserPlugins. Callers refresh the shared
 *  status themselves. */
export async function installExtension(): Promise<ReaperStatus> {
  return invoke<ReaperStatus>("install_extension");
}

/** Delete the installed extension (and any displaced copies), and turn
 *  auto-install off so the next launch doesn't quietly put it back. */
export async function removeExtension(): Promise<ReaperStatus> {
  return invoke<ReaperStatus>("remove_extension");
}

export function getReaperStatus(): ReaperStatus | null | undefined {
  return status;
}

export function useReaperStatus(): ReaperStatus | null | undefined {
  return useSyncExternalStore(
    (cb) => {
      listeners.add(cb);
      return () => listeners.delete(cb);
    },
    () => status,
  );
}

/** Whether the REAPER running as `pid` still runs an older copy of the
 *  extension than the one installed (it was replaced after REAPER started;
 *  REAPER loads plugins only at startup). A REAPER started after an install
 *  already runs the new copy, so it is never asked to restart. Rechecked
 *  whenever the app installs. `undefined` until the backend has answered. */
const STALE_RECHECK_MS = 1500;

export function useExtensionStale(pid: number | undefined): boolean | undefined {
  const [stale, setStale] = useState<boolean | undefined>(undefined);
  const [installs, setInstalls] = useState(0);
  useEffect(() => {
    const un = listen("extension-installed", () => setInstalls((n) => n + 1));
    return () => {
      un.then((f) => f());
    };
  }, []);
  useEffect(() => {
    if (pid == null) {
      setStale(false);
      return;
    }
    setStale(undefined);
    let live = true;
    let timer: ReturnType<typeof setTimeout> | undefined;
    // Asked again while the answer is yes: once that REAPER has quit (or was
    // killed) the backend finds no such process and says no, so the restart
    // hint goes away even before the control socket notices it closed.
    const check = () => {
      invoke<boolean>("extension_stale", { pid })
        .then((v) => {
          if (!live) return;
          setStale(v);
          if (v) timer = setTimeout(check, STALE_RECHECK_MS);
        })
        .catch(() => live && setStale(false));
    };
    check();
    return () => {
      live = false;
      clearTimeout(timer);
    };
  }, [pid, installs]);
  return stale;
}
