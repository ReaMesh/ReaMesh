import { useEffect, useState } from "react";
import { AnimatePresence, motion, useAnimate } from "motion/react";
import { Ban, Copy, Ellipsis, Eye, EyeOff, LocateFixed, Upload, UserX } from "lucide-react";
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
import { Menu, MenuContent, MenuItem, MenuSeparator, MenuTrigger } from "@/components/ui/menu";
import { BanList } from "@/components/BanList";
import { Divider, Group, SectionLabel } from "@/components/Group";
import { Hint, HintProvider, ROSTER_DELAY } from "@/components/Hint";
import { HostCrown } from "@/components/HostCrown";
import { ListSlot } from "@/components/ListSlot";
import { useSlowLink } from "@/components/LinkNotice";
import { PeerAvatar } from "@/components/PeerAvatar";
import { RelayListingLine } from "@/components/RelayListing";
import { DrawnCheck, SwapIcon, SwapText } from "@/components/Swap";
import { TrackLabel } from "@/components/TrackLabel";
import { send, useConnections } from "@/lib/connection";
import { forgetHostPass, getHostPass } from "@/lib/hostPass";
import { t } from "@/lib/i18n";
import { isMac } from "@/lib/platform";
import { hostListNote, hostVisibleText, listRelays, useHiddenRelays } from "@/lib/relayLists";
import type { RelayCode } from "@/lib/relay";
import { useRelays } from "@/lib/relays";
import { ticketAddrs, ticketReach } from "@/lib/ticket";
import { relayAbout } from "@/lib/relays";
import { noticeApplies, noticeLine, relayNotes, type RelayAbout } from "@/lib/relayInfo";
import { displayName, nameNumber, type ExtState, type Peer, type RelayStatus } from "@/lib/types";
import { cn, focusRing } from "@/lib/utils";

/** What someone else is doing right now, as one line of text, most urgent
 *  first. Your own row has none: who follows you is said at their row. */
function PeerMeta({
  peer,
  peers,
  hosting,
  following,
}: {
  peer: Peer;
  peers: Peer[];
  hosting: boolean;
  following: boolean;
}) {
  // The link that matters: a guest's to the host, the host's to each guest.
  const rtt = !peer.is_self && (hosting || peer.is_owner) ? (peer.rtt ?? 0) : 0;
  const slow = useSlowLink(rtt);
  if (peer.is_self) return null;

  let text = "";
  let tone = "text-muted-foreground";
  let title: string | undefined;
  if (peer.frozen) {
    text = t("reaperNotResponding");
    tone = "text-amber-500";
    title = t("reaperNotRespondingPeer");
  } else if (slow) {
    text = t("slowLink");
    tone = "text-amber-500";
    title = t("slowLinkRtt", { ms: Math.round(rtt) });
  } else if (following) {
    text = t("followingShort");
    tone = "text-found";
  } else if (peer.follow) {
    const target = peers.find((p) => p.id === peer.follow);
    if (target) {
      text = target.is_self ? t("followsYou") : t("followsName", { name: displayName(target) });
      if (target.is_self) tone = "text-found";
    }
  }
  if (!text && peer.view) text = t("viewOnly");
  // Least urgent, and only once a relay was involved.
  if (!text && (hosting || peer.is_owner)) {
    if (peer.link === "relay" && peer.relay_only) {
      text = t("relayOnlyLink");
      title = t("relayOnlyLinkHint");
    } else if (peer.link === "relay") text = t("viaRelay");
    else if (peer.link === "direct") text = t("directLink");
  }
  if (!text) return null;
  return (
    <Hint label={title}>
      <p className={cn("truncate text-[12px]", tone)}>
        {text}
      </p>
    </Hint>
  );
}

