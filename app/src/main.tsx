import { MotionConfig } from "motion/react";
import React from "react";
import ReactDOM from "react-dom/client";
import "./index.css";
import { initLanguage } from "./lib/i18n";
import { ErrorBoundary } from "./components/ErrorBoundary";
import { HintProvider } from "./components/Hint";
import { isLinux } from "./lib/platform";
import { PROTO } from "./lib/version";

// Three entry points share this bundle. The floating presence HUD is opened as
// a separate Tauri window pointed at `index.html?overlay=1&port=<n>`, the macOS
// Settings window at `index.html?settings=1`; every other window is the main
// app. We branch with dynamic imports so the overlay window never pulls in
// App.tsx's module-level scanning side effects (and vice versa).
const params = new URLSearchParams(window.location.search);

// Hidden tabs may pause requestAnimationFrame and block Motion transitions.
// In development, ?raf=shim uses timers so automated previews can finish.
if (import.meta.env.DEV && params.get("raf") === "shim") {
  window.requestAnimationFrame = (cb) =>
    window.setTimeout(() => cb(performance.now()), 16) as unknown as number;
  window.cancelAnimationFrame = (id) => clearTimeout(id);
}

// Mock enough of Tauri to walk through the first-run setup in a plain browser,
// without REAPER: installing, quitting ("Show REAPER") and opening it change the
// mocked machine as they would the real one, and once opened it answers. `step` =
// locate | restart | open | wait starts further on, `ts=on` has Tailscale running.
// What can be wrong: `ini=none` (not REAPER's folder), `reaper=7.08` (its version),
// `portable=1` (a portable one runs), `error=<code>` (why installing fails),
// `fw=allowed` | `fw=blocked` (the Windows firewall, with a Windows user agent).
if (import.meta.env.DEV && params.get("mock") === "onboarding") {
  const step = params.get("step");
  let installed = step === "restart" || step === "open" || step === "wait";
  let running = step !== "open";
  let stale = step !== "wait"; // the running REAPER started before the install
  let answersAt = Infinity;
  const listeners = new Map<string, number[]>();
  const callbacks = new Map<number, (e: unknown) => void>();
  const emit = (event: string) =>
    listeners.get(event)?.forEach((id) => callbacks.get(id)?.({ event, id, payload: null }));
  let folder: string | null = params.get("folder");
  const status = () => ({
    reaperFound: step !== "locate",
    isReaperDir: params.get("ini") !== "none",
    resourcePath: folder ?? "/Users/you/Library/Application Support/REAPER",
    userPlugins: `${folder ?? "/Users/you/Library/Application Support/REAPER"}/UserPlugins`,
    installed,
    upToDate: installed,
    preinstalled: null,
    reaperVersion: params.get("reaper") ?? "7.74",
  });
  let cbId = 0;
  const w = window as unknown as Record<string, unknown>;
  w.__TAURI_EVENT_PLUGIN_INTERNALS__ = { unregisterListener: () => {} };
  w.__TAURI_INTERNALS__ = {
    transformCallback: (cb: (e: unknown) => void) => {
      callbacks.set(++cbId, cb);
      return cbId;
    },
    unregisterCallback: (id: number) => callbacks.delete(id),
    convertFileSrc: (p: string) => p,
    invoke: async (cmd: string, args?: { event: string; handler: number; path?: string | null }) => {
      switch (cmd) {
        case "plugin:event|listen":
          listeners.set(args!.event, [...(listeners.get(args!.event) ?? []), args!.handler]);
          return args!.handler;
        case "reaper_status":
          return status();
        case "install_extension":
          if (params.get("error")) throw `${params.get("error")}: Permission denied (os error 13)`;
          installed = true;
          emit("extension-installed");
          return status();
        case "reaper_pid":
          return running ? 4711 : null;
        case "extension_stale":
          return installed && stale;
        case "focus_reaper":
          setTimeout(() => (running = false), 600);
          return true;
        case "launch_reaper":
          running = true;
          stale = false;
          answersAt = Date.now() + 2500;
          return undefined;
        case "joined_projects":
        case "linked_projects":
          return [];
        case "portable_reaper":
          return params.get("portable") ? "/Volumes/Work/Audio/REAPER portable" : null;
        case "get_reaper_path":
          return folder;
        case "set_reaper_path":
          folder = args?.path ?? null;
          return undefined;
        case "plugin:dialog|open":
          return "/Volumes/Work/REAPER";
        case "get_language":
          return params.get("lang") ?? "system";
        case "firewall_allowed":
          return params.get("fw") === "allowed";
        case "firewall_block":
          return params.get("fw") === "blocked" ? "C:\\Program Files\\REAPER (x64)\\reaper.exe" : null;
        case "tailscale_active":
          return params.get("ts") === "on";
        case "open_settings":
          emit("menu:settings"); // in this window, as on Windows and Linux
          return undefined;
        default:
          return undefined; // Setters are no-ops in the mock.
      }
    },
  };
  const answer = () => {
    const socket = { readyState: WebSocket.OPEN, send() {}, close() {} } as unknown as WebSocket;
    const say = (frame: object) =>
      socket.onmessage?.(new MessageEvent("message", { data: JSON.stringify(frame) }));
    setTimeout(() => {
      socket.onopen?.(new Event("open"));
      say({ type: "hello", pid: 4711, proto: PROTO });
      say({ type: "state", mode: "browsing", state: "browsing", project: "Nightfall" });
    });
    return socket;
  };
  window.WebSocket = new Proxy(WebSocket, {
    construct: (Real, [url]) =>
      Date.now() >= answersAt && String(url).endsWith(":47415") ? answer() : new Real(url),
  });
}
// Mock a fully installed setup for browser previews of the in-session screens
// (with a fake control server on a ctl port). `plugins` = comma-separated
// display names the fake `installed_plugins` scan reports.
if (import.meta.env.DEV && params.get("mock") === "tauri") {
  let cbId = 0;
  const plugins = (params.get("plugins") ?? "").split(",").filter(Boolean);
  // deno-lint-ignore no-explicit-any
  // Window metadata lets @tauri-apps/api/window resolve getCurrentWindow(), so
  // the overlay HUD (?overlay=1) previews too; its size/move calls are no-ops.
  const label = params.get("overlay") === "1" ? "overlay" : "main";
  (window as unknown as { __TAURI_INTERNALS__: any }).__TAURI_INTERNALS__ = {
    metadata: {
      currentWindow: { label },
      currentWebview: { label, windowLabel: label },
      windows: [{ label }],
      webviews: [{ label, windowLabel: label }],
    },
    transformCallback: () => ++cbId,
    unregisterCallback: () => {},
    convertFileSrc: (p: string) => p,
    invoke: async (cmd: string) => {
      switch (cmd) {
        case "reaper_status":
          return {
            reaperFound: true,
            isReaperDir: true,
            resourcePath: "/Users/you/Library/Application Support/REAPER",
            userPlugins: "/Users/you/Library/Application Support/REAPER/UserPlugins",
            installed: true,
            upToDate: true,
            preinstalled: null,
          };
        case "installed_plugins":
          return plugins;
        case "get_reaper_path":
          return null;
        case "get_language":
          return params.get("lang") ?? "system";
        case "get_overlay_settings":
          return 3; // roster + tint on, like a fresh install
        case "firewall_allowed":
          return params.get("fw") === "allowed"; // ?fw=allowed hides the firewall notice
        case "update_state": {
          // ?update=downloading|ready|current|failed previews the update
          // indicator (&failed=check|download|install says what failed).
          const phase = params.get("update");
          if (!phase) return undefined;
          return { phase, failed: params.get("failed"), version: "0.2.0", progress: 0.43, can_restart: true };
        }
        case "get_update_auto":
          return true;
        default:
          return undefined;
      }
    },
  };
}
// No webview context menu (Reload / Inspect Element) in any window. Text fields
// keep theirs, for copy and paste, and so does text that has been selected.
window.addEventListener("contextmenu", (e) => {
  if (e.target instanceof Element) {
    if (e.target.closest("input, textarea")) return;
    if (e.target.closest(".select-text") && window.getSelection()?.toString()) return;
  }
  e.preventDefault();
});

