import { Minus, Settings, X } from "lucide-react";
import { invoke } from "@tauri-apps/api/core";
import { getCurrentWindow } from "@tauri-apps/api/window";
import type { MouseEvent as ReactMouseEvent } from "react";
import { Lockup, RMark } from "@/components/RMark";
import { UpdateIndicator } from "@/components/UpdateIndicator";
import { Hint } from "@/components/Hint";
import { useConnections, setActivePort } from "@/lib/connection";
import { opens } from "@/lib/focus";
import { t } from "@/lib/i18n";
import { ownTitleBar } from "@/lib/platform";
import { radioKeys, radioTab } from "@/lib/radioKeys";
import { cn, focusRing, focusRingInset } from "@/lib/utils";

// Title bar: a 44px draggable strip at the top of the window on every
// platform.
//
// On macOS the native traffic lights sit over its left end (titleBarStyle
// Overlay), the mark + wordmark sit centred, and the right end carries the
// REAPER instance tabs (when several run). Settings lives in the application
// menu. Name and colour are edited in the Lobby and in Settings.
//
// On Windows and Linux the window is undecorated (tauri.windows.conf.json,
// tauri.linux.conf.json), so this strip IS the title bar: app name at the left, instance tabs, the Settings gear,
// and our own minimize / close buttons at the right, the layout Windows
// Terminal, Spotify and the Windows Settings app use. There is no maximize:
// the window is a narrow companion beside REAPER, capped in width (same
// files), and every row is laid out for that.
export function TitleBar({ onOpenSettings }: { onOpenSettings: () => void }) {
  const { instances, activePort } = useConnections();

  const tabs = instances.length > 1 && (
    // Use a radio group so assistive technology can identify the active REAPER.
    // Include the port to distinguish instances with the same project name.
    <nav
      role="radiogroup"
      aria-label={t("reaperInstances")}
      onKeyDown={radioKeys}
      className="flex min-w-0 items-center gap-1"
    >
      {instances.map((inst) => {
        const label = inst.state?.project || `REAPER :${inst.port}`;
        const active = inst.port === activePort;
        return (
          <Hint key={inst.port} label={`${label} (:${inst.port})`}>
            <button
              type="button"
              role="radio"
              aria-checked={active}
              tabIndex={radioTab(active)}
              onClick={() => setActivePort(inst.port)}
              className={cn(
                "max-w-28 truncate rounded-md px-2 py-1 text-[11px] transition-colors",
                active
                  ? "bg-foreground/[0.14] text-foreground"
                  : "text-muted-foreground hover:text-foreground",
                focusRing,
              )}
            >
              {label}
            </button>
          </Hint>
        );
      })}
    </nav>
  );

  if (ownTitleBar) {
    return (
      <header
        onMouseDown={dragOrResetWindow}
        onContextMenu={(e) => {
          // Right-clicking the bar itself opens the window's system menu, as on
          // a native title bar; its buttons keep no menu.
          e.preventDefault();
          if (e.target instanceof Element && e.target.closest("button")) return;
          invoke("show_system_menu").catch(() => {});
        }}
        className="relative flex h-11 shrink-0 select-none items-center bg-background/80 pl-3"
      >
        {/* Several REAPER instances need the room of the word. If that isn't
            enough, their names get shorter: the window's buttons stay in reach. */}
        {tabs ? (
          <RMark height={18} className="pointer-events-none shrink-0 text-muted-foreground" />
        ) : (
          <Wordmark />
        )}
        <UpdateIndicator className="ml-2.5" />
        <div className="ml-auto flex h-full min-w-0 items-center gap-1 pl-2.5">
          {tabs}
          <Hint label={t("settings")}>
            <button
              type="button"
              onClick={onOpenSettings}
              {...opens("settings")}
              aria-label={t("settings")}
              className={cn(
                "mr-1 shrink-0 rounded-md p-1.5 text-muted-foreground transition-colors hover:bg-secondary hover:text-foreground",
                focusRing,
              )}
            >
              <Settings className="size-4" aria-hidden="true" />
            </button>
          </Hint>
          <WindowControls />
        </div>
      </header>
    );
  }

  return (
    <header
      data-tauri-drag-region
      className="relative flex h-11 shrink-0 items-center bg-background/80 pl-[76px] pr-2.5"
    >
      {/* Centred in the window. Several REAPER instances need the room, so
          their tabs take its place. */}
      {!tabs && (
        <div className="pointer-events-none absolute inset-0 grid place-items-center">
          {/* The update ring/chip hangs off the wordmark's right edge, so the
              wordmark itself never moves off centre. */}
          <div className="relative">
            <Wordmark />
            <UpdateIndicator className="pointer-events-auto absolute top-1/2 left-full ml-2.5 -translate-y-1/2" />
          </div>
        </div>
      )}
      {tabs && (
        <div className="ml-auto flex min-w-0 items-center gap-2">
          <UpdateIndicator />
          {tabs}
        </div>
      )}
    </header>
  );
}

// The window's size as configured in tauri.windows.conf.json / tauri.linux.conf.json.
const DEFAULT_WIDTH = 420;
const DEFAULT_HEIGHT = 660;

// Drag handling of the undecorated title bar, by hand instead of
// `data-tauri-drag-region`: that script maximizes on a double-click, and this
// window can't be maximized. A double-click here puts the window back to its
// default size instead (position kept). Like the attribute, only a press on
// the bar itself counts, so the buttons inside keep working.
function dragOrResetWindow(e: ReactMouseEvent<HTMLElement>) {
  if (e.button !== 0 || e.target !== e.currentTarget) return;
  e.preventDefault();
  try {
    if (e.detail === 2) {
      // Eased by the backend, the way Windows animates its own size changes.
      invoke("reset_window_size", { width: DEFAULT_WIDTH, height: DEFAULT_HEIGHT }).catch(() => {});
    } else {
      getCurrentWindow().startDragging().catch(() => {});
    }
  } catch {
    // Not running inside Tauri.
  }
}

function Wordmark() {
  return <Lockup height={18} className="pointer-events-none select-none text-muted-foreground" />;
}

// Caption buttons of the undecorated window. Full-height, 46px wide, square (no rounding) like
// the native ones; close turns Windows' signature red on hover. Every window
// call is wrapped so the plain-browser dev harness (no Tauri) stays usable.
function WindowControls() {
  const call = (fn: (w: ReturnType<typeof getCurrentWindow>) => Promise<void>) => () => {
    try {
      fn(getCurrentWindow()).catch(() => {});
    } catch {
      // Not running inside Tauri.
    }
  };

  const base = cn(
    "flex h-full w-[46px] items-center justify-center text-foreground/80 transition-colors",
    focusRingInset,
  );
  return (
    <div className="flex h-full shrink-0 items-stretch">
      <Hint label={t("minimizeWindow")}>
        <button
          type="button"
          onClick={call((w) => w.minimize())}
          aria-label={t("minimizeWindow")}
          className={cn(base, "hover:bg-secondary hover:text-foreground")}
        >
          <Minus className="size-4" aria-hidden="true" />
        </button>
      </Hint>
      <Hint label={t("closeWindow")}>
        <button
          type="button"
          onClick={call((w) => w.close())}
          aria-label={t("closeWindow")}
          className={cn(base, "hover:bg-[#c42b1c] hover:text-white")}
        >
          <X className="size-4" aria-hidden="true" />
        </button>
      </Hint>
    </div>
  );
}