// Forward the ref so popLayout can measure and remove an exiting row from flow.
function PeerRow({
  ref,
  peer,
  peers,
  hosting,
  flash,
  port,
  following,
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
  // Briefly tint peers who joined while the window was unfocused.
  const [flashScope, animateFlash] = useAnimate();
  useEffect(() => {
    if (!flash || !flashScope.current) return;
    const tint = /^#[0-9a-fA-F]{6}$/.test(peer.color)
      ? [`${peer.color}40`, `${peer.color}00`]
      : ["rgba(255,255,255,0.12)", "rgba(255,255,255,0)"];
    animateFlash(flashScope.current, { backgroundColor: tint }, { duration: 2, ease: "easeOut" });
  }, [flash, peer.color, flashScope, animateFlash]);
  return (
    <motion.div
      ref={ref}
      layout="position"
      initial={{ opacity: 0 }}
      animate={{ opacity: 1 }}
      exit={{ opacity: 0 }}
      transition={{ duration: 0.2, ease: "easeOut" }}
      onClick={clickable ? reveal : undefined}
      className={cn(
        "relative flex min-h-[52px] items-center gap-3 px-3 py-2",
        clickable && "cursor-pointer transition-colors hover:bg-white/[0.03]",
      )}
    >
      <span ref={flashScope} aria-hidden className="pointer-events-none absolute inset-0" />
      {/* Not on the whole row: the actions on the right have nothing to do with it. */}
      <Hint label={clickable ? t("revealPeerTrack", { name }) : undefined}>
        <div className="flex min-w-0 flex-1 items-center gap-3">
          <PeerAvatar peer={peer} />
          <div className="flex min-w-0 flex-1 flex-col gap-px">
            <div className="flex min-w-0 items-baseline gap-1.5">
              <span className="truncate text-[13px] font-semibold">{name}</span>
              {number != null && (
                <span className="shrink-0 text-[13px] font-semibold text-muted-foreground tabular-nums">
                  {number}
                </span>
              )}
              {peer.is_self && (
                <span className="shrink-0 text-[12px] text-muted-foreground">{t("youBadge")}</span>
              )}
              {peer.is_owner && <HostCrown />}
            </div>
            <PeerMeta peer={peer} peers={peers} hosting={hosting} following={following} />
          </div>
        </div>
      </Hint>
      {/* The track as plain text, right-aligned in one column; your own row
          keeps the menu's width empty so it lines up too. */}
      <div
        className="flex shrink-0 items-center gap-3"
        onClick={(e) => e.stopPropagation()}
        onKeyDown={(e) => e.stopPropagation()}
      >
        <TrackLabel track={peer.track} name={peer.track_name} />
        {peer.is_self ? (
          <span aria-hidden="true" className="w-7 shrink-0" />
        ) : (
          <Menu>
            <MenuTrigger asChild>
              <button
                type="button"
                aria-label={t("actionsFor", { name })}
                className={cn(
                  "grid size-7 place-items-center rounded-md text-muted-foreground transition-colors hover:bg-white/[0.07] hover:text-foreground data-[state=open]:bg-white/[0.07]",
                  focusRing,
                )}
              >
                <Ellipsis className="size-4" aria-hidden="true" />
              </button>
            </MenuTrigger>
            <MenuContent>
              <MenuItem onSelect={() => follow(!following)}>
                {following ? <EyeOff /> : <Eye />}
                {following ? t("stopFollowing") : t("followAction")}
              </MenuItem>
              <MenuItem disabled={!onTrack} onSelect={reveal}>
                <LocateFixed />
                {t("jumpToTrack")}
              </MenuItem>
              {onKick && onBan && (
                <>
                  <MenuSeparator />
                  <MenuItem onSelect={onKick}>
                    <UserX />
                    {t("kickAction")}
                  </MenuItem>
                  <MenuItem destructive onSelect={onBan}>
                    <Ban />
                    {t("banAction")}
                  </MenuItem>
                </>
              )}
            </MenuContent>
          </Menu>
        )}
      </div>
    </motion.div>
  );
}

// Copy the invite link to the clipboard: the async clipboard API where the
// webview grants it, with the hidden-textarea fallback where it doesn't.
async function copyText(text: string): Promise<boolean> {
  try {
    await navigator.clipboard.writeText(text);
    return true;
  } catch {
    try {
      const ta = document.createElement("textarea");
      ta.value = text;
      ta.style.position = "fixed";
      ta.style.opacity = "0";
      document.body.appendChild(ta);
      ta.select();
      const ok = document.execCommand("copy");
      ta.remove();
      return ok;
    } catch {
      return false;
    }
  }
}

/** A row of the "Invite" group: content on the left, one action on the right. */
function InviteRow({ children, action }: { children: React.ReactNode; action: React.ReactNode }) {
  return (
    <div className="flex min-h-[52px] items-center gap-3 py-2 pr-2 pl-3">
      <div className="min-w-0 flex-1">{children}</div>
      {action}
    </div>
  );
}

// The session's invite code. It lets someone outside mDNS reach (VPN, strict
// LAN) join: opening it takes them straight into their app's join flow,
// pasting it in their Lobby works too. The row names it; the link itself only
// shows when the clipboard refuses it, so it can be copied by hand.
function InviteCode({
  ticket,
  session,
  line,
  notes = [],
  listing,
}: {
  ticket: string;
  /** The session's name, for the share menu's header. */
  session: string;
  line: InviteLine | null;
  notes?: InviteLine[];
  /** Makes the second line open where the session is listed. */
  listing?: { relays: RelayCode[]; note: string };
}) {
  const [copied, setCopied] = useState(false);
  const [reveal, setReveal] = useState(false);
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
      void copyText(ticket).then((ok) => (ok ? setCopied(true) : setReveal(true)));
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [ticket]);
  useEffect(() => {
    if (!copied) return;
    const id = setTimeout(() => setCopied(false), 2500);
    return () => clearTimeout(id);
  }, [copied]);
  return (
    <InviteRow
      action={
        <div className="flex shrink-0 items-center gap-0.5">
          {/* AirDrop, Messages, Mail: the system's share menu, anchored here. */}
          {isMac && (
            <Hint label={t("shareInvite")}>
              <Button
                variant="ghost"
                size="sm"
                aria-label={t("shareInvite")}
                className="size-7 shrink-0 p-0 text-foreground/80"
                onClick={(e) => {
                  const r = e.currentTarget.getBoundingClientRect();
                  const title = session ? t("shareInviteTitle", { name: session }) : t("shareInvite");
                  invoke("share_text", { text: ticket, title, x: r.x, y: r.y, w: r.width, h: r.height }).catch(() => {});
                }}
              >
                <Upload className="size-3.5" aria-hidden="true" />
              </Button>
            </Hint>
          )}
          <Button
            variant="ghost"
            size="sm"
            className="h-7 shrink-0 gap-1.5 px-2.5 text-[12px] text-foreground/80"
            onClick={async () => {
              if (await copyText(ticket)) setCopied(true);
              else setReveal(true);
            }}
          >
            <SwapIcon value={copied ? "check" : "copy"} from={copied ? 0.85 : 0.25} className="size-3.5">
              {copied ? <DrawnCheck className="size-3.5" /> : <Copy className="size-3.5" aria-hidden="true" />}
            </SwapIcon>
            <SwapText value={copied ? "copied" : "copy"}>{copied ? t("copied") : t("copy")}</SwapText>
          </Button>
        </div>
      }
    >
      {reveal ? (
        <input
          readOnly
          autoFocus
          aria-label={t("inviteLink")}
          value={ticket}
          onFocus={(e) => e.currentTarget.select()}
          className="w-full bg-transparent text-[12px] text-foreground/80 outline-none"
        />
      ) : (
        <>
          <Hint label={t("inviteTicketHint")}>
            <p className="truncate text-[13px]">
              {t("inviteCode")}
            </p>
          </Hint>
          {line &&
            (listing ? (
              <RelayListingLine relays={listing.relays} note={listing.note} side="bottom" warn={line.warn}>
                {line.text}
              </RelayListingLine>
            ) : (
              <p
                role="status"
                className={cn("truncate text-[12px]", line.warn ? "text-amber-500" : "text-muted-foreground")}
              >
                {line.text}
              </p>
            ))}
          {notes.map((n) => (
            <p
              key={n.text}
              className={cn("text-pretty text-[12px] leading-snug", n.warn ? "text-amber-500" : "text-muted-foreground")}
            >
              {n.text}
            </p>
          ))}
        </>
      )}
    </InviteRow>
  );
}

