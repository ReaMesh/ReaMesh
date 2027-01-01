import { useCallback, useEffect, useRef, useState, type ReactNode } from "react";
import { AnimatePresence, motion, useAnimate, useReducedMotion } from "motion/react";
import { Ban, Copy, Eye, LocateFixed, Upload, UserX } from "lucide-react";
import { invoke } from "@tauri-apps/api/core";
import { Button } from "@/components/ui/button";
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from "@/components/ui/dialog";
import { Menu, MenuButton, MenuContent, MenuItem, MenuSeparator } from "@/components/ui/menu";
import { BanList } from "@/components/BanList";
import { FadeScroll } from "@/components/FadeScroll";
import { BottomBar, Group, ScreenTitle } from "@/components/Group";
import { Hint, HintProvider, ROSTER_DELAY } from "@/components/Hint";
import { HostCrown } from "@/components/HostCrown";
import { LIST_SPRING, ListSlot } from "@/components/ListSlot";
import { useSlowLink } from "@/components/LinkNotice";
import { EmptySeat, PeerAvatar } from "@/components/PeerAvatar";
import { RelayListingLine } from "@/components/RelayListing";
import { DrawnCheck, SwapIcon, SwapText } from "@/components/Swap";
import { ChatRow, NotesRow } from "@/components/TalkRows";
import { TrackLabel } from "@/components/TrackLabel";
import { UndoLine } from "@/components/UndoLine";
import { chatShown, shownUnsent, type ChatFrame } from "@/lib/chat";
import { copyText } from "@/lib/clipboard";
import { send, useConnections } from "@/lib/connection";
import { formatPercent } from "@/lib/format";
import { forgetHostPass, getHostPass } from "@/lib/hostPass";
import { t } from "@/lib/i18n";
import { useKeepFocus } from "@/lib/keepFocus";
import { dropKick, kickLater, undoKicks, useKicks } from "@/lib/kicks";
import type { NotesFrame } from "@/lib/notes";
import { isMac } from "@/lib/platform";
import { hostListNote, hostVisibleText, listRelays, useHiddenRelays, workingRelays } from "@/lib/relayLists";
import type { RelayCode } from "@/lib/relay";
import { useRelays } from "@/lib/relays";
import { ticketAddrs, ticketReach } from "@/lib/ticket";
import { relayAbout } from "@/lib/relays";
import { noticeApplies, noticeLine, relayNotes, type RelayAbout } from "@/lib/relayInfo";
import { showTailscaleSteps } from "@/lib/tailscale";
import { displayName, nameNumber, type ExtState, type Peer, type RelayStatus } from "@/lib/types";
import { cn, focusRing, focusRingInset, hitArea } from "@/lib/utils";

const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;

/** What can be done about a quiet line, right in it. */
const TEXT_BUTTON = cn(
  "shrink-0 rounded font-medium text-foreground/80 transition-colors hover:text-foreground",
  focusRing,
  hitArea,
);

/** Lines or rows that take each other's place. With reduced motion nothing
 *  folds: what goes then fades where it is, out of the way of what comes. */
function Turns({ children }: { children: ReactNode }) {
  const reduce = useReducedMotion();
  return (
    <AnimatePresence initial={false} mode={reduce ? "popLayout" : "sync"}>
      {children}
    </AnimatePresence>
  );
}

/** A line that makes room for itself as it comes and gives it back as it goes. */
function Fold({ children }: { children: ReactNode }) {
  const reduce = useReducedMotion();
  const away = reduce ? { opacity: 0 } : { height: 0, opacity: 0 };
  return (
    <motion.div
      initial={away}
      animate={reduce ? { opacity: 1 } : { height: "auto", opacity: 1 }}
      exit={away}
      transition={reduce ? { duration: 0.15 } : FOLD}
      // Cuts off what has no room yet, but not a focus ring inside.
      style={{ clipPath: "inset(-4px)" }}
    >
      {children}
    </motion.div>
  );
}

/** Under someone's name: the track they are on, then the one thing worth saying
 *  about them, most urgent first. While their REAPER is frozen they are nowhere,
 *  so that takes the track's place. Your own row has only the track: who
 *  follows you is said at their row. */
