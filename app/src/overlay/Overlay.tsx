// Frameless presence HUD for peer names, colors, and focused tracks. Session
// controls remain in the main app window.
//
// Expanded shows the full roster. Collapsed shows the avatar stack.
//
// The OS window is sized to hug the card exactly (see the ResizeObserver
// below) so its transparent area never swallows clicks meant for REAPER.

import {
  useEffect,
  useId,
  useLayoutEffect,
  useRef,
  useState,
  type ChangeEvent,
  type KeyboardEvent as ReactKeyboardEvent,
  type MouseEvent as ReactMouseEvent,
  type ReactNode,
} from "react";
import { AnimatePresence, motion, useAnimate } from "motion/react";
import { BookmarkPlus, ChevronUp, Eye, Flag, MessageCircle, MessageSquareText, StickyNote, X } from "lucide-react";
import { invoke } from "@tauri-apps/api/core";
import { emitTo } from "@tauri-apps/api/event";
import { currentMonitor, getCurrentWindow, LogicalSize } from "@tauri-apps/api/window";
import { Hint, HintProvider, ROSTER_DELAY } from "@/components/Hint";
import { HostCrown } from "@/components/HostCrown";
import { PeerAvatar } from "@/components/PeerAvatar";
import { DrawnCheck, SwapIcon } from "@/components/Swap";
import { TrackLabel } from "@/components/TrackLabel";
import { author, chatShown, messageTooLong, newest, unreadMessages } from "@/lib/chat";
import { useChatDraft } from "@/lib/drafts";
import { formatPercent } from "@/lib/format";
import type { HudRow } from "@/lib/hudRows";
import { t, useLang } from "@/lib/i18n";
import { takeLockExplain } from "@/lib/lockExplain";
import { localizeLogEntry, newEntries, reconnectingText } from "@/lib/log";
import { displayName, nameNumber, type ExtState, type LogEntry, type Peer, type PingEntry } from "@/lib/types";
import { lastSessionAfter } from "@/lib/lastSession";
import { notesWritable } from "@/lib/notes";
import { takeHudMessage } from "@/lib/overlay";
import { copyDirName } from "@/lib/savedCopies";
import { useOverlaySettings } from "@/lib/overlaySettings";
import { cn } from "@/lib/utils";
import { useHudRows } from "./useHudRows";
import { useOverlayState } from "./useOverlayState";

const WIDTH = 232;
/// Maximum HUD height relative to its current monitor. Only the roster gives way
/// and scrolls once it reaches this limit.
const MAX_HEIGHT_FRACTION = 0.5;
/// Floor for the clamp, so a tiny/odd monitor report can't collapse the HUD.
const MIN_MAX_HEIGHT = 160;
/** Two people and a bit stay in sight, whatever else is open. */
const MIN_ROSTER = 76;
/** What the log says that belongs where the eyes are while working in REAPER; the
 *  main window toasts most of it too, but is usually behind REAPER. */
const NOTICES = ["loading_readonly", "follow_ended", "notes_full"];
/** A ping note is a few words; the extension caps the name at 200 bytes. */
const PING_NOTE_MAX = 60;
const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;

// One person per row: face, name (plus "you" and the host's crown), and at
// most one thing on the right: that they follow you, or else their track. Under
// the pointer that gives way to an eye that follows them. A peer whose REAPER
// stopped responding has a dimmed face; the tooltip says why.
function PeerRow({
  peer,
  number,
  onReveal,
  onFollow,
  followsYou = false,
}: {
  peer: Peer;
  /** Set when someone else in the session has the same name ("Ben 2"). */
  number?: number | null;
  onReveal?: (peer: Peer) => void;
  /** Left out for the person you already follow. */
  onFollow?: (peer: Peer) => void;
  /** This peer's transport mirrors yours. */
  followsYou?: boolean;
}) {
  // Other peers can be revealed when they are on a track.
  const clickable = !!onReveal && !peer.is_self && peer.track != null && peer.track > 0;
  const followable = !!onFollow && !peer.is_self;
  // Flash the row to acknowledge the change happening in REAPER.
  const [flashScope, animateFlash] = useAnimate();
  const flash = () => {
    if (!flashScope.current) return;
    const tint = /^#[0-9a-fA-F]{6}$/.test(peer.color)
      ? [`${peer.color}4d`, `${peer.color}00`]
      : ["rgba(255,255,255,0.14)", "rgba(255,255,255,0)"];
    animateFlash(
      flashScope.current,
      { backgroundColor: tint },
      { duration: 0.5, ease: "easeOut" },
    );
  };
  const activate = () => {
    onReveal!(peer);
    flash();
  };
  const frozen = !!peer.frozen && !peer.is_self;
  const followLabel = t("followPerson", { name: displayName(peer) });
  return (
    <motion.div
      layout
      initial={{ opacity: 0, x: -8 }}
      animate={{ opacity: 1, x: 0 }}
      exit={{ opacity: 0, x: 8 }}
      transition={{ type: "spring", stiffness: 350, damping: 28 }}
      onClick={clickable ? activate : undefined}
      onKeyDown={
        clickable
          ? (e) => {
              if (e.key === "Enter" || e.key === " ") {
                e.preventDefault();
                activate();
              }
            }
          : undefined
      }
      role={clickable ? "button" : undefined}
      tabIndex={clickable ? 0 : undefined}
      className={cn(
        "group/row relative flex items-center gap-2 rounded-md px-1.5 py-1",
        clickable && "cursor-pointer transition-colors hover:bg-white/5",
      )}
    >
      {!peer.is_self && (
        <span
          ref={flashScope}
          aria-hidden
          className="pointer-events-none absolute inset-0 rounded-md"
        />
      )}
      {/* Not on the whole row: the eye has a tooltip of its own. At its right end,
          so the next name below stays readable. */}
      <Hint
        label={
          frozen
            ? t("reaperNotResponding")
            : clickable
              ? t("revealPeerTrack", { name: displayName(peer) })
              : displayName(peer)
        }
        overflowOnly={!frozen && !clickable}
        align="end"
      >
        <span className="flex min-w-0 flex-1 items-center gap-2">
          <PeerAvatar peer={peer} size="xs" className={cn("transition-opacity", frozen && "opacity-45")} />
          <span className="flex min-w-0 flex-1 items-baseline gap-1.5">
            <span className={cn("truncate text-[12px] font-medium", frozen && "text-muted-foreground")}>
              {displayName(peer)}
            </span>
            {number != null && (
              <span className="shrink-0 text-[12px] font-medium text-muted-foreground tabular-nums">
                {number}
              </span>
            )}
            {peer.is_self && (
              <span className="shrink-0 text-[11px] text-muted-foreground">{t("youBadge")}</span>
            )}
            {peer.is_owner && <HostCrown />}
            {frozen && <span className="sr-only">{t("reaperNotRespondingPeer")}</span>}
          </span>
        </span>
      </Hint>
      {/* min-w-5: on a row with nothing to its right the eye must not cover the name. */}
      <span className={cn("relative flex shrink-0 items-center justify-end", followable && "min-w-5")}>
        <span
          className={cn(
            "flex transition-opacity duration-150",
            followable &&
              "group-hover/row:opacity-0 group-has-[button:focus-visible]/row:opacity-0",
          )}
        >
          {followsYou ? (
            <span className="text-[11px] text-found">{t("followsYou")}</span>
          ) : (
            <TrackLabel track={peer.track} name={peer.track_name} className="max-w-[92px] shrink-0 text-[11px]" />
          )}
        </span>
        {/* Without a pointer that hovers the eye stays hidden, so it takes no taps either. */}
        {followable && (
          <Hint label={followLabel}>
            <button
              type="button"
              onClick={(e) => {
                e.stopPropagation();
                onFollow!(peer);
                flash();
              }}
              onKeyDown={(e) => e.stopPropagation()}
              aria-label={followLabel}
              className="pointer-events-none absolute top-1/2 -right-1 grid size-6 -translate-y-1/2 cursor-pointer place-items-center rounded-md text-foreground/80 opacity-0 transition-[opacity,background-color] duration-150 outline-none group-hover/row:pointer-events-auto group-hover/row:opacity-100 hover:bg-white/10 focus-visible:opacity-100 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
            >
              <Eye className="size-3.5" aria-hidden="true" />
            </button>
          </Hint>
        )}
      </span>
    </motion.div>
  );
}