/** The invite row's second line. */
type InviteLine = { text: string; warn: boolean };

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
  return ips.length > 0 ? { text: t(REACH_TEXT[ticketReach(ips)]), warn: false } : null;
}

// The password this host set, in case they forget it while a guest is trying
// to join. Re-masks itself so it doesn't sit exposed.
function HostPassword({ pass }: { pass: string }) {
  const [shown, setShown] = useState(false);
  useEffect(() => {
    if (!shown) return;
    const id = setTimeout(() => setShown(false), 6000);
    return () => clearTimeout(id);
  }, [shown]);
  return (
    <InviteRow
      action={
        <Button
          variant="ghost"
          size="sm"
          aria-expanded={shown}
          className="h-7 shrink-0 gap-1.5 px-2.5 text-[12px] text-foreground/80"
          onClick={() => setShown((v) => !v)}
        >
          {shown ? <EyeOff className="size-3.5" aria-hidden="true" /> : <Eye className="size-3.5" aria-hidden="true" />}
          {shown ? t("hide") : t("show")}
        </Button>
      }
    >
      <p className="truncate text-[13px]">{t("password")}</p>
      <p className={cn("truncate text-[12px] text-muted-foreground", shown && "font-mono text-foreground/80")}>
        {shown ? pass : "••••••••"}
      </p>
    </InviteRow>
  );
}