function PeerMeta({
  peer,
  peers,
  hosting,
}: {
  peer: Peer;
  peers: Peer[];
  hosting: boolean;
}) {
  const other = !peer.is_self;
  // The link that matters: a guest's to the host, the host's to each guest.
  const rtt = other && (hosting || peer.is_owner) ? (peer.rtt ?? 0) : 0;
  const slow = useSlowLink(rtt);
  const frozen = other && !!peer.frozen;
  const track = !frozen && (peer.track ?? 0) > 0;

  let text = "";
  let look = "text-muted-foreground";
  let title: string | undefined;
  if (frozen) {
    text = t("reaperNotResponding");
    look = "text-amber-500";
    title = t("reaperNotRespondingPeer");
  } else if (slow) {
    text = t("slowLink");
    look = "text-amber-500";
    title = t("slowLinkRtt", { ms: Math.round(rtt) });
  } else if (other && peer.follow) {
    const target = peers.find((p) => p.id === peer.follow);
    if (target?.is_self) {
      text = t("followsYou");
      look = "text-found";
    } else if (target) {
      text = t("followsName", { name: displayName(target) });
      // A long name shares the line with the track.
      look = "max-w-max grow basis-16 text-muted-foreground";
    }
  }
  if (!text && other && peer.view) text = t("viewOnly");
  // Least urgent, and only while a relay is in between.
  if (!text && other && (hosting || peer.is_owner)) {
    if (peer.link === "relay" && peer.relay_only) {
      text = t("relayOnlyLink");
      title = t("relayOnlyLinkHint");
    } else if (peer.link === "relay") text = t("viaRelay");
  }
  return (
    <AnimatePresence initial={false}>
      {(track || text) && (
        <Fold key="meta">
          {/* Where not even a few letters of the track fit beside the rest, it
              makes way: what doesn't fit wraps, and the last line is the one
              in sight. */}
          <div className="flex h-[17px] flex-wrap-reverse content-end gap-x-2.5 overflow-hidden text-[12px] leading-[17px]">
            {track && (
              <TrackLabel track={peer.track} name={peer.track_name} className="max-w-max min-w-0 grow basis-12" />
            )}
            {text && (
              <Hint label={title ?? text} overflowOnly={!title}>
                <span className={cn("truncate", look)}>{text}</span>
              </Hint>
            )}
          </div>
        </Fold>
      )}
    </AnimatePresence>
  );
}

/** One look for everyone in the card, and for the seat nobody has taken yet. No
 *  lines between them: the faces already keep them apart, as in the overlay. */
const ROW = "flex h-14 items-center";
/** A row that does something, or its part that does. */
const ROW_BUTTON = cn("cursor-pointer text-left", focusRingInset);