const STACK_MAX = 4;

/// How long the Ping button shows its check.
const PINGED_MS = 1500;

/// How many messages stand below the open chat field.
const HISTORY = 3;

/** One ping: who sent it, what, and where. The row jumps there; the button
 *  keeps it as a normal (synced) marker. */
function PingRow({
  ping,
  kept,
  sender,
  canKeep,
  onJump,
  onKeep,
}: {
  ping: PingEntry;
  kept?: boolean;
  sender: Peer;
  canKeep: boolean;
  onJump: () => void;
  onKeep: () => void;
}) {
  return (
    <div className="flex items-center gap-1 px-1.5 py-1">
      <Hint label={t("pingJump", { name: displayName(sender) })}>
        <button
          type="button"
          onClick={onJump}
          className="flex min-w-0 flex-1 items-center gap-2 rounded-md px-1 py-0.5 text-left transition-colors outline-none hover:bg-white/5 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
        >
          <PeerAvatar peer={sender} size="xs" />
          <Hint label={ping.name} overflowOnly>
            <span className="min-w-0 flex-1 truncate text-[12px] font-medium">{ping.name}</span>
          </Hint>
          {ping.label && (
            <span className="shrink-0 text-[11px] tabular-nums text-muted-foreground">
              {ping.label}
            </span>
          )}
        </button>
      </Hint>
      {canKeep && (
        <Hint label={kept ? t("pingKept") : t("pingKeep")}>
          <button
            type="button"
            onClick={onKeep}
            disabled={kept}
            aria-label={kept ? t("pingKept") : t("pingKeep")}
            className="grid size-6 shrink-0 place-items-center rounded-md text-muted-foreground transition-colors outline-none hover:bg-white/5 hover:text-foreground focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring disabled:text-found disabled:hover:bg-transparent"
          >
            <SwapIcon value={kept ? "check" : "keep"} from={kept ? 0.85 : 0.25} className="size-3.5">
              {kept ? (
                <DrawnCheck className="size-3.5" />
              ) : (
                <BookmarkPlus className="size-3.5" aria-hidden="true" />
              )}
            </SwapIcon>
          </button>
        </Hint>
      )}
    </div>
  );
}

/** A message, or a note with its place: two lines of it, and under the pointer up
 *  to six before it scrolls. */
function TextRow({
  peer,
  text,
  label,
  dimmed,
  onClick,
}: {
  peer: Peer;
  text: string;
  label?: string;
  dimmed?: boolean;
  onClick?: () => void;
}) {
  const row = (
    <>
      <PeerAvatar peer={peer} size="xs" />
      <span
        className={cn(
          "scroll-slim mt-0.5 line-clamp-2 min-w-0 flex-1 text-[12px] leading-4 break-words whitespace-pre-wrap group-hover/text:block group-hover/text:max-h-24 group-hover/text:overflow-y-auto",
          dimmed && "opacity-60",
        )}
      >
        {text}
      </span>
      {label && (
        <span className="shrink-0 pt-[3px] text-[11px] tabular-nums text-muted-foreground">{label}</span>
      )}
    </>
  );
  const className = "group/text flex w-full items-start gap-2 rounded-md px-1 py-[5px] text-left";
  if (!onClick) return <div className={className}>{row}</div>;
  return (
    <button
      type="button"
      onClick={onClick}
      className={cn(
        className,
        "transition-colors outline-none hover:bg-white/5 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring",
      )}
    >
      {row}
    </button>
  );
}