// Progressive join: the project is open, media still streaming in behind it.
// One line and a thin bar under the session name; the edits that snap back
// meanwhile explain themselves in a toast.
function LoadingStrip({ state }: { state: ExtState }) {
  const done = state.done_bytes || 0;
  const total = state.total_bytes || 0;
  const pct = total > 0 ? Math.min(100, Math.floor((done / total) * 100)) : 0;
  return (
    <motion.div
      initial={{ height: 0, opacity: 0 }}
      animate={{ height: "auto", opacity: 1 }}
      exit={{ height: 0, opacity: 0 }}
      transition={{ type: "spring", stiffness: 400, damping: 38 }}
      className="shrink-0 overflow-hidden"
    >
      <div className="flex flex-col gap-1.5 px-5 pt-3">
        <div className="flex justify-between gap-2 text-[12px]">
          <span className="truncate text-foreground/65">{t("loadingMedia")}</span>
          <span className="shrink-0 tabular-nums text-muted-foreground">{pct} %</span>
        </div>
        <div
          className="h-[3px] overflow-hidden rounded-full bg-secondary"
          role="progressbar"
          aria-label={t("loadingMedia")}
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
    </motion.div>
  );
}

export function Session({
  state,
  port,
  flashPeers = [],
}: {
  state: ExtState;
  port: number | null;
  /** Peers to highlight once after the user returns to the window. */
  flashPeers?: string[];
}) {
  const hosting = state.mode === "hosting";
  const { instances } = useConnections();
  const relayState = instances.find((i) => i.port === port)?.relay;
  const relayStatus = relayState?.status ?? [];
  const relays = useRelays();
  const listChoices = listRelays(relays, relayState?.lists ?? {});
  const hiddenRelays = useHiddenRelays();
  const [confirmStop, setConfirmStop] = useState(false);
  // Guest the host is about to block (the confirm dialog's subject).
  const [banTarget, setBanTarget] = useState<Peer | null>(null);
  const kick = (p: Peer) => send({ cmd: "kick", peer_id: p.id }, port ?? undefined);
  const ban = () => {
    if (banTarget) send({ cmd: "ban", peer_id: banTarget.id }, port ?? undefined);
    setBanTarget(null);
  };
  // Drop the confirm if its subject leaves on their own meanwhile.
  useEffect(() => {
    if (banTarget && !state.peers.some((p) => p.id === banTarget.id)) setBanTarget(null);
  }, [banTarget, state.peers]);
  const others = state.peers.length - 1;
  const hostPass = hosting ? getHostPass(port) : "";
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
  const loading = !hosting && !!state.loading;
  const banName = banTarget ? displayName(banTarget) : "";

  return (
    <div className="flex min-h-0 flex-1 flex-col">
      {/* The name, and nothing that the list or the button below already
          say: the role is in the button, the host is in the list. */}
      <header className="flex shrink-0 flex-col gap-1 px-5 pt-1">
        <h2 className="truncate text-[21px] leading-tight font-semibold tracking-[-0.015em]">
          {state.session || t("sessionFallback")}
        </h2>
        {state.nofx && (
          <p className="flex items-baseline gap-2 text-[12px] text-muted-foreground">
            <span className="min-w-0 truncate">{t("nofxSub")}</span>
            {/* Leaves and rejoins the same session with plugins: a trust
                question, asked again here. */}
            <button
              type="button"
              onClick={() => setConfirmPlugins(true)}
              className={cn(
                "shrink-0 rounded font-medium text-foreground/80 transition-colors hover:text-foreground",
                focusRing,
              )}
            >
              {t("loadPlugins")}
            </button>
          </p>
        )}
      </header>

      <AnimatePresence initial={false}>
        {loading && <LoadingStrip key="loading" state={state} />}
      </AnimatePresence>

      <div className="scroll-slim flex min-h-0 flex-1 flex-col gap-3.5 overflow-y-auto px-4 pt-3.5 pb-1">
        <section className="flex shrink-0 flex-col gap-2">
          <SectionLabel>{t("people")}</SectionLabel>
          <HintProvider delay={ROSTER_DELAY}>
            <Group aria-label={t("peopleList")}>
              {/* Animate later roster changes, but not the initial peer list. */}
              <AnimatePresence initial={false}>
                {state.peers.map((p, i) => (
                  <ListSlot key={p.id}>
                    {i > 0 && <Divider />}
                    <PeerRow
                      peer={p}
                      peers={state.peers}
                      hosting={hosting}
                      flash={flashPeers.includes(p.id)}
                      port={port}
                      following={!!self?.follow && self.follow === p.id}
                      onKick={hosting ? () => kick(p) : undefined}
                      onBan={hosting ? () => setBanTarget(p) : undefined}
                    />
                  </ListSlot>
                ))}
              </AnimatePresence>
            </Group>
          </HintProvider>
        </section>

        {hosting && (!!state.ticket || !!hostPass) && (
          <section className="flex shrink-0 flex-col gap-2">
            <SectionLabel>{t("invite")}</SectionLabel>
            <Group>
              {!!state.ticket && (
                <InviteCode
                  ticket={state.ticket}
                  session={state.session}
                  line={relayLine(relayStatus) ?? reachLine(state.ticket)}
                  notes={relayExtraLines(relayStatus, relayLine(relayStatus), relayState?.info)}
                  listing={
                    listChoices.length > 0
                      ? {
                          relays: listChoices,
                          note: `${hostVisibleText(listChoices, hiddenRelays)}. ${hostListNote(listChoices, hiddenRelays, !!hostPass)}`,
                        }
                      : undefined
                  }
                />
              )}
              {!!state.ticket && !!hostPass && <Divider inset={false} />}
              {!!hostPass && <HostPassword pass={hostPass} />}
            </Group>
          </section>
        )}

        {hosting && <BanList bans={state.bans ?? []} port={port} gap={14} />}
      </div>

      {/* One anchored action; toasts appear at the top and never cover it. */}
      <footer className="flex shrink-0 px-4 pt-3 pb-4">
        <Button variant="secondary" className="h-9 flex-1" onClick={requestLeave}>
          {hosting ? t("stopHosting") : t("leaveSession")}
        </Button>
      </footer>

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
            <Button onClick={leave}>{t("leaveAnyway")}</Button>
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
            <Button onClick={leave}>{t("stopHosting")}</Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