// Forward the ref so popLayout can measure and remove an exiting row from flow.
function PeerRow({
  ref,
  peer,
  peers,
  hosting,
  flash,
  port,
  following,
  going,
  onKick,
  onBan,
}: {
  ref?: React.Ref<HTMLDivElement>;
  peer: Peer;
  peers: Peer[];
  hosting: boolean;
  flash?: boolean;
  port: number | null;
  /** This user currently follows this peer. */
  following: boolean;
  /** About to be removed, while that can still be undone. */
  going: boolean;
  /** Host-only moderation; both absent on a guest's roster and on the self row. */
  onKick?: () => void;
  onBan?: () => void;
}) {
  const name = displayName(peer);
  const number = nameNumber(peer, peers);
  const onTrack = peer.track != null && peer.track > 0;
  // Click-to-jump, same as the overlay HUD: only meaningful for someone else
  // who's actually on a track.
  const clickable = !peer.is_self && onTrack;
  const reveal = () => send({ cmd: "reveal_peer", peer_id: peer.id }, port ?? undefined);
  const follow = (on: boolean) =>
    send({ cmd: "follow", peer_id: on ? peer.id : "" }, port ?? undefined);
  const reduce = useReducedMotion();
  const noWord = reduce ? { opacity: 0 } : { width: 0, opacity: 0 };
  // Briefly tint peers who joined while the window was unfocused.
  const [flashScope, animateFlash] = useAnimate();
  useEffect(() => {
    if (!flash || !flashScope.current) return;
    const tint = /^#[0-9a-fA-F]{6}$/.test(peer.color)
      ? [`${peer.color}40`, `${peer.color}00`]
      : ["rgba(255,255,255,0.12)", "rgba(255,255,255,0)"];
    animateFlash(flashScope.current, { backgroundColor: tint }, { duration: 2, ease: "easeOut" });
  }, [flash, peer.color, flashScope, animateFlash]);
  const person = (
    <>
      <PeerAvatar
        peer={peer}
        size="lg"
        className={cn("transition-opacity", ((peer.frozen && !peer.is_self) || going) && "opacity-45")}
      />
      <div className="min-w-0 flex-1">
        <div className="flex min-w-0 items-baseline gap-1.5 text-[14px] leading-5">
          <span className="truncate font-medium">{name}</span>
          {number != null && (
            <span className="shrink-0 font-medium text-muted-foreground tabular-nums">
              {number}
            </span>
          )}
          {peer.is_self && (
            <span className="shrink-0 text-[12px] text-muted-foreground">{t("youBadge")}</span>
          )}
          {peer.is_owner && <HostCrown />}
        </div>
        <PeerMeta peer={peer} peers={peers} hosting={hosting} />
      </div>
    </>
  );
  const personBox = "flex min-w-0 flex-1 items-center gap-2.5 pl-2.5";
  return (
    <motion.div
      ref={ref}
      role="listitem"
      layout="position"
      initial={{ opacity: 0 }}
      animate={{ opacity: 1 }}
      exit={{ opacity: 0 }}
      transition={{ duration: 0.2, ease: "easeOut" }}
      className={cn(
        "relative gap-2 pr-2 transition-colors",
        ROW,
        clickable && "has-[>button:hover]:bg-white/[0.03]",
      )}
    >
      <span ref={flashScope} aria-hidden className="pointer-events-none absolute inset-0" />
      {/* Not on the whole row: the actions on the right have nothing to do with it. */}
      <Hint label={clickable ? t("revealPeerTrack", { name }) : name} overflowOnly={!clickable}>
        {peer.is_self ? (
          <div className={personBox}>{person}</div>
        ) : (
          // Also a button while they are on no track: one that comes and goes
          // would take the focus with it.
          <button
            type="button"
            aria-disabled={!clickable}
            onClick={clickable ? reveal : undefined}
            className={cn(
              personBox,
              ROW_BUTTON,
              "h-full",
              !clickable && "cursor-default",
            )}
          >
            {person}
          </button>
        )}
      </Hint>
      {!peer.is_self && (
        <div className="flex shrink-0 items-center">
          <Hint label={following ? t("stopFollowing") : t("followPerson", { name })}>
            <button
              type="button"
              aria-pressed={following}
              aria-label={t("followPerson", { name })}
              onClick={() => follow(!following)}
              className={cn(
                "flex h-8 items-center rounded-lg px-2 transition-colors",
                following
                  ? "bg-found/15 text-found hover:bg-found/20"
                  : "text-muted-foreground hover:bg-white/[0.07] hover:text-foreground",
                focusRing,
              )}
            >
              <Eye className="size-4" aria-hidden="true" />
              {/* On, it says so: the view jumping along needs its reason in sight. */}
              <AnimatePresence initial={false}>
                {following && (
                  <motion.span
                    key="on"
                    initial={noWord}
                    animate={reduce ? { opacity: 1 } : { width: "auto", opacity: 1 }}
                    exit={noWord}
                    transition={reduce ? { duration: 0.15 } : LIST_SPRING}
                    className="overflow-hidden text-[12px] font-medium whitespace-nowrap"
                  >
                    <span className="inline-block pr-0.5 pl-1.5">{t("followingShort")}</span>
                  </motion.span>
                )}
              </AnimatePresence>
            </button>
          </Hint>
          {onKick && onBan && (
            <Menu>
              <MenuButton label={t("actionsFor", { name })} />
              <MenuContent>
                <MenuItem disabled={!onTrack} onSelect={reveal}>
                  <LocateFixed />
                  {t("jumpToTrack")}
                </MenuItem>
                <MenuSeparator />
                <MenuItem disabled={going} onSelect={onKick}>
                  <UserX />
                  {t("kickAction")}
                </MenuItem>
                <MenuItem destructive onSelect={onBan}>
                  <Ban />
                  {t("banAction")}
                </MenuItem>
              </MenuContent>
            </Menu>
          )}
        </div>
      )}
    </motion.div>
  );
}

/** The place next to you while nobody else is here: a click copies what to send
 *  them, once there is something to send. The first person takes it:
 *  their row opens above while this one closes from its top at the same pace, so
 *  both stay where they are and one turns into the other. */
function SeatRow({ text, onInvite }: { text: string; onInvite?: () => void }) {
  const reduce = useReducedMotion();
  const away = reduce ? { opacity: 0 } : { height: 0, opacity: 0, filter: "blur(6px)" };
  return (
    <motion.div
      role="listitem"
      initial={away}
      animate={reduce ? { opacity: 1 } : { height: "auto", opacity: 1, filter: "blur(0px)" }}
      exit={away}
      transition={reduce ? { duration: 0.15 } : LIST_SPRING}
      className="flex flex-col justify-end overflow-hidden"
    >
      <button
        type="button"
        disabled={!onInvite}
        onClick={onInvite}
        className={cn(
          "shrink-0 gap-2.5 pr-3 pl-2.5 transition-colors enabled:hover:bg-white/[0.03] disabled:cursor-default",
          ROW,
          ROW_BUTTON,
        )}
      >
        <EmptySeat size="lg" />
        <span className="min-w-0 text-[13px] text-muted-foreground">
          <SwapText value={text}>{text}</SwapText>
        </span>
      </button>
    </motion.div>
  );
}