// Every window, the HUD included: Linux gets the bundled Inter (index.css).
if (isLinux) document.documentElement.classList.add("linux");

// Inter's @font-face rules (variable weight, one file per script) are loaded on
// Linux only. The first render waits for the Latin face, so the window never
// paints in the fallback font; the timeout keeps a missing font from holding
// the window back.
const fontReady: Promise<unknown> = isLinux
  ? import("@fontsource-variable/inter")
      .then(() =>
        Promise.race([
          document.fonts.load('1em "Inter Variable"'),
          new Promise((done) => setTimeout(done, 1500)),
        ]),
      )
      .catch(() => {})
  : Promise.resolve();

const root = ReactDOM.createRoot(document.getElementById("root") as HTMLElement);

// Both windows render localized strings; sync the language preference with the
// backend before (and while) either tree is mounted.
initLanguage();

if (params.get("overlay") === "1") {
  document.documentElement.classList.add("overlay-window");
  const port = Number(params.get("port")) || null;
  Promise.all([import("./overlay/Overlay"), fontReady]).then(([{ Overlay }]) => {
    root.render(
      <React.StrictMode>
        {/* Honor the OS "reduce motion" setting for every Motion animation. */}
        <MotionConfig reducedMotion="user">
          <ErrorBoundary where="overlay">
            <Overlay port={port} />
          </ErrorBoundary>
        </MotionConfig>
      </React.StrictMode>,
    );
  });
} else if (params.get("settings") === "1") {
  // The macOS Settings window (Cmd+,); Windows shows Settings in the main window.
  import("./settings/SettingsWindow").then(({ SettingsWindow }) => {
    root.render(
      <React.StrictMode>
        <MotionConfig reducedMotion="user">
          <ErrorBoundary where="settings">
            <HintProvider>
              <SettingsWindow />
            </HintProvider>
          </ErrorBoundary>
        </MotionConfig>
      </React.StrictMode>,
    );
  });
} else {
  // Linux window managers don't round an undecorated window (Windows 11's DWM
  // does), so the transparent main window draws its own rounded frame.
  if (isLinux) document.documentElement.classList.add("rounded-window");
  Promise.all([import("./App"), fontReady]).then(([{ default: App }]) => {
    root.render(
      <React.StrictMode>
        <MotionConfig reducedMotion="user">
          <ErrorBoundary>
            <HintProvider>
              <App />
            </HintProvider>
          </ErrorBoundary>
        </MotionConfig>
      </React.StrictMode>,
    );
  });
}