/** One of the icons next to Ping. */
function FooterIcon({
  label,
  onClick,
  disabled,
  checked = false,
  dot,
  children,
}: {
  label: string;
  onClick: () => void;
  disabled?: boolean;
  /** The host has what was sent. */
  checked?: boolean;
  /** Someone's colour: they wrote something that hasn't been read. */
  dot?: string;
  children: ReactNode;
}) {
  return (
    <Hint label={label}>
      <button
        type="button"
        onClick={onClick}
        disabled={disabled}
        aria-label={label}
        className="relative grid size-7 shrink-0 place-items-center rounded-md text-foreground/65 transition-colors outline-none hover:bg-white/5 hover:text-foreground focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring disabled:opacity-40 [&_svg]:size-3.5"
      >
        <SwapIcon value={checked ? "check" : "icon"} from={checked ? 0.85 : 0.25} className="size-3.5">
          {checked ? <DrawnCheck className="text-found" /> : children}
        </SwapIcon>
        {dot && (
          <span
            aria-hidden="true"
            className="absolute top-1 right-1 size-1.5 rounded-full"
            style={{ backgroundColor: dot }}
          />
        )}
      </button>
    </Hint>
  );
}

/** Ping, or what stands in its place: the button that takes the room there is. */
function FooterButton({
  icon,
  checked,
  hint,
  onClick,
  children,
}: {
  icon: ReactNode;
  checked: boolean;
  hint?: string;
  onClick: () => void;
  children: ReactNode;
}) {
  return (
    <Hint label={hint}>
      <button
        type="button"
        onClick={onClick}
        className="flex h-7 min-w-0 flex-1 items-center justify-center gap-1.5 rounded-md text-[11.5px] font-medium text-foreground/65 transition-colors outline-none hover:bg-white/5 hover:text-foreground focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring [&_svg]:size-3.5"
      >
        <SwapIcon value={checked ? "check" : "icon"} from={checked ? 0.85 : 0.25} className="size-3.5">
          {checked ? <DrawnCheck className="text-found" /> : icon}
        </SwapIcon>
        {children}
      </button>
    </Hint>
  );
}

/** A text field in the footer's place. Enter sends, Esc closes it. */
function FooterField({
  icon,
  label,
  placeholder,
  value,
  lines = false,
  error,
  maxLength,
  onChange,
  onEnter,
  onEscape,
  onSpace,
  onBlur,
}: {
  icon: ReactNode;
  label: string;
  placeholder: string;
  value: string;
  /** A text of several lines: Shift+Enter begins another one. */
  lines?: boolean;
  error?: string;
  maxLength?: number;
  onChange: (text: string) => void;
  onEnter: () => void;
  onEscape: () => void;
  /** The space bar in an empty field. */
  onSpace?: () => void;
  onBlur: () => void;
}) {
  const errorId = useId();
  const area = useRef<HTMLTextAreaElement>(null);
  useLayoutEffect(() => {
    const el = area.current;
    if (!el) return;
    el.style.height = "auto";
    el.style.height = `${el.scrollHeight}px`;
  }, [value]);
  // A draft from the app opens with the caret where it goes on.
  useEffect(() => {
    const el = area.current;
    el?.setSelectionRange(el.value.length, el.value.length);
    if (el) el.scrollTop = el.scrollHeight;
  }, []);
  const shared = {
    autoFocus: true,
    value,
    maxLength,
    onChange: (e: ChangeEvent<HTMLInputElement | HTMLTextAreaElement>) => onChange(e.target.value),
    onKeyDown: (e: ReactKeyboardEvent) => {
      // What an input method is composing with is not for us.
      if (e.nativeEvent.isComposing || e.keyCode === 229) return;
      const act =
        e.key === "Enter" && !(lines && e.shiftKey)
          ? onEnter
          : e.key === "Escape"
            ? onEscape
            : e.key === " " && !value
              ? onSpace
              : undefined;
      if (!act) return;
      e.preventDefault();
      act();
    },
    onBlur,
    placeholder,
    "aria-label": label,
    "aria-invalid": !!error,
    "aria-describedby": error ? errorId : undefined,
  };
  const look = "min-w-0 flex-1 bg-transparent px-1 text-[11.5px] outline-none placeholder:text-muted-foreground";
  return (
    <>
      <div className="flex min-h-7 items-start gap-1 pl-1">
        <span className="grid h-7 shrink-0 place-items-center text-foreground/65 [&_svg]:size-3.5">{icon}</span>
        {lines ? (
          <textarea
            ref={area}
            rows={1}
            {...shared}
            className={cn(look, "scroll-slim max-h-[76px] resize-none py-1.5 leading-4")}
          />
        ) : (
          <input {...shared} className={cn(look, "h-7")} />
        )}
      </div>
      {error && (
        <p id={errorId} role="alert" className="px-1 pb-1 text-[11px] text-red-400">
          {error}
        </p>
      )}
    </>
  );
}

/** Media on its way while the project is open: a word, the percentage once the
 *  sizes are known, and a bar. The row goes once the files are here. */
function LoadingStrip({ pct, text }: { pct: number | null; text: string }) {
  const shown = pct == null ? null : Math.floor(pct);
  return (
    <div className="flex flex-col gap-1.5 border-t border-white/10 px-2.5 pt-[7px] pb-[9px]">
      <div className="flex items-baseline justify-between gap-2">
        <span className="text-[11px] font-medium">{text}</span>
        {pct != null && (
          <span className="text-[11px] tabular-nums text-muted-foreground">{formatPercent(pct / 100)}</span>
        )}
      </div>
      <div
        className="h-[3px] overflow-hidden rounded-full bg-secondary"
        role="progressbar"
        aria-label={text}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuenow={shown ?? undefined}
      >
        <motion.div
          className="h-full rounded-full bg-found"
          initial={false}
          animate={{ width: `${shown ?? 0}%` }}
          transition={{ type: "spring", stiffness: 120, damping: 26 }}
        />
      </div>
    </div>
  );
}

/** Overlapping identity avatars, shown only when collapsed. One letter each,
 *  ringed in the card's colour, so no letter is ever cut by the next face. */