/** Copies `text`, and says so for a moment. */
function useCopy(text: string, onRefused: () => void): [copied: boolean, copy: () => void] {
  const [copied, setCopied] = useState(false);
  useEffect(() => {
    if (!copied) return;
    const id = setTimeout(() => setCopied(false), 2500);
    return () => clearTimeout(id);
  }, [copied]);
  const refused = useRef(onRefused);
  refused.current = onRefused;
  const copy = useCallback(() => {
    void copyText(text).then((ok) => (ok ? setCopied(true) : refused.current()));
  }, [text]);
  return [copied, copy];
}

/** Copies the session's invite link. It lets someone outside mDNS reach (VPN,
 *  strict LAN) join: opening it takes them straight into their app's join flow,
 *  pasting it in their Lobby works too. */
function InviteButton({
  ticket,
  session,
  lead,
  copied,
  onCopy,
}: {
  ticket: string;
  /** The session's name, for the share menu's header. */
  session: string;
  /** Nobody is here yet: inviting is what there is to do. */
  lead: boolean;
  copied: boolean;
  onCopy: () => void;
}) {
  // Cmd/Ctrl+C anywhere on this screen copies the invite, as long as nothing
  // else would be copied: no selected text, no text field, no dialog open.
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (!(e.metaKey || e.ctrlKey) || e.altKey || e.shiftKey || e.key.toLowerCase() !== "c") return;
      if (window.getSelection()?.toString()) return;
      const el = document.activeElement;
      if (el instanceof HTMLInputElement || el instanceof HTMLTextAreaElement) return;
      if (el instanceof HTMLElement && el.isContentEditable) return;
      if (document.querySelector('[role="dialog"], [role="menu"]')) return;
      e.preventDefault();
      onCopy();
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [onCopy]);
  const variant = lead ? "default" : "secondary";
  return (
    <motion.div
      initial={{ opacity: 0 }}
      animate={{ opacity: 1 }}
      exit={{ opacity: 0 }}
      transition={{ duration: 0.2, ease: "easeOut" }}
      // One control in two halves: pressed, it sinks as a whole.
      className="flex min-w-0 flex-1 gap-px [transition:scale_190ms_cubic-bezier(0.22,1.32,0.36,1)] has-[:active]:scale-[0.96] has-[:active]:[transition:scale_110ms_ease-out]"
    >
      <Hint label={t("inviteHint")} side="top" slow>
        <Button
          variant={variant}
          className={cn("min-w-0 flex-1 px-2 focus-visible:z-10 active:scale-100", isMac && "rounded-r-none")}
          onClick={onCopy}
        >
          <SwapIcon value={copied ? "check" : "copy"} from={copied ? 0.85 : 0.25} className="size-4">
            {copied ? <DrawnCheck className="size-4" /> : <Copy className="size-4" aria-hidden="true" />}
          </SwapIcon>
          <SwapText value={copied ? "copied" : "copy"}>{copied ? t("copied") : t("copyInvite")}</SwapText>
        </Button>
      </Hint>
      {/* AirDrop, Messages, Mail: the system's share menu, anchored here. */}
      {isMac && (
        <Hint label={t("shareInvite")} side="top">
          <Button
            variant={variant}
            size="icon"
            aria-label={t("shareInvite")}
            className="rounded-l-none focus-visible:z-10 active:scale-100"
            onClick={(e) => {
              const r = e.currentTarget.getBoundingClientRect();
              const title = session ? t("shareInviteTitle", { name: session }) : t("shareInvite");
              invoke("share_text", { text: ticket, title, x: r.x, y: r.y, w: r.width, h: r.height }).catch(() => {});
            }}
          >
            <Upload className="size-4" aria-hidden="true" />
          </Button>
        </Hint>
      )}
    </motion.div>
  );
}

/** The link itself, to copy by hand. */
function InviteLink({ ticket }: { ticket: string }) {
  return (
    <input
      readOnly
      autoFocus
      aria-label={t("inviteLink")}
      value={ticket}
      onFocus={(e) => e.currentTarget.select()}
      className="h-8 w-full rounded-lg bg-muted px-3 text-[12px] text-foreground/80 outline-none focus-visible:ring-1 focus-visible:ring-foreground/40"
    />
  );
}

/** A line under the session's name. */
type InviteLine = {
  text: string;
  warn: boolean;
  /** What it leads to. */
  more?: { label: string; act: () => void };
};

// How the host's relays stand. Nothing without a relay configured.
function relayLine(status: RelayStatus[]): InviteLine | null {
  if (status.length === 0) return null;
  const reserved = status.filter((r) => r.state === "reserved");
  if (reserved.length > 1) return { text: t("relayReachableMany", { count: reserved.length }), warn: false };
  if (reserved[0]) {
    return { text: t("relayReachable", { name: reserved[0].label || reserved[0].host }), warn: false };
  }
  if (status.some((r) => r.state === "connecting")) return { text: t("relayConnecting"), warn: false };
  if (status.some((r) => r.reason === "paused")) return { text: t("relayPaused"), warn: false };
  const reasons = status.map((r) => r.reason);
  if (reasons.includes("expired")) return { text: t("relayKeyExpired"), warn: true };
  return { text: t(reasons.includes("bad_key") ? "relayKeyRefused" : "relayDown"), warn: true };
}

// What the relay in use has to add: the operator's notice, what isn't working,
// and only then whom to ask.
function relayExtraLines(status: RelayStatus[], line: InviteLine | null, info: Record<string, RelayAbout> | undefined): InviteLine[] {
  const relay = status.find((r) => r.state === "reserved") ?? status[0];
  if (!relay) return [];
  const about = relayAbout(info, relay.peer);
  if (!about) return [];
  const out: InviteLine[] = [];
  if (noticeApplies(about.notice)) out.push({ text: noticeLine(about.notice), warn: false });
  // The rest of it goes to Settings: only what touches this session shows here.
  for (const n of relayNotes(about)) {
    if (n.warn) out.push({ text: t(n.key, n.params), warn: true });
  }
  if (about.contact && (line?.warn || out.some((l) => l.warn))) {
    out.push({ text: t("relayContact", { contact: about.contact }), warn: false });
  }
  return out;
}

const REACH_TEXT = {
  lan: "reachLan",
  lan_tailscale: "reachLanTailscale",
  tailscale: "reachTailscale",
  public: "reachPublic",
} as const;

// Without a relay, the code reaches as far as the addresses in it.
function reachLine(ticket: string): InviteLine | null {
  const ips = ticketAddrs(ticket)?.ips ?? [];
  if (!ips.length) return null;
  const reach = ticketReach(ips);
  return {
    text: t(REACH_TEXT[reach]),
    warn: false,
    more:
      reach === "public"
        ? undefined
        : { label: t(reach === "lan" ? "inviteElsewhere" : "howItWorks"), act: showTailscaleSteps },
  };
}

/** Who can reach the session, and what its relay has to add. */
function Reach({
  line,
  notes,
  listing,
}: {
  line: InviteLine | null;
  notes: InviteLine[];
  /** Makes the line open where the session is listed. */
  listing?: { relays: RelayCode[]; note: string };
}) {
  return (
    <Turns>
      {line && (
        <Fold key="line">
          {listing ? (
            <RelayListingLine relays={listing.relays} note={listing.note} side="bottom" warn={line.warn}>
              <span className="text-[13px] leading-5">{line.text}</span>
            </RelayListingLine>
          ) : (
            <p className="flex items-baseline gap-2 text-[13px] leading-5">
              <Hint label={line.text} overflowOnly>
                <span role="status" className={cn("min-w-0 truncate", line.warn ? "text-amber-500" : "text-muted-foreground")}>
                  {line.text}
                </span>
              </Hint>
              {line.more && (
                <button type="button" onClick={line.more.act} className={TEXT_BUTTON}>
                  {line.more.label}
                </button>
              )}
            </p>
          )}
        </Fold>
      )}
      {notes.map((n) => (
        <Fold key={n.text}>
          <p className={cn("pt-0.5 text-pretty text-[12px] leading-snug", n.warn ? "text-amber-500" : "text-muted-foreground")}>
            {n.text}
          </p>
        </Fold>
      ))}
    </Turns>
  );
}