function AvatarStack({ peers }: { peers: Peer[] }) {
  const extra = peers.length - STACK_MAX;
  return (
    <div className="flex items-center">
      {peers.slice(0, STACK_MAX).map((p, i) => (
        <motion.div
          key={p.id}
          layout
          style={{ marginLeft: i === 0 ? 0 : -5, zIndex: peers.length - i }}
        >
          <PeerAvatar peer={p} size="xs" className="ring-2 ring-background" />
        </motion.div>
      ))}
      {/* Otherwise the collapsed HUD silently under-reports who is present. */}
      {extra > 0 && (
        <span className="ml-1 shrink-0 text-[11px] font-medium text-muted-foreground">
          +{extra}
        </span>
      )}
    </div>
  );
}

export function Overlay({ port }: { port: number | null }) {
  const onAction = useRef<(action: string) => void>(() => {});
  const { state, chat, notes, send } = useOverlayState(port, onAction);
  const [collapsed, setCollapsed] = useState(false);
  // The text field that stands in the footer's place, for a ping or the chat.
  const [field, setField] = useState<"ping" | "chat" | null>(null);
  const settings = useOverlaySettings();
  const cardRef = useRef<HTMLDivElement>(null);
  useLang(); // re-render on language change

  // Fit the native window to the card throughout size animations.
  // Extra transparent space would intercept clicks intended for REAPER.
  const hudRef = useRef<HTMLDivElement>(null);
  const bodyRef = useRef<HTMLDivElement>(null);
  const rosterRef = useRef<HTMLDivElement>(null);
  /** What the roster had last, for the one that comes with the next unfolding. */
  const rosterMax = useRef("");
  useEffect(() => {
    const el = cardRef.current;
    if (!el) return;
    const win = getCurrentWindow();
    let raf = 0;
    // Recalculate the height limit when the HUD moves to another monitor.
    let cap = Number.POSITIVE_INFINITY;
    const measure = async () => {
      try {
        const mon = await currentMonitor();
        if (!mon) return;
        const scale = mon.scaleFactor || 1;
        const logical = mon.size.height / scale;
        cap = Math.max(MIN_MAX_HEIGHT, Math.floor(logical * MAX_HEIGHT_FRACTION));
      } catch {
        // Plain-browser development has no Tauri window API.
      }
    };
    // The roster gets what all the rest leaves of the cap. That rest is counted at
    // its full height, not at the one it has while it folds.
    const fitRoster = () => {
      const [hud, body, list] = [hudRef.current, bodyRef.current, rosterRef.current];
      if (!hud || !body || !list) return;
      const rest = hud.scrollHeight - body.offsetHeight + body.scrollHeight - list.offsetHeight;
      const border = 2;
      rosterMax.current = Number.isFinite(cap) ? `${Math.max(MIN_ROSTER, cap - border - rest)}px` : "";
      list.style.maxHeight = rosterMax.current;
    };
    const fit = () => {
      fitRoster();
      cancelAnimationFrame(raf);
      raf = requestAnimationFrame(() => {
        const h = Math.max(1, Math.ceil(el.getBoundingClientRect().height));
        win.setSize(new LogicalSize(WIDTH, Math.min(h, cap))).catch(() => {});
      });
    };
    const ro = new ResizeObserver(fit);
    ro.observe(el);
    void measure().then(fit);
    const unlisten = win.onMoved(() => void measure().then(fit)).catch(() => null);
    return () => {
      ro.disconnect();
      cancelAnimationFrame(raf);
      void unlisten.then((f) => f?.());
    };
  }, []);

  // Why the session is over, latched from the first frame that says so: the
  // error is gone from the next one, as soon as the app is back to browsing.
  // Set while rendering, so the fold starts from the roster, not an empty one.
  const [ended, setEnded] = useState<string | null>(null);
  if (state) {
    const next =
      state.mode === "hosting" || state.mode === "client"
        ? null
        : state.reconnecting
          ? reconnectingText(state.log)
          : state.error
            ? localizeLogEntry(state.error)
            : ended;
    if (next !== ended) setEnded(next);
  }

  // A guest's session ended on its own with a temporary copy behind: the notice
  // offers to keep it, which the main window does (its folder dialog, its
  // progress). Judged from the last frame of the session, as the Lobby does.
  const prevFrame = useRef<ExtState | null>(null);
  const [copyDir, setCopyDir] = useState("");
  useEffect(() => {
    if (!state) return;
    const before = prevFrame.current;
    prevFrame.current = state;
    if (state.mode === "hosting" || state.mode === "client") {
      setCopyDir("");
      return;
    }
    if (before?.mode !== "client") return;
    const last = lastSessionAfter(before, state, null);
    setCopyDir(last && last.reason && last.dir && !last.linked ? copyDirName(last.dir) : "");
  }, [state]);
  const saveCopy = () => {
    emitTo("main", "hud-save-copy", copyDir).catch(() => {});
    setCopyDir("");
  };

  const peers = state?.peers ?? [];
  const reveal = (peer: Peer) => send({ cmd: "reveal_peer", peer_id: peer.id });
  // Progressive join: media still arriving behind the open project.
  const loading = !!state && state.mode === "client" && !!state.loading;
  // The same strip for a file someone just added, host or guest.
  const mediaOnItsWay = loading || (state?.waiting_media ?? 0) > 0;
  const loadDone = (loading ? state?.done_bytes : state?.fetch_done) || 0;
  const loadTotal = (loading ? state?.total_bytes : state?.fetch_total) || 0;
  const loadPct = loadTotal > 0 ? Math.min(100, (loadDone / loadTotal) * 100) : null;
  const missing = state?.missing_media;

  // Window drag by hand instead of `data-tauri-drag-region`: Tauri's injected
  // drag script also maximizes the window on a double-click, and on macOS tao
  // maximizes an undecorated window with an *animated* setFrame: that runs an
  // NSAnimation on a background thread, fights the native panel's follow
  // repositioning and the ResizeObserver above, and aborted the app (KVO
  // "not registered" thrown from NSAnimationManager's display-link tick).
  // The overlay capability also denies internal-toggle-maximize as a guard.
  // Same semantics as the bare attribute: only a direct left-click on the
  // handle itself drags, so the buttons inside keep working.
  const dragWindow = (e: ReactMouseEvent<HTMLDivElement>) => {
    if (e.button !== 0 || e.target !== e.currentTarget) return;
    e.preventDefault();
    try {
      getCurrentWindow().startDragging().catch(() => {});
    } catch {
      // Plain-browser development has no Tauri window API.
    }
  };

  // An edit of yours just snapped back because someone else holds the field.
  // Say so here, where the eyes are while working in REAPER; the main window
  // toasts it too, but that window is usually behind REAPER.
  const overridden = state?.overridden ?? 0;
  const lastOverridden = useRef<number | null>(null);
  const [notice, setNotice] = useState<{
    text: string;
    by?: Peer;
    explain: boolean;
  } | null>(null);
  useEffect(() => {
    if (!state) return;
    const before = lastOverridden.current;
    lastOverridden.current = overridden;
    if (before == null || overridden <= before) return;
    const last = [...state.log].reverse().find((e) => e.code === "edit_locked");
    const by = last?.params?.by;
    setNotice({
      text: last ? localizeLogEntry(last) : t("editLocked"),
      by: by ? state.peers.find((p) => !p.is_self && displayName(p) === by) : undefined,
      explain: takeLockExplain(),
    });
  }, [overridden, state]);
  const seenLog = useRef<LogEntry[] | null>(null);
  useEffect(() => {
    if (!state) return;
    const before = seenLog.current;
    seenLog.current = state.log;
    if (!before) return;
    const last = newEntries(before, state.log).filter((e) => NOTICES.includes(e.code)).pop();
    if (last) setNotice({ text: localizeLogEntry(last), explain: false });
  }, [state]);
  useEffect(() => {
    if (!notice) return;
    const id = setTimeout(() => setNotice(null), notice.explain ? 9000 : 4500);
    return () => clearTimeout(id);
  }, [notice]);

  // ---- pings, messages and notes from the others, shown for a few seconds ----
  const { rows, checked, hold, release, keep } = useHudRows(state, chat, notes, collapsed, field === "chat");
  const pingSender = (key: string, p: PingEntry): Peer =>
    (p.self && peers.find((x) => x.is_self)) || author({ who: key, name: p.by, color: p.color });
  // A jump of one's own ends following: the other person's next move would only
  // pull the view away again.
  const jump = (cmd: Record<string, unknown>) => {
    if (followingId) stopFollowing();
    send(cmd);
  };
  const keepPing = (key: string, p: PingEntry) => {
    send({ cmd: "add_marker", name: p.name, pos: p.pos, color: p.color });
    keep(key);
  };
  // A view-only join (no effects, or media still arriving) can't add markers.
  const canKeep = !!state && !state.nofx && !loading;

  // ---- roster bar: pings, chat, notes + follow mode ----
  const self = peers.find((p) => p.is_self);
  const followingId = self?.follow || "";
  const followTarget = followingId ? peers.find((p) => p.id === followingId) : undefined;
  // One click pings the edit cursor under the sender's own name (the ctl command
  // keeps its older name). The check holds for a moment and clicks are ignored
  // meanwhile, so a double click is still one ping.
  const [pinged, setPinged] = useState(false);
  useEffect(() => {
    if (!pinged) return;
    const id = setTimeout(() => setPinged(false), PINGED_MS);
    return () => clearTimeout(id);
  }, [pinged]);
  const sendPing = (note = "") => {
    if (pinged || !self) return;
    // A note travels in the ping's name, which the rows show and "keep as
    // marker" names the marker after; without one it is the sender's name.
    send({ cmd: "share_marker", name: note.trim() || displayName(self) });
    setPinged(true);
  };
  const [note, setNote] = useState("");
  const draft = useChatDraft(chat, send);
  // The HUD takes the keyboard only while a field is open. The field shows once
  // it has it, or the first keys would still go to REAPER.
  const typing = useRef(false);
  const openField = async (which: "ping" | "chat") => {
    if (typing.current) return;
    typing.current = true;
    const ready = await invoke<boolean>("overlay_interactive", { on: true, front: true }).catch(() => true);
    if (ready === false) return closeField(document.hasFocus());
    setCollapsed(false);
    setField(which);
  };
  // `front` brings REAPER back to the front. Not when the field closes because
  // the user went to another window.
  const closeField = (front: boolean) => {
    if (!typing.current) return; // the blur of a field that is already closing
    typing.current = false;
    setField(null);
    setNote("");
    invoke("overlay_interactive", { on: false, front }).catch(() => {});
  };
  // A click elsewhere in the HUD leaves the page focused, with no field to type in.
  const blurField = () => closeField(document.hasFocus());

  const chatLive = !!chat?.live;
  useEffect(() => {
    if (field && (ended || (field === "chat" && !chatLive))) closeField(document.hasFocus());
  }, [field, ended, chatLive]);
  onAction.current = (action) => {
    if (action === "message" && chatLive) void openField("chat");
  };
  // The action switched this HUD on, or over to this REAPER.
  useEffect(() => {
    if (chatLive && port && takeHudMessage(port)) void openField("chat");
  }, [chatLive, port]);

  const showChat = chatLive && chatShown(chat, peers.length - 1);
  const unread = chat ? unreadMessages(chat) : [];
  const lastUnread = unread[unread.length - 1];
  const history = chat
    ? [
        ...chat.items.map((m) => ({ id: m.id, text: m.text, peer: author(m), pending: false })),
        ...chat.pending.map((m) => ({
          id: m.id,
          text: m.text,
          peer: self ?? author({ who: chat.me, name: "", color: "" }),
          pending: true,
        })),
      ].slice(-HISTORY)
    : [];
  // Read once every unread one stands below the open field.
  const allShown = unread.length > 0 && unread.every((m) => history.some((h) => h.id === m.id));
  const readTo = field === "chat" && chat && allShown ? newest(chat) : 0;
  useEffect(() => {
    if (readTo) send({ cmd: "chat_read", key: chat?.key, n: readTo });
  }, [readTo, chat?.key, send]);
  const sendMessage = () => {
    if (messageTooLong(draft.text)) return;
    draft.submit();
    closeField(true);
  };
  const canNote = notesWritable(notes);
  // Nobody would see a ping.
  const canPing = peers.length > 1;
  const beginNote = () => send({ cmd: "note_begin", key: notes?.key });

  // Collapsed, what arrived only leaves a mark in the header.
  const lastRow = rows[rows.length - 1];
  const markOf = (r: HudRow) => {
    if (r.kind === "ping") return { peer: pingSender(r.key, r.ping), icon: Flag, label: "pingFrom" as const };
    if (r.kind === "note") return { peer: author(r.note), icon: StickyNote, label: "noteFrom" as const };
    return { peer: author(r.msg), icon: MessageCircle, label: "messageFrom" as const };
  };
  const mark = lastRow
    ? markOf(lastRow)
    : lastUnread
      ? { peer: author(lastUnread), icon: MessageCircle, label: "messageFrom" as const }
      : null;
  // Pointing at someone else while following switches to them.
  const follow = (peer: Peer) => send({ cmd: "follow", peer_id: peer.id });
  const stopFollowing = () => send({ cmd: "follow", peer_id: "" });

  return (
    // The card is the tooltip boundary: the OS window hugs it exactly, so a
    // bubble outside the card would be clipped (see Hint.tsx).
    <HintProvider boundary={cardRef} delay={ROSTER_DELAY}>
    <div
      ref={cardRef}
      style={{ width: WIDTH }}
      // A plain card: a backdrop blur has nothing to soften behind a
      // transparent window.
      className="overflow-hidden rounded-xl border border-white/10 bg-background text-foreground opacity-90 transition-opacity duration-200 hover:opacity-100"
    >
      {/* The session is over or reconnecting: only the line that says so stays. */}
      <AnimatePresence initial={false}>
        {!ended && (
          <motion.div
            ref={hudRef}
            key="hud"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={FOLD}
            style={{ overflow: "hidden" }}
          >
            <div
              onMouseDown={dragWindow}
              className="relative flex h-9 items-center gap-2 px-2.5"
            >
              {/* Collapsed, the strip below is hidden: a hairline along the header's
                  bottom edge keeps the download visible without taking any room. */}
              <AnimatePresence initial={false}>
                {collapsed && mediaOnItsWay && (
                  <motion.div
                    key="hairline"
                    aria-hidden
                    className="pointer-events-none absolute inset-x-0 bottom-0 h-px bg-white/10"
                    initial={{ opacity: 0 }}
                    animate={{ opacity: 1 }}
                    exit={{ opacity: 0 }}
                  >
                    <motion.div
                      className="h-full bg-found"
                      initial={false}
                      animate={{ width: `${loadPct ?? 0}%` }}
                      transition={{ type: "spring", stiffness: 120, damping: 26 }}
                    />
                  </motion.div>
                )}
              </AnimatePresence>
              <div onMouseDown={dragWindow} className="flex min-w-0 flex-1 items-center">
                <AnimatePresence initial={false} mode="popLayout">
                  {collapsed && settings.roster && peers.length > 0 ? (
                    <motion.div
                      key="stack"
                      initial={{ opacity: 0, scale: 0.85, x: -4 }}
                      animate={{ opacity: 1, scale: 1, x: 0 }}
                      exit={{ opacity: 0, scale: 0.85, x: -4 }}
                      transition={{ type: "spring", stiffness: 420, damping: 30 }}
                      className="pointer-events-none"
                    >
                      <AvatarStack peers={peers} />
                    </motion.div>
                  ) : (
                    // Which session this is; who is in it is the list below.
                    <motion.div
                      key="title"
                      initial={{ opacity: 0 }}
                      animate={{ opacity: 1 }}
                      exit={{ opacity: 0 }}
                      onMouseDown={dragWindow}
                      className="flex min-w-0 flex-1 items-center"
                    >
                      <Hint label={state?.session} overflowOnly>
                        <span onMouseDown={dragWindow} className="min-w-0 truncate text-[12px] font-semibold">
                          {state?.session || t("sessionFallback")}
                        </span>
                      </Hint>
                    </motion.div>
                  )}
                </AnimatePresence>
              </div>
              {/* Collapsed: what others send doesn't unfold the HUD; a mark in the
                  sender's colour says it is waiting, and a click opens it. */}
              <AnimatePresence initial={false}>
                {collapsed && mark && (
                  <motion.div
                    key={mark.label}
                    initial={{ opacity: 0, scale: 0.6 }}
                    animate={{ opacity: 1, scale: 1 }}
                    exit={{ opacity: 0, scale: 0.6 }}
                    transition={{ type: "spring", stiffness: 420, damping: 30 }}
                  >
                    {/* No tooltip: folded, the window has no room for one. */}
                    <button
                      type="button"
                      onClick={() => setCollapsed(false)}
                      aria-label={t(mark.label, { name: displayName(mark.peer) })}
                      className="grid size-6 shrink-0 place-items-center rounded-md transition-colors outline-none hover:bg-white/5 focus-visible:ring-2 focus-visible:ring-ring"
                      style={{ color: mark.peer.color }}
                    >
                      <mark.icon className="size-3.5" aria-hidden="true" />
                    </button>
                  </motion.div>
                )}
              </AnimatePresence>
              <button
                type="button"
                onClick={() => setCollapsed((c) => !c)}
                aria-label={collapsed ? t("expand") : t("collapse")}
                className="grid size-6 shrink-0 place-items-center rounded-md text-muted-foreground transition-colors outline-none hover:bg-white/5 hover:text-foreground focus-visible:ring-2 focus-visible:ring-ring"
              >
                <motion.span
                  animate={{ rotate: collapsed ? 180 : 0 }}
                  transition={{ type: "spring", stiffness: 400, damping: 30 }}
                  className="grid place-items-center"
                >
                  <ChevronUp className="size-4" aria-hidden="true" />
                </motion.span>
              </button>
            </div>

            {/* Outside the body: an edit snaps back just the same with the HUD collapsed. */}
            <AnimatePresence initial={false}>
              {notice && (
                <motion.div
                  key="notice"
                  role="status"
                  initial={{ height: 0, opacity: 0 }}
                  animate={{ height: "auto", opacity: 1 }}
                  exit={{ height: 0, opacity: 0 }}
                  transition={FOLD}
                  className="overflow-hidden"
                >
                  <div className="flex items-start gap-2 border-t border-white/10 px-2.5 py-2">
                    {notice.by && <PeerAvatar peer={notice.by} size="xs" />}
                    <p className="min-w-0 flex-1 text-[11.5px] leading-snug">
                      {notice.text}
                      {notice.explain && (
                        <span className="mt-0.5 block text-muted-foreground">
                          {t("editLockExplain")}
                        </span>
                      )}
                    </p>
                  </div>
                </motion.div>
              )}
            </AnimatePresence>
            {/* Outside the body too: this one waits for an answer. */}
            <AnimatePresence initial={false}>
              {missing && (
                <motion.div
                  key="missing"
                  role="status"
                  initial={{ height: 0, opacity: 0 }}
                  animate={{ height: "auto", opacity: 1 }}
                  exit={{ height: 0, opacity: 0 }}
                  transition={FOLD}
                  className="overflow-hidden"
                >
                  <div className="flex items-center gap-2 border-t border-white/10 py-[7px] pr-1.5 pl-2.5">
                    <div className="flex min-w-0 flex-1 flex-col gap-0.5">
                      <p className="truncate text-[11px] font-medium text-amber-500">
                        {t("mediaMissing", { count: missing.count })}
                      </p>
                      <Hint label={missing.file} overflowOnly>
                        <p className="truncate text-[11px] text-muted-foreground">
                          {missing.file}
                        </p>
                      </Hint>
                    </div>
                    <button
                      type="button"
                      onClick={() => send({ cmd: "retry_media" })}
                      className="h-6 shrink-0 rounded px-1.5 text-[11.5px] font-semibold text-foreground transition-colors outline-none hover:bg-white/5 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
                    >
                      {t("mediaRetry")}
                    </button>
                  </div>
                </motion.div>
              )}
            </AnimatePresence>
            <AnimatePresence initial={false}>
              {!collapsed && (
                <motion.div
                  ref={bodyRef}
                  key="body"
                  initial={{ height: 0, opacity: 0 }}
                  animate={{ height: "auto", opacity: 1 }}
                  exit={{ height: 0, opacity: 0 }}
                  transition={FOLD}
                  style={{ overflow: "hidden" }}
                >
                  <AnimatePresence initial={false}>
                    {mediaOnItsWay && (
                      <motion.div
                        key="loading"
                        initial={{ height: 0, opacity: 0 }}
                        animate={{ height: "auto", opacity: 1 }}
                        exit={{ height: 0, opacity: 0 }}
                        transition={FOLD}
                        className="overflow-hidden"
                      >
                        <LoadingStrip pct={loadPct} text={t(loading ? "loadingViewOnly" : "loadingMedia")} />
                      </motion.div>
                    )}
                  </AnimatePresence>
                  {settings.roster && (
                    <div
                      ref={(el) => {
                        rosterRef.current = el;
                        if (el) el.style.maxHeight = rosterMax.current;
                      }}
                      className="scroll-slim overflow-y-auto border-t border-white/10 px-1.5 py-1.5"
                    >
                      {peers.length === 0 ? (
                        <p className="px-1.5 py-1 text-[12px] text-muted-foreground">
                          {t("connecting")}
                        </p>
                      ) : (
                        <AnimatePresence initial={false} mode="popLayout">
                          {peers.map((p) => (
                            <PeerRow
                              key={p.id}
                              peer={p}
                              number={nameNumber(p, peers)}
                              onReveal={reveal}
                              onFollow={p.id === followingId ? undefined : follow}
                              followsYou={!p.is_self && !!self && p.follow === self.id}
                            />
                          ))}
                        </AnimatePresence>
                      )}
                    </div>
                  )}

                  {(field || canPing || canNote || showChat) && (
                    <div className="border-t border-white/10 px-1.5 py-1">
                      {field === "ping" ? (
                        <FooterField
                          icon={<Flag aria-hidden="true" />}
                          label={t("pingNote")}
                          placeholder={t("pingNotePlaceholder")}
                          value={note}
                          maxLength={PING_NOTE_MAX}
                          onChange={setNote}
                          onEnter={() => {
                            sendPing(note);
                            closeField(true);
                          }}
                          onEscape={() => closeField(true)}
                          onBlur={blurField}
                        />
                      ) : field === "chat" ? (
                        <FooterField
                          icon={<MessageCircle aria-hidden="true" />}
                          label={t("writeMessage")}
                          placeholder={t("writeMessagePlaceholder")}
                          lines
                          value={draft.text}
                          error={messageTooLong(draft.text) ? t("messageTooLong") : undefined}
                          onChange={draft.setText}
                          onEnter={sendMessage}
                          // The draft stays, here as in the app.
                          onEscape={() => closeField(true)}
                          onSpace={() => closeField(true)}
                          onBlur={blurField}
                        />
                      ) : (
                        <div className="flex items-center gap-0.5">
                          {followTarget ? (
                            // Following someone: say whom, and end it with one click.
                            <div className="flex h-7 min-w-0 flex-1 items-center gap-2 pl-1 text-found">
                              <Eye className="size-3.5 shrink-0" aria-hidden="true" />
                              <Hint label={t("followingName", { name: displayName(followTarget) })}>
                                <span className="min-w-0 truncate text-[11.5px] font-medium">
                                  <span className="sr-only">
                                    {t("followingName", { name: displayName(followTarget) })}
                                  </span>
                                  <span aria-hidden="true">{displayName(followTarget)}</span>
                                </span>
                              </Hint>
                              <Hint label={t("stopFollowing")}>
                                <button
                                  type="button"
                                  onClick={stopFollowing}
                                  aria-label={t("stopFollowing")}
                                  className="-ml-1 grid size-6 shrink-0 place-items-center rounded-md transition-colors outline-none hover:bg-found/15 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
                                >
                                  <X className="size-3.5" aria-hidden="true" />
                                </button>
                              </Hint>
                            </div>
                          ) : canPing ? (
                            <FooterButton
                              icon={<Flag aria-hidden="true" />}
                              checked={pinged}
                              hint={t("shareMarkerTitle")}
                              onClick={() => sendPing()}
                            >
                              {t("markerTool")}
                            </FooterButton>
                          ) : (
                            canNote && (
                              <FooterButton
                                icon={<StickyNote aria-hidden="true" />}
                                checked={checked === "note"}
                                onClick={beginNote}
                              >
                                {t("writeNote")}
                              </FooterButton>
                            )
                          )}
                          {followTarget && (
                            <FooterIcon label={t("shareMarkerTitle")} onClick={() => sendPing()} checked={pinged}>
                              <Flag aria-hidden="true" />
                            </FooterIcon>
                          )}
                          {showChat && (
                            <FooterIcon
                              label={
                                unread.length > 0
                                  ? `${t("writeMessage")}, ${t("unreadCount", { count: unread.length })}`
                                  : t("writeMessage")
                              }
                              onClick={() => void openField("chat")}
                              checked={checked === "chat"}
                              dot={lastUnread && author(lastUnread).color}
                            >
                              <MessageCircle aria-hidden="true" />
                            </FooterIcon>
                          )}
                          {canPing &&
                            (canNote ? (
                              <FooterIcon
                                label={t("writeNote")}
                                onClick={beginNote}
                                checked={checked === "note"}
                              >
                                <StickyNote aria-hidden="true" />
                              </FooterIcon>
                            ) : (
                              // A host without notes: a ping can carry a few words instead.
                              !followTarget && (
                                <FooterIcon
                                  label={t("pingNote")}
                                  onClick={() => void openField("ping")}
                                  disabled={pinged}
                                >
                                  <MessageSquareText aria-hidden="true" />
                                </FooterIcon>
                              )
                            ))}
                        </div>
                      )}
                    </div>
                  )}
                  <AnimatePresence initial={false}>
                    {field === "chat" && history.length > 0 && (
                      <motion.div
                        key="history"
                        initial={{ height: 0, opacity: 0 }}
                        animate={{ height: "auto", opacity: 1 }}
                        exit={{ height: 0, opacity: 0 }}
                        transition={FOLD}
                        className="overflow-hidden"
                      >
                        <div className="border-t border-white/10 px-1.5 py-[3px]">
                          {history.map((m) => (
                            <TextRow key={m.id} peer={m.peer} text={m.text} dimmed={m.pending} />
                          ))}
                        </div>
                      </motion.div>
                    )}
                  </AnimatePresence>
                  {/* Below the footer, so a new one never moves anything under the pointer. */}
                  <AnimatePresence initial={false}>
                    {rows.length > 0 && (
                      <motion.div
                        key="rows"
                        role="status"
                        initial={{ height: 0, opacity: 0 }}
                        animate={{ height: "auto", opacity: 1 }}
                        exit={{ height: 0, opacity: 0 }}
                        transition={FOLD}
                        className="overflow-hidden"
                        onMouseEnter={hold}
                        onMouseLeave={release}
                      >
                        <div className="border-t border-white/10 py-0.5">
                          <AnimatePresence initial={false}>
                            {rows.map((r) => (
                              <motion.div
                                key={r.key}
                                initial={{ height: 0, opacity: 0 }}
                                animate={{ height: "auto", opacity: 1 }}
                                exit={{ height: 0, opacity: 0 }}
                                transition={FOLD}
                                className="overflow-hidden"
                              >
                                {r.kind === "ping" ? (
                                  <PingRow
                                    ping={r.ping}
                                    kept={r.kept}
                                    sender={pingSender(r.key, r.ping)}
                                    canKeep={canKeep}
                                    onJump={() => jump({ cmd: "jump_to", pos: r.ping.pos })}
                                    onKeep={() => keepPing(r.key, r.ping)}
                                  />
                                ) : (
                                  <div className="px-1.5">
                                    {r.kind === "message" ? (
                                      <TextRow
                                        peer={author(r.msg)}
                                        text={r.msg.text}
                                        onClick={() => void openField("chat")}
                                      />
                                    ) : (
                                      <TextRow
                                        peer={author(r.note)}
                                        text={r.note.text}
                                        label={r.note.label}
                                        onClick={() => jump({ cmd: "note_jump", key: notes?.key, id: r.note.id })}
                                      />
                                    )}
                                  </div>
                                )}
                              </motion.div>
                            ))}
                          </AnimatePresence>
                        </div>
                      </motion.div>
                    )}
                  </AnimatePresence>
                </motion.div>
              )}
            </AnimatePresence>
          </motion.div>
        )}
      </AnimatePresence>
      <AnimatePresence initial={false}>
        {ended && (
          <motion.div
            key="ended"
            role="status"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={FOLD}
            className="overflow-hidden"
          >
            <div onMouseDown={dragWindow} className="flex items-center gap-2 py-2 pr-1.5 pl-2.5">
              <p onMouseDown={dragWindow} className="min-w-0 flex-1 text-[11.5px] leading-snug">
                {ended}
              </p>
              {copyDir && !state?.reconnecting && (
                <button
                  type="button"
                  onClick={saveCopy}
                  className="h-6 shrink-0 rounded px-1.5 text-[11.5px] font-semibold text-foreground transition-colors outline-none hover:bg-white/5 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
                >
                  {t("saveCopyAs")}
                </button>
              )}
            </div>
          </motion.div>
        )}
      </AnimatePresence>
    </div>
    </HintProvider>
  );
}