// The password this host set, in case they forget it while a guest is trying
// to join: a click copies it, shown or not. Re-masks itself so it doesn't sit
// exposed.
function HostPassword({ pass }: { pass: string }) {
  const [shown, setShown] = useState(false);
  // The clipboard refused it: then it shows, to be read out.
  const [copied, copy] = useCopy(pass, () => setShown(true));
  useEffect(() => {
    if (!shown) return;
    const id = setTimeout(() => setShown(false), 6000);
    return () => clearTimeout(id);
  }, [shown]);
  return (
    <div className="flex h-7 items-center gap-2.5 px-5 pt-2 text-[13px] leading-5 text-muted-foreground">
      <span className="shrink-0">{t("password")}</span>
      <div className="flex min-w-0 flex-1">
        <Hint label={copied ? t("copied") : t("copyPassword")} side="top">
          <button
            type="button"
            aria-label={t("copyPassword")}
            onClick={copy}
            className={cn("flex h-5 max-w-full min-w-0 items-center gap-2 rounded transition-colors hover:text-foreground", focusRing, hitArea)}
          >
            <span className={cn("truncate", shown ? "font-mono text-[12px] text-foreground/80" : "text-[17px]")}>
              {shown ? pass : "••••••••"}
            </span>
            <SwapIcon value={copied ? "check" : "copy"} from={copied ? 0.85 : 0.25} className="size-3.5">
              {copied ? <DrawnCheck className="size-3.5" /> : <Copy className="size-3.5" aria-hidden="true" />}
            </SwapIcon>
          </button>
        </Hint>
      </div>
      <button
        type="button"
        aria-expanded={shown}
        aria-label={shown ? t("hidePassword") : t("showPassword")}
        onClick={() => setShown((v) => !v)}
        className={TEXT_BUTTON}
      >
        {shown ? t("hide") : t("show")}
      </button>
    </div>
  );
}

// Progressive join: the project is open, media still streaming in behind it.
// One line and a thin bar under the session name; the edits that snap back
// meanwhile explain themselves in a toast.
function LoadingStrip({ state }: { state: ExtState }) {
  const done = state.done_bytes || 0;
  const total = state.total_bytes || 0;
  const share = total > 0 ? done / total : 0;
  const pct = Math.min(100, Math.floor(share * 100));
  return (
    <div className="flex flex-col gap-1.5 pb-1">
      <div className="flex justify-between gap-2 text-[13px] leading-5 text-muted-foreground">
        <span className="truncate">{t("loadingViewOnly")}</span>
        <span className="shrink-0 tabular-nums">{formatPercent(share)}</span>
      </div>
      <div
        className="h-[3px] overflow-hidden rounded-full bg-secondary"
        role="progressbar"
        aria-label={t("loadingViewOnly")}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuenow={pct}
      >
        <motion.div
          className="h-full rounded-full bg-found"
          initial={false}
          animate={{ width: `${pct}%` }}
          transition={{ type: "spring", stiffness: 120, damping: 26 }}
        />
      </div>
    </div>
  );
}

export function Session({
  state,
  port,
  flashPeers = [],
  chat,
  notes,
  onOpenTalk,
}: {
  state: ExtState;
  port: number | null;
  /** Peers to highlight once after the user returns to the window. */
  flashPeers?: string[];
  /** Neither from an older extension: then there are no rows for them. */
  chat?: ChatFrame;
  notes?: NotesFrame;
  onOpenTalk: (screen: "chat" | "notes") => void;
}) {
  const hosting = state.mode === "hosting";
  const { instances } = useConnections();
  const relayState = instances.find((i) => i.port === port)?.relay;
  const relayStatus = relayState?.status ?? [];
  const relays = useRelays();
  const lists = relayState?.lists ?? {};
  const listChoices = listRelays(relays, lists);
  const working = workingRelays(listChoices, lists);
  const hiddenRelays = useHiddenRelays();
  const [confirmStop, setConfirmStop] = useState(false);
  // Guest the host is about to block (the confirm dialog's subject).
  const [banTarget, setBanTarget] = useState<Peer | null>(null);
  const going = useKicks(port);
  const kick = (p: Peer) => {
    if (port != null) kickLater(port, p.id, (id) => send({ cmd: "kick", peer_id: id }, port));
  };
  const ban = () => {
    if (banTarget && port != null) dropKick(port, banTarget.id);
    if (banTarget) send({ cmd: "ban", peer_id: banTarget.id }, port ?? undefined);
    setBanTarget(null);
  };
  // Drop the confirm if its subject leaves on their own meanwhile.
  useEffect(() => {
    if (banTarget && !state.peers.some((p) => p.id === banTarget.id)) setBanTarget(null);
  }, [banTarget, state.peers]);
  const others = state.peers.length - 1;
  const alone = others <= 0;
  const hostPass = hosting ? getHostPass(port) : "";
  const showChat =
    !!chat && (chatShown(chat, others) || shownUnsent(chat.unsent, ["say"], false).length > 0);
  const showNotes =
    !!notes && ((!!notes.key && notes.write) || shownUnsent(notes.unsent, ["add", "text"], false).length > 0);
  const leave = () => {
    setConfirmStop(false);
    setConfirmIncomplete(false);
    forgetHostPass(port);
    send({ cmd: "leave" }, port ?? undefined);
  };
  // A guest whose files are still arriving keeps an incomplete copy on leaving.
  const arriving =
    !hosting && (!!state.loading || (state.placeholders ?? 0) > 0 || (state.waiting_media ?? 0) > 0);
  // And one whose own files the host doesn't have yet takes them along.
  const sending = !hosting && (state.sending ?? 0) > 0;
  const [confirmIncomplete, setConfirmIncomplete] = useState(false);
  // Confirm when stopping the session would disconnect other people, or when
  // leaving now leaves files behind.
  const requestLeave = () => {
    if (hosting && others > 0) setConfirmStop(true);
    else if (arriving || sending) setConfirmIncomplete(true);
    else leave();
  };
  // Nothing left to lose once the files are through.
  useEffect(() => {
    if (confirmIncomplete && !arriving && !sending) setConfirmIncomplete(false);
  }, [confirmIncomplete, arriving, sending]);
  // Close the confirmation if the last guest leaves while it is open.
  useEffect(() => {
    if (confirmStop && others <= 0) setConfirmStop(false);
  }, [confirmStop, others]);

  const [confirmPlugins, setConfirmPlugins] = useState(false);
  const loadPlugins = () => {
    setConfirmPlugins(false);
    send({ cmd: "load_plugins" }, port ?? undefined);
  };

  const self = state.peers.find((p) => p.is_self);
  const host = state.peers.find((p) => p.is_owner);
  const loading = !hosting && !!state.loading;
  const banName = banTarget ? displayName(banTarget) : "";
  const title = state.session || t("sessionFallback");
  const line = relayLine(relayStatus);
  const ticket = hosting ? (state.ticket ?? "") : "";
  // The clipboard refused the invite link: it stays in reach instead.
  const [reveal, setReveal] = useState(false);
  const [copied, copyInvite] = useCopy(ticket, () => setReveal(true));
  const goingOne = going.length === 1 && state.peers.find((p) => p.id === going[0]);
  const screen = useRef<HTMLDivElement>(null);
  useKeepFocus(screen);

  return (
    <div ref={screen} className="flex min-h-0 flex-1 flex-col">
      {/* The line under the name has its place before it is there: the invite
          code comes a moment after the session. */}
      <header className="min-h-15 shrink-0 px-5 pt-2">
        <Hint label={title} overflowOnly>
          <ScreenTitle data-name className="mb-1 truncate">{title}</ScreenTitle>
        </Hint>
        {hosting ? (
          <Reach
            line={ticket ? (line ?? reachLine(ticket)) : null}
            notes={ticket ? relayExtraLines(relayStatus, line, relayState?.info) : []}
            listing={
              listChoices.length > 0
                ? {
                    relays: listChoices,
                    note: `${hostVisibleText(working, hiddenRelays)}. ${hostListNote(working, hiddenRelays, !!hostPass)}`,
                  }
                : undefined
            }
          />
        ) : (
          <Turns>
            {state.nofx ? (
              <Fold key="nofx">
                <p className="flex items-baseline gap-2 text-[13px] leading-5 text-muted-foreground">
                  <Hint label={t("nofxSub")} overflowOnly>
                    <span className="min-w-0 truncate">{t("nofxSub")}</span>
                  </Hint>
                  {/* Leaves and rejoins the same session with plugins: a trust
                      question, asked again here. */}
                  <button
                    type="button"
                    onClick={() => setConfirmPlugins(true)}
                    className={TEXT_BUTTON}
                  >
                    {t("loadPlugins")}
                  </button>
                </p>
              </Fold>
            ) : (
              !loading &&
              host?.name && (
                <Fold key="host">
                  <Hint label={t("sessionOf", { name: host.name })} overflowOnly>
                    <p className="truncate text-[13px] leading-5 text-muted-foreground">
                      {t("sessionOf", { name: host.name })}
                    </p>
                  </Hint>
                </Fold>
              )
            )}
            {loading && (
              <Fold key="loading">
                <LoadingStrip state={state} />
              </Fold>
            )}
          </Turns>
        )}
      </header>

      <FadeScroll fit className="gap-[18px] pt-[18px] pb-1">
        <section className="shrink-0">
          <HintProvider delay={ROSTER_DELAY}>
            <Group role="list" aria-label={t("peopleList")}>
              {/* Animate later roster changes, but not the initial peer list. */}
              <Turns>
                {state.peers.map((p) => (
                  <ListSlot key={p.id}>
                    <PeerRow
                      peer={p}
                      peers={state.peers}
                      hosting={hosting}
                      flash={flashPeers.includes(p.id)}
                      port={port}
                      following={!!self?.follow && self.follow === p.id}
                      going={going.includes(p.id)}
                      onKick={hosting ? () => kick(p) : undefined}
                      onBan={hosting ? () => setBanTarget(p) : undefined}
                    />
                  </ListSlot>
                ))}
              </Turns>
              <Turns>
                {hosting && alone && (
                  <SeatRow
                    key="seat"
                    text={t(ticket ? "seatInvite" : "seatEmpty")}
                    onInvite={ticket ? copyInvite : undefined}
                  />
                )}
              </Turns>
            </Group>
          </HintProvider>
        </section>

        {hosting && <BanList bans={state.bans ?? []} port={port} gap={18} />}
      </FadeScroll>

      {/* Not in the list: with many people it would be out of sight, and what is
          unread with it. */}
      {(showChat || showNotes || chat?.host_old) && (
        <div className="flex shrink-0 flex-col gap-[18px] px-4 pt-3.5">
          {(showChat || showNotes) && (
            <Group>
              {showChat && <ChatRow chat={chat} onOpen={() => onOpenTalk("chat")} />}
              {showNotes && <NotesRow notes={notes} onOpen={() => onOpenTalk("notes")} />}
            </Group>
          )}
          {chat?.host_old && <p className="px-1 text-[12px] text-muted-foreground">{t("hostOlderVersion")}</p>}
        </div>
      )}

      <div className="mt-auto shrink-0 pt-1">
        <AnimatePresence initial={false}>
          {ticket && reveal && (
            <Fold key="link">
              <div className="px-4 pt-2">
                <InviteLink ticket={ticket} />
              </div>
            </Fold>
          )}
        </AnimatePresence>
        <div role="status">
          <AnimatePresence initial={false}>
            {going.length > 0 && port != null && (
              <Fold key="going">
                <div className="flex px-4 pt-3">
                  <UndoLine
                    text={
                      goingOne
                        ? t("kickSoon", { name: displayName(goingOne) })
                        : t("kickSoonMany", { count: going.length })
                    }
                    onUndo={() => undoKicks(port)}
                  />
                </div>
              </Fold>
            )}
          </AnimatePresence>
        </div>
        {!!hostPass && <HostPassword pass={hostPass} />}
        {/* Toasts appear at the top and never cover it. */}
        <BottomBar>
          {/* Always in this place and never wider: ending is not what the
              screen is for. */}
          <Button variant="secondary" className="min-w-[38%] px-2" onClick={requestLeave}>
            {hosting ? t("stopHosting") : t("leaveSession")}
          </Button>
          {/* The link comes a moment after the session: its place waits for it. */}
          {hosting && (
            <div data-carry className="flex min-w-0 flex-1">
              <AnimatePresence initial={false}>
                {ticket && (
                  <InviteButton
                    key="invite"
                    ticket={ticket}
                    session={state.session}
                    lead={alone}
                    copied={copied}
                    onCopy={copyInvite}
                  />
                )}
              </AnimatePresence>
            </div>
          )}
        </BottomBar>
      </div>

      <Dialog open={banTarget !== null} onOpenChange={(o) => !o && setBanTarget(null)}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>{t("banTitle", { name: banName })}</DialogTitle>
            <DialogDescription>{t("banBody", { name: banName })}</DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="secondary" onClick={() => setBanTarget(null)}>
              {t("cancel")}
            </Button>
            <Button variant="destructive" onClick={ban}>
              {t("banConfirm")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      <Dialog open={confirmPlugins} onOpenChange={setConfirmPlugins}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>{t("loadPluginsTitle")}</DialogTitle>
            <DialogDescription>{t("loadPluginsBody")}</DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="secondary" onClick={() => setConfirmPlugins(false)}>
              {t("cancel")}
            </Button>
            <Button onClick={loadPlugins}>{t("loadPlugins")}</Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      <Dialog open={confirmIncomplete} onOpenChange={setConfirmIncomplete}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>{t(sending ? "leaveSendingTitle" : "leaveArrivingTitle")}</DialogTitle>
            <DialogDescription>{t(sending ? "leaveSendingBody" : "leaveArrivingBody")}</DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="secondary" onClick={() => setConfirmIncomplete(false)}>
              {t("cancel")}
            </Button>
            <Button variant="destructive" onClick={leave}>
              {t("leaveAnyway")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>

      <Dialog open={confirmStop} onOpenChange={setConfirmStop}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>{t("stopHostingTitle")}</DialogTitle>
            <DialogDescription>
              {t("stopHostingBody", { count: others })}
              {(state.waiting_media ?? 0) > 0 && ` ${t("stopHostingArriving")}`}
            </DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="secondary" onClick={() => setConfirmStop(false)}>
              {t("cancel")}
            </Button>
            <Button variant="destructive" onClick={leave}>
              {t("stopHosting")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
