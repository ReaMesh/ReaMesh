import { Fragment, useEffect, useId, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { AnimatePresence, motion, useAnimate, useReducedMotion } from "motion/react";
import { Bluetooth, Check, LockKeyhole, Megaphone, Star, Ticket, TriangleAlert, X } from "lucide-react";
import { invoke } from "@tauri-apps/api/core";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { openUrl, revealItemInDir } from "@tauri-apps/plugin-opener";
import { Button } from "@/components/ui/button";
import {
  Dialog,
  DialogContent,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from "@/components/ui/dialog";
import { Input } from "@/components/ui/input";
import { PasswordInput } from "@/components/PasswordInput";
import { ArcRing } from "@/components/ArcRing";
import { BanList } from "@/components/BanList";
import { Divider, Group, ScreenTitle, SectionLabel } from "@/components/Group";
import { EmptySeat, HostFace } from "@/components/PeerAvatar";
import { FadeScroll } from "@/components/FadeScroll";
import { ProfileFields } from "@/components/ProfileEditor";
import { FirewallBlocked } from "@/components/FirewallNotice";
import { ListSlot } from "@/components/ListSlot";
import { DrawnCheck, SwapIcon, SwapText } from "@/components/Swap";
import { ChatRow, NotesButton } from "@/components/TalkRows";
import { Hint } from "@/components/Hint";
import { RelayListingLine } from "@/components/RelayListing";
import { FOUND_COLOR, inkFor } from "@/lib/colors";
import { send, useActiveInstance } from "@/lib/connection";
import { usingKeys } from "@/lib/focus";
import { focusPast } from "@/lib/focusNext";
import { stageHostPass } from "@/lib/hostPass";
import { offerInvite, takeInvite, useInviteSeq } from "@/lib/invite";
import { readInvite } from "@/lib/inviteText";
import { askToJoin, justLeft } from "@/lib/joinAsk";
import {
  hostListNote,
  hostVisibleText,
  listRelays,
  relaySections,
  useHiddenRelays,
  useRelayWatch,
  viaNames,
  workingRelays,
  type RelayRow,
  type RelaySection,
} from "@/lib/relayLists";
import { familiarFirst } from "@/lib/knownHosts";
import { formatBytes } from "@/lib/format";
import { t } from "@/lib/i18n";
import { parseRelayCode, relayHost } from "@/lib/relay";
import { offerRelayLink } from "@/lib/relayLink";
import { noticeActive, noticeApplies, noticeWhen, type RelayAbout } from "@/lib/relayInfo";
import { relayAbout, useRelays } from "@/lib/relays";
import { localizeLogEntry, reconnectingText } from "@/lib/log";
import { shownUnsent, type ChatFrame } from "@/lib/chat";
import { keepLobbyTyped, lobbyTyped, type LobbyTyped } from "@/lib/lobbyTyped";
import type { NotesFrame } from "@/lib/notes";
import {
  hideChat,
  isCalmEnd,
  lastChatShows,
  setLastSession,
  useHiddenChat,
  useLastSession,
  wayBack,
  type LastSession,
} from "@/lib/lastSession";
import { REPO_URL, finishStarAsk, starAskDue, useStarAsk } from "@/lib/starAsk";
import {
  copyDirName,
  copyPercent,
  folderName,
  refreshLinkedCopies,
  saveCopyAs,
  useLinkedCopies,
  useRunningCopy,
  useSavedAs,
} from "@/lib/savedCopies";
import { getProfile, useProfile } from "@/lib/profile";
import { nearbyBlocked, setNearby, useNearby } from "@/lib/nearby";
import { openSettings } from "@/lib/settingsTab";
import { showTailscaleSteps } from "@/lib/tailscale";
import { decodeTicket, ticketAddrs, ticketReach } from "@/lib/ticket";
import { initials, type ExtState, type LogEntry, type SessionAd } from "@/lib/types";
import { checkForUpdate, restartToUpdate, useUpdate } from "@/lib/updater";
import { protoSkew } from "@/lib/version";
import { isMac, isWindows, revealLabel } from "@/lib/platform";
import { cn, focusRing, focusRingInset, hitArea } from "@/lib/utils";

/// Shortest passphrase accepted by the host form. This is only a minimum for
/// avoiding misleadingly weak protected sessions, not a security guarantee.
const MIN_PASSPHRASE = 3;

/// Deadline for a passphrase pre-check.
///
/// The extension has one probe slot, so a later check can replace an earlier
/// one. The deadline also covers stale sessions and rejected invite links.
const CHECK_TIMEOUT_MS = 12_000;
/// Ticket checks legitimately take longer: the extension is dialing a host that
/// may be across a VPN, and only fast-fails after its own connect timeout.
const TICKET_CHECK_TIMEOUT_MS = 35_000;
/// Until then the ring on the button says enough; after it the card says what it
/// waits for, and lets go of it.
const CHECK_SLOW_MS = 3_000;

/** What a relay section's rows count as already there when the Lobby opens. */
const RELAY_FIRST_ANSWER_MS = 6000;

/** The spring the Lobby's cards unfold on, the one the invite card always had:
 *  no hard start, no overshoot, settled after about 0.3 s. */
const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;

/** A section folded away, and back. The gap above it (`gap-[18px]`) folds with
 *  it, so nothing below jumps when it finally goes. */
const AWAY = { height: 0, marginTop: -18, opacity: 0, filter: "blur(4px)" };
const HERE = { height: "auto", marginTop: 0, opacity: 1, filter: "blur(0px)" };

/** The small text buttons under the list. */
const quietLink = cn(
  "inline-flex min-w-0 items-center gap-1.5 rounded px-1 py-0.5 text-[12px] font-medium text-muted-foreground transition-colors hover:text-foreground",
  hitArea,
  focusRingInset,
);

/** Around a field whose content was refused, also while it has the focus. */
const refused = "ring-1 ring-red-500/70 aria-invalid:ring-red-500/70 dark:aria-invalid:ring-red-500/70";

type CheckOutcome = "ok" | "bad" | "banned" | "version" | "unverified" | "unknown";
type CheckError = "" | Exclude<CheckOutcome, "ok">;

/** Inline text under the passphrase field for a failed check. */
function checkErrorText(error: CheckError): string {
  if (error === "bad") return t("wrongPassword");
  if (error === "banned") return t("bannedFromSession");
  if (error === "version") return t("hostOtherVersion");
  if (error === "unverified") return t("hostUnverified");
  return t("checkNoAnswer");
}

/** How far the link of a host that doesn't answer carries, when that may be why:
 *  only through the host's network, or also over Tailscale. */
function linkReach(link: string): "lan" | "tailscale" | null {
  const ips = ticketAddrs(link)?.ips ?? [];
  if (!ips.length || decodeTicket(link)?.relays) return null;
  const reach = ticketReach(ips);
  return reach === "public" ? null : reach === "lan" ? "lan" : "tailscale";
}

/** Ends the check that is running. The extension only does one at a time: the card that
 *  asks next takes it over, and the one before is simply no longer waiting. */
let endCheck: (() => void) | null = null;

interface Check {
  checking: boolean;
  /** It takes longer than usual. */
  slow: boolean;
  begin: () => void;
  cancel: () => void;
}

/** Run a passphrase pre-check until it answers, is replaced or cancelled, or times out. */
function usePassphraseCheck(
  sid: string | undefined,
  probe: ExtState["probe"],
  timeoutMs: number,
  onResult: (outcome: CheckOutcome) => void,
): Check {
  const [checking, setChecking] = useState(false);
  const [slow, setSlow] = useState(false);
  // Ignore old results until this check reports that it is in flight.
  const sawPending = useRef(false);
  const cb = useRef(onResult);
  cb.current = onResult;

  const end = useRef(() => {
    setChecking(false);
    setSlow(false);
    if (endCheck === end.current) endCheck = null;
  });
  const finish = (outcome: CheckOutcome) => {
    end.current();
    cb.current(outcome);
  };

  useEffect(() => {
    if (!checking) return;
    if (!sid) return;
    if (probe?.session_id !== sid) {
      // Another check replaced this probe, so its answer will never arrive.
      if (sawPending.current) end.current();
      return;
    }
    if (probe.ok === null || probe.ok === undefined) {
      sawPending.current = true; // fresh check is in flight
      return;
    }
    if (!sawPending.current) return; // ignore a stale prior result
    // Only a refused token is a wrong passphrase; a host that never answered
    // (timeout, unreachable, gone) must not be reported as one. A blocked
    // device gets its own answer, whatever it typed.
    finish(
      probe.ok
        ? "ok"
        : probe.reason === "rejected"
          ? "bad"
          : probe.reason === "banned"
            ? "banned"
            : probe.reason === "version"
              ? "version"
              : probe.reason === "unverified"
                ? "unverified"
                : "unknown",
    );
  }, [probe, checking, sid]); // eslint-disable-line react-hooks/exhaustive-deps

  useEffect(() => {
    if (!checking) return;
    const late = setTimeout(() => setSlow(true), CHECK_SLOW_MS);
    const over = setTimeout(() => finish("unknown"), timeoutMs);
    return () => {
      clearTimeout(late);
      clearTimeout(over);
    };
  }, [checking, timeoutMs]); // eslint-disable-line react-hooks/exhaustive-deps

  return {
    checking,
    slow,
    begin: () => {
      endCheck?.();
      endCheck = end.current;
      sawPending.current = false;
      setChecking(true);
    },
    cancel: end.current,
  };
}

/** Something typed here that a trip to another screen doesn't lose. */
function useTyped<K extends keyof LobbyTyped>(port: number | null, what: K) {
  const [value, setValue] = useState(() => lobbyTyped(port)[what]);
  const type = (next: LobbyTyped[K]) => {
    keepLobbyTyped(port, { [what]: next });
    setValue(next);
  };
  return [value, type] as const;
}

// Read the clipboard for the Paste button. Returns "" if the webview denies
// clipboard read (the user can still paste with the keyboard).
async function readClipboard(): Promise<string> {
  try {
    return (await navigator.clipboard.readText()) ?? "";
  } catch {
    return "";
  }
}

// Shake rejected passphrases without remounting or moving focus: one short,
// tight swing that overshoots once on the way back.
function useShake() {
  const [scope, animate] = useAnimate();
  const reduce = useReducedMotion();
  const shake = () => {
    if (reduce || !scope.current) return;
    animate(
      scope.current,
      { x: [0, 6, -6, 4, 0] },
      { duration: 0.28, times: [0, 0.2857, 0.5714, 0.7857, 1], ease: [0.22, 1, 0.36, 1] },
    );
  };
  return { scope, shake };
}

/** The small red "wrong password" line, coming into focus out of a slight blur. It goes
 *  into a `role="status"` that is there before it: only what appears in one is read out. */
function ErrorLine({ children }: { children: React.ReactNode }) {
  const reduce = useReducedMotion();
  return (
    <motion.p
      initial={reduce ? { opacity: 0 } : { opacity: 0, y: -4, filter: "blur(4px)" }}
      animate={{ opacity: 1, y: 0, filter: "blur(0px)" }}
      transition={{ duration: 0.2, ease: "easeOut", delay: reduce ? 0 : 0.06 }}
      className="text-[12px] text-pretty text-red-400"
    >
      {children}
    </motion.p>
  );
}

/** The same place while the host takes its time. */
function Contacting() {
  return (
    <div className="flex items-center gap-1.5 text-[12px] text-muted-foreground">
      <Waiting />
      {t("contactingHost")}
    </div>
  );
}

/** Opens room for an error line on the fold spring before the line arrives,
 *  and closes it again when the error clears, so the card around it grows and
 *  shrinks instead of jumping. `gap` is the space above the line. */
function ErrorFold({ children, gap }: { children: React.ReactNode; gap: string }) {
  return (
    <AnimatePresence initial={false}>
      {children && (
        <motion.div
          key="error"
          initial={{ height: 0 }}
          animate={{ height: "auto" }}
          exit={{ height: 0, opacity: 0 }}
          transition={FOLD}
          className="overflow-hidden"
        >
          <div className={gap}>{children}</div>
        </motion.div>
      )}
    </AnimatePresence>
  );
}

/** The small X of what can be put away. */
function CloseButton({ className, ...props }: React.ComponentProps<"button">) {
  return (
    <button
      type="button"
      aria-label={t("close")}
      className={cn(
        "grid size-5 shrink-0 place-items-center rounded text-muted-foreground transition-colors hover:bg-secondary hover:text-foreground",
        hitArea,
        focusRingInset,
        className,
      )}
      {...props}
    >
      <X className="size-3.5" aria-hidden="true" />
    </button>
  );
}

/** The same at the end of a section's label, lowered from the baseline of its
 *  text to the middle of it, and never making the line taller. `of` is that label. */
function SectionClose({ of, onClick }: { of: string; onClick: React.MouseEventHandler<HTMLButtonElement> }) {
  return (
    <CloseButton
      className="-mt-1.5 -mb-0.5 translate-y-[2.5px]"
      aria-label={`${t("close")}: ${of}`}
      onClick={onClick}
    />
  );
}

/** Add accessible text to the otherwise decorative lock icon. */
function LockIcon() {
  return (
    <Hint label={t("passwordProtected")}>
      <span className="flex shrink-0 items-center">
        <LockKeyhole className="size-3.5 text-muted-foreground" aria-hidden="true" />
        <span className="sr-only">{t("passwordProtected")}</span>
      </span>
    </Hint>
  );
}

/** The app's waiting ring, as tall as a label. */
function Waiting() {
  return (
    <span aria-hidden="true" className="relative block size-3.5 shrink-0">
      <ArcRing size={14} radius={5.5} strokeWidth={1.6} spinning color="currentColor" track={false} />
    </span>
  );
}

/** Keep the button's accessible name while its visible label becomes a spinner.
 *  The two trade places with the same blur crossfade as the copy buttons. Busy it takes
 *  no clicks, but isn't disabled: that would take the keyboard's focus away. */
function PendingButton({
  busy,
  label,
  spoken = label,
  className,
  onClick,
  ...rest
}: React.ComponentProps<typeof Button> & {
  busy: boolean;
  label: string;
  /** The label with what it is about, where several say the same. */
  spoken?: string;
}) {
  return (
    <Button
      {...rest}
      aria-label={spoken}
      aria-busy={busy || undefined}
      aria-disabled={busy || undefined}
      className={cn("aria-disabled:pointer-events-none aria-disabled:opacity-50", className)}
      onClick={busy ? undefined : onClick}
    >
      <SwapText value={busy ? "busy" : label}>{busy ? <Waiting /> : label}</SwapText>
    </Button>
  );
}

/** Join, then its ring, and after a while the way out of the waiting. */
function JoinButton({
  check,
  name,
  label = t("join"),
  variant = "secondary",
  disabled,
  onClick,
  ...rest
}: Omit<React.ComponentProps<typeof PendingButton>, "busy" | "label" | "spoken"> & {
  check: Check;
  /** The session's. */
  name: string;
  label?: string;
}) {
  const { checking, slow, cancel } = check;
  return (
    <PendingButton
      {...rest}
      variant={slow ? "secondary" : variant}
      disabled={disabled && !checking}
      busy={checking && !slow}
      label={slow ? t("cancel") : label}
      spoken={`${slow ? t("cancel") : label}: ${name}`}
      onClick={slow ? cancel : onClick}
    />
  );
}

/** Animates its own height when what is inside changes size (a pasted code
 *  turning into its session, an error line), on the same spring. `loose` leaves
 *  room around it for the focus ring of what reaches its edge. Clipped, not
 *  hidden: a field that takes the focus would scroll a hidden box. */
function AutoHeight({ children, loose }: { children: React.ReactNode; loose?: boolean }) {
  const inner = useRef<HTMLDivElement>(null);
  const [height, setHeight] = useState<number | "auto">("auto");
  useLayoutEffect(() => {
    const el = inner.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setHeight(el.offsetHeight));
    ro.observe(el);
    return () => ro.disconnect();
  }, []);
  return (
    <motion.div
      initial={false}
      animate={{ height }}
      transition={FOLD}
      className={cn("overflow-clip", loose && "-m-1")}
    >
      <div ref={inner} className={cn("relative", loose && "p-1")}>
        {children}
      </div>
    </motion.div>
  );
}

/** `autoFocus` for a field that is still unfolding: taking the focus the normal
 *  way scrolls its half-open row, which then slides about while it opens. */
const focusInPlace = (el: HTMLInputElement | null) => el?.focus({ preventScroll: true });

/** Keeps what was just opened in view while it grows: its field unfolds, a
 *  pasted code turns into a session with a password, a refusal adds a line. */
function useReveal(on: boolean) {
  const ref = useRef<HTMLDivElement>(null);
  const reduce = useReducedMotion();
  useEffect(() => {
    const el = ref.current;
    if (!on || !el) return;
    let height = 0;
    const ro = new ResizeObserver(() => {
      const grew = el.offsetHeight > height;
      height = el.offsetHeight;
      if (grew) el.scrollIntoView({ block: "nearest", behavior: reduce ? "auto" : "smooth" });
    });
    ro.observe(el);
    return () => ro.disconnect();
  }, [on]); // eslint-disable-line react-hooks/exhaustive-deps
  return ref;
}

// Hosting or joining without a name would put a nameless face in everyone
// else's roster. The Host / Join buttons ask the name card to open instead.
const nameAsks = new Set<() => void>();
/** What was pressed before there was a name: it goes on once there is one. */
let afterName: (() => void) | null = null;
/** True (and the name card asked to open) when there is no name yet. */
function needName(then: () => void): boolean {
  afterName = null;
  if (getProfile().name.trim()) return false;
  afterName = then;
  nameAsks.forEach((ask) => ask());
  return true;
}

/** `run` to call later: as it is by then, and not at all once its card is gone. */
function useLater(run: () => void) {
  const now = useRef(run);
  now.current = run;
  const here = useRef(true);
  useEffect(() => {
    here.current = true;
    return () => {
      here.current = false;
    };
  }, []);
  return useRef(() => {
    if (here.current) now.current();
  }).current;
}

/** The screen's head: what this is, and your own face. The face opens your name
 *  and colour under it; a nameless first run opens them unasked, instead of
 *  silently joining as "Guest", and a face that is still missing keeps asking. */
function NameCard() {
  const profile = useProfile();
  const named = profile.name.trim().length > 0;
  // Decided once per visit, so typing the first letter doesn't fold it away.
  const [open, setOpen] = useState(() => !named);
  // Bumped by a Host / Join click without a name: remounts the fields so the
  // name input takes focus again, and shows why the click did nothing else.
  const [asked, setAsked] = useState(0);
  useEffect(() => {
    const ask = () => {
      setOpen(true);
      setAsked((n) => n + 1);
    };
    nameAsks.add(ask);
    return () => {
      nameAsks.delete(ask);
      afterName = null;
    };
  }, []);
  const face = useRef<HTMLButtonElement>(null);
  const shut = () => {
    setOpen(false);
    afterName = null;
  };
  /** From the keyboard: Enter also goes on with what the name was wanted for. */
  const done = (entered: boolean) => {
    if (!named) return;
    const then = afterName;
    face.current?.focus();
    shut();
    if (entered) then?.();
  };
  return (
    <header className="shrink-0 px-4 pt-1.5">
      <div className="flex h-8 items-center justify-between gap-3 px-1">
        <ScreenTitle>{t("lobbyTitle")}</ScreenTitle>
        <Hint label={open || !named ? undefined : t("editProfile")}>
          <button
            ref={face}
            type="button"
            aria-expanded={open}
            onClick={() => (open ? shut() : setOpen(true))}
            className={cn("group flex shrink-0 items-center gap-2 rounded-full", focusRing)}
          >
            <AnimatePresence initial={false}>
              {!named && (
                <motion.span
                  key="ask"
                  initial={{ opacity: 0 }}
                  animate={{ opacity: 1 }}
                  exit={{ opacity: 0 }}
                  transition={{ duration: 0.15 }}
                  className="text-[13px] text-foreground/80 transition-colors group-hover:text-foreground"
                >
                  {t("yourNameTitle")}
                </motion.span>
              )}
            </AnimatePresence>
            {named && (
              <span className="sr-only">
                {profile.name}, {t("editProfile")}
              </span>
            )}
            <span aria-hidden="true" className="relative flex">
              {/* Open, it wears the ring of the chosen colour below. */}
              <span
                className={cn(
                  "absolute -inset-[3.5px] rounded-full border-2 transition-[opacity,scale,border-color] duration-200 ease-out",
                  !named
                    ? "scale-90 border-transparent opacity-0"
                    : open
                      ? "border-foreground/70"
                      : "scale-90 border-muted-foreground/50 opacity-0 group-hover:scale-100 group-hover:opacity-100",
                )}
              />
              <SwapIcon value={named ? "face" : "seat"} from={0.7} className="size-8">
                {named ? (
                  <span
                    className="grid size-8 place-items-center rounded-full text-[13px] font-semibold transition-colors duration-300"
                    style={{ backgroundColor: profile.color, color: inkFor(profile.color) }}
                  >
                    {initials(profile.name)}
                  </span>
                ) : (
                  <EmptySeat className="font-semibold">?</EmptySeat>
                )}
              </SwapIcon>
            </span>
          </button>
        </Hint>
      </div>
      <AnimatePresence initial={false}>
        {open && (
          <motion.div
            key="fields"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={FOLD}
            className="overflow-clip"
          >
            <div className="pt-3">
              <div className="rounded-xl bg-card p-3">
                <ProfileFields key={asked} autoFocus onDone={done} />
                <div role="status">
                  {asked > 0 && !named && (
                    <p className="mt-2.5 px-0.5 text-[12px] text-amber-500">{t("nameFirst")}</p>
                  )}
                </div>
              </div>
            </div>
          </motion.div>
        )}
      </AnimatePresence>
    </header>
  );
}

/** The host's self-reported face. A contested session gets a neutral one: two
 *  devices claim it, so neither name deserves the trust a face implies. */
function HostAvatar({ session, dimmed }: { session: SessionAd; dimmed?: boolean }) {
  return (
    <HostFace
      name={session.contested ? "" : session.owner_name}
      color={session.owner_color}
      className={cn("size-9 text-[13px]", dimmed && "opacity-45")}
    />
  );
}

/** One session, wherever it was found: a face, its name, a line about it, the
 *  way in. What unfolds (the password, a refusal) lines up under the name. */
function SessionRow({
  face,
  name,
  locked,
  dimmed,
  line,
  action,
  children,
}: {
  face: React.ReactNode;
  name: string;
  locked: boolean;
  /** Can't be joined from here: the name steps back a little, still easy to read. */
  dimmed?: boolean;
  line?: React.ReactNode;
  action?: React.ReactNode;
  children?: React.ReactNode;
}) {
  return (
    <div className="flex items-start gap-2.5 px-2.5 py-3">
      {face}
      <div className="flex min-w-0 flex-1 flex-col">
        <div className="flex min-h-9 items-center gap-3">
          <div className="min-w-0 flex-1">
            <div className={cn("flex items-center gap-1.5", dimmed && "text-foreground/70")}>
              <Hint label={name} overflowOnly>
                <span data-name className="truncate text-[14px] leading-5 font-medium">{name}</span>
              </Hint>
              {locked && <LockIcon />}
            </div>
            {line}
          </div>
          {action}
        </div>
        {children}
      </div>
    </div>
  );
}

/** Who hosts it, and how big it is. */
function HostLine({ session }: { session: SessionAd }) {
  return (
    <p className="flex gap-3 text-[12px] tabular-nums text-muted-foreground">
      <Hint
        label={[session.owner_name, session.project_file].filter(Boolean).join("\n")}
        overflowOnly={!session.owner_name}
        className="whitespace-pre-line"
      >
        <span className="truncate">{session.owner_name || session.project_file}</span>
      </Hint>
      {(session.bytes ?? 0) > 0 && (
        <span className="shrink-0">{formatBytes(session.bytes ?? 0)}</span>
      )}
    </p>
  );
}

/** A host on a newer build is the one case in the session list where this
 *  user can do something: fetch the update, then restart into it. One word for
 *  both, the line next to it says what for. Nothing when this channel has nothing
 *  newer. */
function UpdateButton() {
  const update = useUpdate();
  if (update.phase === "current") return null;
  const ready = update.phase === "ready" && update.can_restart;
  return (
    <PendingButton
      size="sm"
      variant="secondary"
      className="min-w-[84px] shrink-0 text-[13px]"
      busy={update.phase === "checking" || update.phase === "downloading"}
      label={t("updateShort")}
      onClick={() => (ready ? restartToUpdate().catch(() => {}) : checkForUpdate())}
    />
  );
}

// The Lobby's "last session" block can ask a session's card to start the normal
// way in: the password if it needs one, then the join screen's question.
const joinAsks = new Map<string, () => void>();

// What the relays this install hosts through announce, before anyone hosts:
// the one moment it can still change a plan. The relays are asked when the
// Lobby opens; their last answer stands in while one can't be reached.

// Closed notices stay closed until the app restarts, never for good: a notice
// that changes (new text or time) is a new one and shows again.
const closedNotices = new Set<string>();

function RelayNotices({ port, info }: { port: number | null; info?: Record<string, RelayAbout> }) {
  const relays = useRelays();
  const [, rerender] = useState(0);
  useEffect(() => {
    if (port !== null && relays.length > 0) send({ cmd: "relay_info" }, port);
  }, [port, relays.length]);
  const lines = relays.flatMap((r) => {
    const notice = relayAbout(info, r.peer)?.notice;
    if (!noticeApplies(notice)) return [];
    const key = `${r.peer}|${notice.from}|${notice.until}|${notice.text}`;
    if (closedNotices.has(key)) return [];
    return [
      {
        key,
        name: r.label || relayHost(r),
        text: notice.text,
        when: noticeWhen(notice),
        active: noticeActive(notice),
      },
    ];
  });
  const close = (key: string) => {
    closedNotices.add(key);
    rerender((n) => n + 1);
  };
  // Quiet while it's only announced; amber once its window has begun. The
  // wrapper hides itself once the last card has folded away.
  return (
    <div className="flex shrink-0 flex-col empty:hidden">
      <AnimatePresence initial={false}>
        {lines.map((l, i) => (
          <motion.div
            key={l.key}
            exit={{ height: 0, opacity: 0, marginTop: 0 }}
            transition={FOLD}
            className={cn("overflow-hidden", i > 0 && "mt-2")}
          >
            <div className="flex gap-2.5 rounded-xl bg-card px-2.5 py-2.5">
              {/* In the column of the faces, so the text lines up with theirs. */}
              <span className="grid w-9 shrink-0 place-items-start justify-center pt-0.5">
                <Megaphone
                  aria-hidden="true"
                  className={cn("size-4", l.active ? "text-amber-500" : "text-muted-foreground")}
                />
              </span>
              <div className="min-w-0 flex-1">
                <Hint label={l.name} overflowOnly>
                  <p className="truncate text-[13px] leading-5 font-medium">{l.name}</p>
                </Hint>
                <p className="text-[12px] leading-normal text-pretty text-muted-foreground">{l.text}</p>
                {l.when && (
                  <p
                    className={cn(
                      "text-[12px] leading-normal",
                      l.active ? "text-amber-500" : "text-muted-foreground",
                    )}
                  >
                    {l.when}
                  </p>
                )}
              </div>
              <CloseButton
                aria-label={`${t("close")}: ${l.name}`}
                onClick={(e) => {
                  focusPast(e.currentTarget.parentElement);
                  close(l.key);
                }}
              />
            </div>
          </motion.div>
        ))}
      </AnimatePresence>
    </div>
  );
}

function SessionCard({
  session,
  probe,
  lobbyMountedAt,
  port,
  relay,
}: {
  session: SessionAd;
  probe?: ExtState["probe"];
  lobbyMountedAt: number;
  /** Found on a relay's list: the way in is that entry's link, not the LAN. */
  relay?: RelayRow;
  /** The instance this card was rendered for. Every command names it
   *  explicitly, so a command can never land on a different REAPER because the
   *  active instance changed between render and click. */
  port: number | null;
}) {
  // Back from the question about it: the password is still in its field.
  const [pass, setPass] = useState(() => {
    const back = justLeft();
    const same = back?.session === session.session_id && back.hostId === session.owner;
    return same && back.code === undefined ? back.pass : "";
  });
  // A protected session looks like an open one until Join is pressed; then
  // its password field unfolds in place and the button moves beside it.
  const [open, setOpen] = useState(!!pass);
  const [error, setError] = useState<CheckError>("");
  const { scope: shakeScope, shake } = useShake();
  // A session discovered while the lobby was already up gets a one-shot
  // found-blue wash so the eye catches it. Cards present when the lobby
  // mounts (or arriving in its first moments) just enter normally.
  const fresh = useRef(Date.now() - lobbyMountedAt > 1500).current;
  // Another build can't be joined: say which side needs the update instead.
  const skew = protoSkew(session.proto);

  // A session on a relay's list is reached like one from an invite link.
  const target = relay ? { ticket: relay.ticket } : { session_id: session.session_id };

  const check = usePassphraseCheck(
    session.session_id,
    probe,
    relay ? TICKET_CHECK_TIMEOUT_MS : CHECK_TIMEOUT_MS,
    (outcome) => {
      if (outcome === "ok") {
        return askToJoin({
          port,
          session: session.session_id,
          name: session.session_name,
          target,
          pass,
          hostId: session.owner,
          hostName: session.contested ? undefined : session.owner_name,
          hostColor: session.owner_color,
          bytes: session.bytes,
          via: relay && { names: viaNames(relay.via), keyLabel: relay.keyLabel },
          preview: probe?.preview,
        });
      }
      // A refused probe for an open session means the host did not answer,
      // unless the host said outright that this device is blocked.
      setError(
        session.auth || outcome === "banned" || outcome === "version" || outcome === "unverified"
          ? outcome
          : "unknown",
      );
      shake();
    },
  );

  // Probe first to verify the passphrase and load the join preview.
  const beginJoin = () => {
    if (check.checking) return;
    if (session.auth && !pass) return;
    if (needName(joinLater)) return;
    setError("");
    check.begin();
    send({ cmd: "check", ...target, passphrase: pass }, port ?? undefined);
  };
  const joinLater = useLater(beginJoin);
  const start = useLater(() => (session.auth && !pass ? setOpen(true) : beginJoin()));
  useEffect(() => {
    const id = session.session_id;
    joinAsks.set(id, start);
    return () => {
      if (joinAsks.get(id) === start) joinAsks.delete(id);
    };
  }, [session.session_id, start]);
  const showField = session.auth && open;
  const revealRef = useReveal(showField);
  // Fold the field away again when it is left empty, unless a check runs or
  // a refusal is still on show.
  const foldIfEmpty = (e: React.FocusEvent<HTMLDivElement>) => {
    if (pass || check.checking || error) return;
    if (e.currentTarget.contains(e.relatedTarget as Node | null)) return;
    setOpen(false);
  };

  // Escape folds the field away under the keyboard: it goes on at Join.
  const backToJoin = useRef(false);
  const status = useId();
  // One button that moves: at the end of the row while the field is folded,
  // beside the field, and as tall, once it opens.
  const joinButton = (besideField: boolean) => (
    <motion.div layoutId={`join-${session.session_id}`} transition={FOLD} className="shrink-0">
      <JoinButton
        ref={(el) => {
          if (!el || besideField || !backToJoin.current) return;
          backToJoin.current = false;
          el.focus({ preventScroll: true });
        }}
        check={check}
        name={session.session_name}
        // Which of the two devices it goes to can't be told.
        label={session.contested ? t("joinContested") : undefined}
        size="sm"
        className={cn("min-w-[84px] text-[13px]", besideField && "h-9")}
        disabled={besideField && !pass}
        onClick={session.auth && !besideField ? () => setOpen(true) : beginJoin}
      />
    </motion.div>
  );

  return (
    <motion.div
      // Position only: a full layout animation scale-tweens the row's
      // contents when the error line below appears, which reads as the row
      // stretching for a moment before the refusal shows.
      // Coming and going is the list slot's job (ListSlot).
      layout="position"
      ref={revealRef}
      className="relative isolate"
    >
      {fresh && (
        // Briefly tint sessions discovered after the lobby opened, behind the
        // face: its colour is who it is.
        <motion.span
          aria-hidden
          className="pointer-events-none absolute inset-0 -z-10"
          initial={{ backgroundColor: `${FOUND_COLOR}33` }}
          animate={{ backgroundColor: `${FOUND_COLOR}00` }}
          transition={{ duration: 0.9, ease: "easeOut", delay: 0.15 }}
        />
      )}
      <SessionRow
        // Another build can't be joined: the face and name step back, the line
        // under them says who has to update.
        face={<HostAvatar session={session} dimmed={skew !== "same"} />}
        dimmed={skew !== "same"}
        name={session.session_name}
        locked={session.auth}
        // One line: who hosts it. A second device claiming the same session
        // takes that line over.
        line={
          session.contested ? (
            <p role="status" className="text-[12px] text-pretty text-amber-500">
              {t("sessionContested")}
            </p>
          ) : skew !== "same" ? (
            <p className="truncate text-[12px] text-muted-foreground">
              {t(skew === "newer" ? "hostNewerVersion" : "hostOlderVersion")}
            </p>
          ) : (
            <HostLine session={session} />
          )
        }
        action={skew === "newer" ? <UpdateButton /> : skew === "same" && !showField && joinButton(false)}
      >
        {/* Always mounted so a failed probe on an open session still gets its
            "no answer" line and the shake. */}
        <div ref={shakeScope} onBlur={foldIfEmpty}>
          <AnimatePresence initial={false}>
            {showField && (
              <motion.div
                key="field"
                initial={{ height: 0 }}
                animate={{ height: "auto" }}
                exit={{ height: 0 }}
                transition={FOLD}
              >
                {/* Only the field is cut off while its row opens, so the button
                    can be seen gliding to its side. */}
                <div className="flex h-full gap-2">
                  <motion.div
                    initial={{ opacity: 0 }}
                    animate={{ opacity: 1 }}
                    exit={{ opacity: 0 }}
                    transition={FOLD}
                    // A pixel of room on the sides keeps the focus ring unclipped.
                    className="-mx-px min-w-0 flex-1 overflow-clip px-px"
                  >
                    <div className="pt-2.5 pb-px">
                      <PasswordInput
                        ref={focusInPlace}
                        value={pass}
                        aria-label={t("passwordFor", { name: session.session_name })}
                        aria-invalid={!!error || undefined}
                        aria-describedby={status}
                        placeholder={t("password")}
                        className={cn("border-0 bg-muted text-[13px]", error && refused)}
                        onChange={(e) => {
                          setPass(e.target.value);
                          setError("");
                        }}
                        onKeyDown={(e) => {
                          if (e.key === "Enter" && pass) beginJoin();
                          if (e.key === "Escape" && !pass && !check.checking) {
                            backToJoin.current = true;
                            setOpen(false);
                          }
                        }}
                      />
                    </div>
                  </motion.div>
                  <div className="pt-2.5">{joinButton(true)}</div>
                </div>
              </motion.div>
            )}
          </AnimatePresence>
          <div role="status" id={status}>
            <ErrorFold gap="pt-1.5">
              {check.slow ? <Contacting /> : error && <ErrorLine>{checkErrorText(error)}</ErrorLine>}
            </ErrorFold>
          </div>
        </div>
      </SessionRow>
    </motion.div>
  );
}

/** How long the typing has to rest before what is there is called no link. */
const JUDGE_AFTER = 800;

// Join hosts that are not discoverable through mDNS through an invite link:
// pasted here, alone or with the message around it (lib/inviteText), or opened
// from a chat/browser (the OS hands it to the app, see lib/invite). A quiet link
// under the list, or the one button of an empty Lobby, that opens in place into a
// section like the ones above it: first the field, then the session it leads to.
function InviteCard({
  text: raw,
  onText: setRaw,
  centered,
  sessions,
  probe,
  port,
}: {
  /** What was typed or pasted so far, null while the section is closed. */
  text: string | null;
  onText: (text: string | null) => void;
  /** Under the empty Lobby's middle: a button instead of the quiet link. */
  centered: boolean;
  sessions: SessionAd[];
  probe?: ExtState["probe"];
  port: number | null;
}) {
  const open = raw !== null;
  const [pass, setPass] = useTyped(port, "invitePass");
  const [error, setError] = useState<CheckError>("");
  const { scope: shakeScope, shake } = useShake();
  const read = readInvite(raw ?? "");
  const ticket = read.kind === "link" ? read.ticket : null;
  const link = read.kind === "link" ? read.link : "";
  const name = ticket?.name || t("sessionFallback");
  // The link names no host, but the check waits for the pinned host's own
  // signed announce, and that carries the name it goes by. Matched on the
  // pinned peer id, so another device announcing the same id can't lend it one.
  const host = ticket
    ? sessions.find((s) => s.session_id === ticket.sid && s.owner === ticket.peer)
    : undefined;

  // The invite the last check was for: what it found belongs to no other.
  const probed = useRef<{ peer: string; link: string; name: string; pass: string } | null>(null);

  // Invite checks get a longer deadline because the host may be across a VPN.
  const check = usePassphraseCheck(
    ticket?.sid,
    probe,
    TICKET_CHECK_TIMEOUT_MS,
    (outcome) => {
      const p = probed.current;
      if (outcome === "ok" && p && ticket) {
        return askToJoin({
          port,
          session: ticket.sid,
          name: p.name,
          target: { ticket: p.link },
          pass: p.pass,
          hostId: p.peer,
          hostName: host?.owner_name,
          hostColor: host?.owner_color,
          bytes: host?.bytes,
          code: p.link,
          preview: probe?.preview,
        });
      }
      if (outcome === "ok") return;
      setError(
        ticket?.auth || outcome === "banned" || outcome === "version" || outcome === "unverified"
          ? outcome
          : "unknown",
      );
      shake();
    },
  );

  // Probe first to verify the passphrase and load the join preview.
  const beginJoin = () => {
    if (!ticket || check.checking) return;
    if (ticket.auth && !pass) return;
    if (needName(joinLater)) return;
    setError("");
    probed.current = { peer: ticket.peer, link, name, pass };
    check.begin();
    send({ cmd: "check", ticket: link, passphrase: pass }, port ?? undefined);
  };
  const joinLater = useLater(beginJoin);

  // A link the OS opened the app with: fill it in and wait. Nothing is dialed
  // until the user presses Join (or enters the passphrase), so a link opened
  // by a web page or another app can't make ReaMesh contact a host on its own.
  // Also runs on mount, for a link that arrived while another screen was up.
  const inviteSeq = useInviteSeq();
  useEffect(() => {
    const arrived = takeInvite();
    if (!arrived) return;
    // Whatever was being checked was another invite.
    probed.current = null;
    check.cancel();
    setRaw(arrived);
    setPass("");
    setError("");
  }, [inviteSeq]); // eslint-disable-line react-hooks/exhaustive-deps

  // The X in the head: fold back to the one line and forget the link, so it
  // reopens fresh. The keyboard goes back to that line.
  const backToLink = useRef(false);
  const close = () => {
    backToLink.current = usingKeys();
    setRaw(null);
    setPass("");
    setError("");
    check.cancel();
  };
  const opener = (el: HTMLButtonElement | null) => {
    if (!el || !backToLink.current) return;
    backToLink.current = false;
    el.focus({ preventScroll: true });
  };

  // No complaint about a link somebody is in the middle of typing.
  const [judged, setJudged] = useState(raw);
  useEffect(() => {
    const id = setTimeout(() => setJudged(raw), JUDGE_AFTER);
    return () => clearTimeout(id);
  }, [raw]);
  const enter = (text: string, pasted: boolean) => {
    setRaw(text);
    setError("");
    if (pasted) setJudged(text);
  };

  // Everyone who hosts through that relay shows up here once it was added.
  const relays = useRelays();
  const adding = useRef("");
  const addRelay = (code: string) => {
    adding.current = parseRelayCode(code)?.peer ?? "";
    offerRelayLink(code);
  };
  useEffect(() => {
    if (!adding.current || !relays.some((r) => r.peer === adding.current)) return;
    adding.current = "";
    close();
  }, [relays]); // eslint-disable-line react-hooks/exhaustive-deps

  const status = useId();
  const revealRef = useReveal(open);
  // Whoever has a relay knows how to reach the others.
  const elsewhere = relays.length === 0 && (
    <button type="button" onClick={showTailscaleSteps} className={quietLink}>
      <span className="truncate">{t("notSameNetwork")}</span>
    </button>
  );
  const reach = error === "unknown" ? linkReach(link) : null;
  const inText = "rounded font-medium text-foreground/80 transition-colors hover:text-foreground";
  // With an invite in hand, joining is what this screen is for.
  const join = (
    <JoinButton
      check={check}
      name={name}
      variant="default"
      autoFocus={!ticket?.auth}
      size={ticket?.auth ? "default" : "sm"}
      className="min-w-[84px] shrink-0 px-3 text-[13px]"
      disabled={!!ticket?.auth && !pass}
      onClick={beginJoin}
    />
  );
  const fade = {
    initial: { opacity: 0, filter: "blur(4px)" },
    animate: { opacity: 1, filter: "blur(0px)", transition: { duration: 0.2 } },
    exit: { opacity: 0, filter: "blur(4px)", transition: { duration: 0.12 } },
  };
  return (
    <motion.div
      ref={revealRef}
      initial={false}
      animate={{ marginTop: open ? (centered ? 10 : 0) : centered ? 2 : -10 }}
      transition={FOLD}
      className="shrink-0"
    >
      <AutoHeight loose>
        <AnimatePresence mode="popLayout" initial={false}>
          {open ? (
            <motion.div key="head" {...fade}>
              <SectionLabel aside={<SectionClose of={t("inviteLink")} onClick={close} />}>{t("inviteLink")}</SectionLabel>
            </motion.div>
          ) : centered ? (
            <motion.div key="button" {...fade} className="flex flex-col items-center gap-2.5">
              <Button ref={opener} variant="secondary" className="text-[13px]" onClick={() => setRaw("")}>
                <Ticket className="size-4 text-muted-foreground" aria-hidden="true" />
                {t("enterInviteLink")}
              </Button>
              {elsewhere}
            </motion.div>
          ) : (
            <motion.div key="link" {...fade} className="flex justify-between gap-3">
              <button ref={opener} type="button" onClick={() => setRaw("")} className={quietLink}>
                <Ticket className="size-3.5 shrink-0" aria-hidden="true" />
                <span className="truncate">{t("enterInviteLink")}</span>
              </button>
              {elsewhere}
            </motion.div>
          )}
        </AnimatePresence>
      </AutoHeight>

      <AnimatePresence initial={false}>
        {open && (
          <motion.div
            key="body"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={FOLD}
            className="overflow-clip pt-2"
          >
            <Group>
              <AutoHeight>
                {ticket ? (
                  // The link has done its job: what is left is the session, as
                  // the lists show it. Its host only has a face once it answered.
                  <SessionRow
                    face={
                      host ? (
                        <HostAvatar session={host} />
                      ) : (
                        <span
                          aria-hidden="true"
                          className="grid size-9 shrink-0 place-items-center rounded-full bg-secondary text-muted-foreground"
                        >
                          <Ticket className="size-4" />
                        </span>
                      )
                    }
                    name={name}
                    locked={ticket.auth}
                    line={host && <HostLine session={host} />}
                    action={!ticket.auth && join}
                  >
                    <div ref={shakeScope}>
                      {ticket.auth && (
                        <div className="flex gap-2 pt-2.5 pb-px">
                          <PasswordInput
                            value={pass}
                            autoFocus
                            aria-label={t("passwordFor", { name })}
                            aria-invalid={!!error || undefined}
                            aria-describedby={status}
                            placeholder={t("password")}
                            className={cn("border-0 bg-muted text-[13px]", error && refused)}
                            onChange={(e) => {
                              setPass(e.target.value);
                              setError("");
                            }}
                            onKeyDown={(e) => e.key === "Enter" && pass && beginJoin()}
                          />
                          {join}
                        </div>
                      )}
                      <div role="status" id={status}>
                        {(check.slow || error) && (
                          <div className="pt-1.5">
                            {check.slow ? (
                              <Contacting />
                            ) : (
                              <ErrorLine>
                                {reach ? t(reach === "lan" ? "checkOnlyLan" : "checkTailscale") : checkErrorText(error)}{" "}
                                {reach && (
                                  <button
                                    type="button"
                                    onClick={showTailscaleSteps}
                                    className={cn(inText, hitArea, focusRing)}
                                  >
                                    {t(reach === "lan" ? "howOverInternet" : "howItWorks")}
                                  </button>
                                )}
                              </ErrorLine>
                            )}
                          </div>
                        )}
                      </div>
                    </div>
                  </SessionRow>
                ) : (
                  <div className="p-2.5">
                    <div className="flex gap-2">
                      <Input
                        value={raw ?? ""}
                        aria-label={t("inviteLink")}
                        aria-invalid={(read.kind === "none" && judged === raw) || undefined}
                        aria-describedby={status}
                        placeholder="reamesh://join/…"
                        spellCheck={false}
                        autoFocus
                        className="border-0 bg-muted text-[13px] aria-invalid:ring-foreground/40 dark:aria-invalid:ring-foreground/40"
                        onChange={(e) =>
                          enter(e.target.value, (e.nativeEvent as InputEvent).inputType === "insertFromPaste")
                        }
                        onKeyDown={(e) => e.key === "Escape" && !raw && close()}
                      />
                      <Button
                        variant="secondary"
                        className="min-w-[84px] px-3 text-[13px]"
                        onClick={async () => {
                          const text = await readClipboard();
                          if (text) enter(text, true);
                        }}
                      >
                        {t("pasteInvite")}
                      </Button>
                    </div>
                    <div role="status" id={status}>
                      {read.kind === "relay" ? (
                        <p className="pt-1.5 text-[12px] text-pretty text-muted-foreground">
                          {t("inviteIsRelay")}{" "}
                          <button
                            type="button"
                            onClick={() => addRelay(read.code)}
                            className={cn(inText, hitArea, focusRing)}
                          >
                            {t("relayAdd")}
                          </button>
                        </p>
                      ) : (
                        read.kind === "none" &&
                        judged === raw && (
                          <div className="pt-1.5">
                            <ErrorLine>{t("invalidTicket")}</ErrorLine>
                          </div>
                        )
                      )}
                    </div>
                  </div>
                )}
              </AutoHeight>
            </Group>
          </motion.div>
        )}
      </AnimatePresence>
    </motion.div>
  );
}

function HostCard({
  project,
  error,
  warning,
  aborted,
  port,
  quiet,
  notes,
}: {
  project: string;
  error: ExtState["error"];
  /** Warning that pauses hosting until the user confirms or cancels. */
  warning: ExtState["host_warning"];
  /** Counts hosts that ended at a cancelled Save As. */
  aborted: ExtState["host_aborted"];
  port: number | null;
  /** Someone holds an invite: joining it is the one bright button then. */
  quiet: boolean;
  /** The way to the open project's notes, when it has any. */
  notes?: React.ReactNode;
}) {
  const [pass, setPass] = useTyped(port, "hostPass");
  const instance = useActiveInstance();
  const reaperBusy = !!instance?.busy;
  // Where the session will show: only a relay that keeps a list gets a say, and
  // only one that works is named.
  const relays = useRelays();
  const lists = instance?.relay?.lists ?? {};
  const listChoices = listRelays(relays, lists);
  const working = workingRelays(listChoices, lists);
  const hiddenRelays = useHiddenRelays();
  const status = useId();
  // Pending until the mode flips to hosting (which unmounts the Lobby) or the
  // host attempt fails (a new error arrives, or the Save As was cancelled).
  // Saving a large project before hosting takes a moment; without this the
  // button looks dead and invites double-clicks.
  const [pending, setPending] = useState(false);
  // A passphrase is optional, but if there is one it has to be worth the
  // padlock the session card will wear.
  const tooShort = pass.length > 0 && pass.length < MIN_PASSPHRASE;

  // Log events have no unique id, so clear pending on any error received while
  // this host attempt is active.
  const errKey = error ? JSON.stringify(error) : "";
  useEffect(() => {
    if (pending && errKey) setPending(false);
  }, [errKey, pending]);
  useEffect(() => setPending(false), [aborted]);
  // Stop the spinner while the user decides about a host warning. After a Save
  // As this window is behind REAPER, and the question is asked here.
  useEffect(() => {
    if (!pending || !warning) return;
    setPending(false);
    try {
      getCurrentWindow().setFocus().catch(() => {});
    } catch {
      // Plain-browser development has no Tauri window API.
    }
  }, [warning, pending]);
  // Safety net. Not while REAPER is blocked: a Save As takes as long as it takes.
  useEffect(() => {
    if (!pending || reaperBusy) return;
    const id = setTimeout(() => setPending(false), 10000);
    return () => clearTimeout(id);
  }, [pending, reaperBusy]);

  const host = (confirm: boolean) => {
    if (pending || tooShort) return;
    // Do not enter a pending state if there is no socket to send through.
    if (port === null) return;
    if (needName(hostLater)) return;
    setPending(true);
    // Stage the passphrase locally; commit it only after hosting starts.
    stageHostPass(port, pass);
    send(confirm ? { cmd: "host", passphrase: pass, confirm: true } : { cmd: "host", passphrase: pass }, port);
    // An untitled project gets REAPER's Save As first, which must not open
    // behind this window.
    if (!project) invoke("focus_reaper", { pid: instance?.pid ?? 0 }).catch(() => {});
  };
  const hostLater = useLater(() => host(false));
  const dismissWarning = () => send({ cmd: "host_dismiss" }, port ?? undefined);
  // The project shares its folder with everything else, or its disk is full:
  // REAPER's Save As, so it can go somewhere better, then the same checks again.
  const relocate = () => {
    if (port === null) return;
    setPending(true);
    stageHostPass(port, pass);
    send({ cmd: "host_relocate", passphrase: pass }, port);
    invoke("focus_reaper", { pid: instance?.pid ?? 0 }).catch(() => {});
  };
  const w = warning ?? null;
  const noRoom = !!w && w.files > 0 && w.free_known && !w.enough;
  const problem = noRoom || !!w?.cloud || !!w?.loose;
  const elsewhere = (
    <Button
      size="sm"
      className="mt-2.5 flex text-[13px]"
      onClick={() => {
        dismissWarning();
        relocate();
      }}
    >
      {t(noRoom ? "hostRelocateDisk" : "hostRelocate")}
    </Button>
  );
  return (
    <div className="flex shrink-0 flex-col rounded-xl bg-card p-3 pt-2.5">
      {/* What would be hosted, and who would see it. */}
      <div className="flex min-w-0 flex-col items-start px-0.5">
        <div className="flex items-center justify-between gap-2 self-stretch">
          <Hint label={project || undefined} overflowOnly>
            <h2 data-name className="min-w-0 truncate text-[17px] leading-6 font-semibold tracking-[-0.01em]">
              {project || t("untitledProject")}
            </h2>
          </Hint>
          {notes}
        </div>
        {listChoices.length > 0 ? (
          <RelayListingLine
            relays={listChoices}
            side="top"
            // Above the project name, which it would otherwise cover.
            offset={30}
            note={hostListNote(working, hiddenRelays, pass.length > 0)}
          >
            {hostVisibleText(working, hiddenRelays)}
          </RelayListingLine>
        ) : (
          <p className="text-[12px] text-muted-foreground">{t("hostVisibleLan")}</p>
        )}
      </div>
      <div className="mt-3 flex gap-2">
        <PasswordInput
          value={pass}
          aria-label={t("passwordOptional")}
          aria-invalid={tooShort || undefined}
          aria-describedby={status}
          placeholder={t("passwordOptional")}
          className={cn(
            "border-0 bg-muted text-[13px]",
            // The placeholder needs the room of the eye that isn't there yet.
            !pass && "pr-3",
            tooShort && refused,
          )}
          onChange={(e) => setPass(e.target.value)}
          onKeyDown={(e) => e.key === "Enter" && host(false)}
        />
        <PendingButton
          variant={quiet ? "secondary" : "default"}
          className={cn("min-w-[84px]", !project && "px-3 text-[13px]")}
          disabled={tooShort}
          busy={pending}
          label={project ? t("hostAction") : t("saveAndHost")}
          onClick={() => host(false)}
        />
      </div>
      <div role="status" id={status}>
        <ErrorFold gap="px-0.5 pt-1.5">
          {tooShort && <ErrorLine>{t("passwordTooShort", { min: MIN_PASSPHRASE })}</ErrorLine>}
        </ErrorFold>
      </div>

      {/* What stands between the project and hosting it, a line each. */}
      <Dialog open={!!w} onOpenChange={(open) => !open && dismissWarning()}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>{t("hostCopyTitle")}</DialogTitle>
          </DialogHeader>
          <ul className="space-y-3.5">
            {w && w.files > 0 && (
              <HostCheck
                level={noRoom ? "bad" : "ok"}
                title={
                  w.folder
                    ? t("hostCopyInto", { size: formatBytes(w.bytes), folder: w.folder })
                    : t("hostCopyBeside", { size: formatBytes(w.bytes) })
                }
              >
                {w.free_known &&
                  (noRoom ? (
                    <span className="text-red-400">{t("hostFreeOnly", { size: formatBytes(w.free) })}</span>
                  ) : (
                    t("hostFree", { size: formatBytes(w.free) })
                  ))}
                {noRoom && !w.loose && elsewhere}
              </HostCheck>
            )}
            {w?.cloud && (
              <HostCheck level="look" title={t("hostCloudTitle")}>
                {t("hostCloudFix")}
              </HostCheck>
            )}
            {w?.loose && (
              <HostCheck level="look" title={looseText(w.loose)}>
                {t("hostLooseExplain")}
                {elsewhere}
              </HostCheck>
            )}
          </ul>
          <DialogFooter>
            <Button variant="secondary" onClick={dismissWarning}>
              {t("cancel")}
            </Button>
            <Button
              // The fix is the better way, where there is one.
              variant={w?.loose || noRoom ? "secondary" : "default"}
              // Enter confirms the plain case only; a real problem needs a click.
              data-default={!problem || undefined}
              onClick={() => {
                dismissWarning();
                host(true);
              }}
            >
              {/* Copying media is just what hosting this project takes; only a
                  real problem gets "anyway". */}
              {t(problem ? "hostAnyway" : "hostCopyAndHost")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}

/** One line of what to know before hosting: fine, worth a look, or in the way. */
function HostCheck({
  level,
  title,
  children,
}: {
  level: "ok" | "look" | "bad";
  title: string;
  children?: ReactNode;
}) {
  const Icon = level === "ok" ? Check : TriangleAlert;
  return (
    <li className="flex gap-2.5">
      <Icon
        className={cn(
          "mt-0.5 size-4 shrink-0",
          level === "ok" ? "text-muted-foreground" : level === "look" ? "text-amber-500" : "text-red-400",
        )}
        aria-hidden="true"
      />
      <div className="min-w-0 flex-1">
        <p className="text-[13px] leading-5 font-medium wrap-anywhere">{title}</p>
        {children && <div className="text-[12px] leading-[17px] text-muted-foreground">{children}</div>}
      </div>
    </li>
  );
}

/** The pre-host check's reason the project has no folder of its own. */
function looseText(loose: string): string {
  switch (loose) {
    case "desktop":
      return t(isWindows ? "hostLooseDesktopWin" : "hostLooseDesktop");
    case "downloads":
      return t("hostLooseDownloads");
    case "documents":
      return t("hostLooseDocuments");
    case "home":
      return t("hostLooseHome");
    default:
      return t("hostLooseCrowded");
  }
}

/** The last answer, kept across screens and asked for once at startup, so the
 *  hint is there from the Lobby's first frame instead of popping in (and
 *  pushing the card open) while the screen fades in. */
let vpnOn = false;
const checkVpn = () =>
  invoke<boolean>("vpn_active")
    .then((v) => (vpnOn = v))
    .catch(() => vpnOn); // plain-browser development: no backend
void checkVpn();

/** A VPN can hide the sessions on this network (LAN discovery doesn't cross
 *  it, and a full tunnel may cut the local network off). Said once, quietly,
 *  where it explains something: in an empty session list. Re-checked while
 *  that list stays empty, so switching the VPN off makes it go away. */
function useVpn(empty: boolean): boolean {
  const [on, setOn] = useState(vpnOn);
  useEffect(() => {
    if (!empty) return;
    let alive = true;
    const check = () => checkVpn().then((v) => alive && setOn(v));
    check();
    const id = setInterval(check, 10_000);
    return () => {
      alive = false;
      clearInterval(id);
    };
  }, [empty]);
  return on;
}

/** How long the session list stays empty before another way to look is offered. */
const NEARBY_ASK_AFTER = 10_000;

/** Whether this Mac lets the user decide which programs may use the local network. */
let networkAsks = false;
if (isMac) {
  invoke<boolean>("local_network_asks")
    .then((v) => (networkAsks = v === true))
    .catch(() => {});
}

/** What else can be tried once the list has stayed empty for a while, one thing at a
 *  time. First the search over Bluetooth, until the user decides; afterwards it is a
 *  switch in Settings. Not on by default: turning it on is what asks macOS for the
 *  Bluetooth permission, which should follow a click, not appear at launch. After
 *  that, on a Mac, the permission REAPER needs to find anyone: whether it has it
 *  can't be told from here, so this only says where it is. */
function NearbySearch({
  empty,
  quiet,
  centered,
}: {
  empty: boolean;
  /** Someone is entering an invite link: one way in at a time. */
  quiet: boolean;
  centered: boolean;
}) {
  const n = useNearby();
  const [waited, setWaited] = useState(false);
  useEffect(() => {
    setWaited(false);
    if (!empty) return;
    const id = setTimeout(() => setWaited(true), NEARBY_ASK_AFTER);
    return () => clearTimeout(id);
  }, [empty, n.enabled]);
  const bluetooth = n.supported && n.enabled === null && !nearbyBlocked(n);
  const show = empty && !quiet && waited && (bluetooth || networkAsks);
  return (
    <AnimatePresence initial={false}>
      {show && (
        <motion.div
          key="nearby"
          initial={AWAY}
          animate={{ ...HERE, marginTop: centered ? -8 : -14 }}
          exit={AWAY}
          transition={FOLD}
          className="shrink-0 overflow-hidden"
        >
          <div className={cn("flex", centered && "justify-center")}>
            {bluetooth ? (
              <Hint label={t("nearbyHostHint")}>
                <button
                  type="button"
                  onClick={(e) => {
                    focusPast(e.currentTarget);
                    setNearby(true);
                  }}
                  className={quietLink}
                >
                  <Bluetooth className="size-3.5 shrink-0" aria-hidden="true" />
                  <span className="truncate">{t("nearbySearchToo")}</span>
                </button>
              </Hint>
            ) : (
              <Hint label={t("localNetworkHint")}>
                <button
                  type="button"
                  onClick={() => invoke("open_privacy_settings").catch(() => {})}
                  className={quietLink}
                >
                  <span className="truncate">{t("localNetworkCheck")}</span>
                </button>
              </Hint>
            )}
          </div>
        </motion.div>
      )}
    </AnimatePresence>
  );
}

/** Nobody hosts, and nothing else needs the room: free places, and what will
 *  happen here. Quiet on purpose, no permanent discovery spinner. */
function NobodyHosts({ vpn }: { vpn: boolean }) {
  return (
    <div className="flex flex-col items-center text-center">
      <div className="mb-4 flex items-center gap-2.5">
        <EmptySeat className="opacity-60" />
        <EmptySeat className="size-10" />
        <EmptySeat className="opacity-60" />
      </div>
      <h2 className="text-[15px] font-semibold">{t("noSessionsYet")}</h2>
      <p className="mt-1 max-w-[290px] text-[13px] leading-normal text-balance text-muted-foreground">
        {t(vpn ? "vpnHint" : "noSessionsHint")}
      </p>
    </div>
  );
}

/** The extension lost the host without a farewell and is watching the lobby
 *  to rejoin the same session on its own: one quiet row, and a way to stop it. */
function ReconnectRow({ log, port }: { log: ExtState["log"]; port: number | null }) {
  return (
    <Group role="status" className="flex-row items-center gap-2.5 py-2 pr-2.5 pl-2.5">
      <span className="grid size-9 shrink-0 place-items-center text-muted-foreground">
        <Waiting />
      </span>
      <span className="min-w-0 flex-1 truncate text-[13px] text-foreground/80">
        {reconnectingText(log)}
      </span>
      <Button
        variant="secondary"
        size="sm"
        className="text-[13px]"
        onClick={(e) => {
          focusPast(e.currentTarget.parentElement);
          send({ cmd: "reconnect_cancel" }, port ?? undefined);
        }}
      >
        {t("cancel")}
      </Button>
    </Group>
  );
}

/** Why the session ended, in the block under the session's name. */
function lastSessionReason(reason: LogEntry, retry: RetryOutcome): string {
  // The name is right above it: the block needs no second one.
  const text =
    reason.code !== "reconnect_failed"
      ? localizeLogEntry(reason)
      : retry === "back"
        ? t("lastSessionBack")
        : retry === "unreachable"
          ? t("lastSessionUnreachable")
          : t("lastSessionGone");
  return text.replace(/\.$/, "");
}

/** After the automatic rejoin gave up: the session is announced on this
 *  network again, it was joined by link (so this network can't tell whether
 *  it still runs), or it is no longer announced here. */
type RetryOutcome = "back" | "unreachable" | "gone";

/** The session that just ended: why, the way back, and the copy it left. Stays
 *  until it is closed or something new starts. The X puts rows away and nothing else:
 *  first the session with its copy, then its chat, which stays where it is. */
function LastSessionBlock({
  last,
  canReconnect,
  lastJoin,
  sessions,
  port,
  chat,
  onOpenChat,
}: {
  /** null: a host who stopped, or a block put away, with only the chat left. */
  last: LastSession | null;
  canReconnect: boolean;
  lastJoin: ExtState["last_join"];
  sessions: SessionAd[];
  port: number | null;
  /** The session's chat, when there is something in it. */
  chat: ChatFrame | null;
  onOpenChat: () => void;
}) {
  const running = useRunningCopy();
  const copyDir = last?.dir ? copyDirName(last.dir) : "";
  // A folder of the user's stays where it is, and "save as" of a temporary copy
  // leaves one behind.
  const saved = useSavedAs(copyDir);
  // Kept where it is: it stays too, and its folder name is no name to show.
  const copies = useLinkedCopies();
  useEffect(() => {
    void refreshLinkedCopies();
  }, []);
  const kept = !!copyDir && !!copies?.some((c) => c.kept && copyDirName(c.path) === copyDir);
  const linkedDir = saved ?? (last && (last.linked || kept) ? last.dir : null);
  // The folder itself is what's in the way: from here on the dialog has to ask.
  // Through the session's own card, or for a host beyond this network through
  // the invite card, with the code that led here.
  const retry: RetryOutcome =
    lastJoin && sessions.some((s) => s.session_id === lastJoin.session_id)
      ? "back"
      : lastJoin?.ticket
        ? "unreachable"
        : "gone";
  // Nothing went wrong when the host ended it or the user went to another project,
  // or once it is open again.
  const calm = isCalmEnd(last?.reason ?? null) || retry === "back";
  const askAgain = !lastJoin
    ? null
    : sessions.some((s) => s.session_id === lastJoin.session_id)
      ? () => joinAsks.get(lastJoin.session_id)?.()
      : lastJoin.ticket
        ? () => offerInvite(lastJoin.ticket)
        : null;
  const back = last && wayBack(last.reason, canReconnect, !!askAgain);
  const unsent = !!chat && shownUnsent(chat.unsent, ["say"], true).length > 0;
  const close = (e: React.MouseEvent) => {
    if (port == null) return;
    if (!last || !chat) focusPast(e.currentTarget.closest("section"));
    if (last) setLastSession(port, null);
    else if (chat) hideChat(port, chat.key);
  };
  return (
    <motion.section
      key="last"
      initial={AWAY}
      animate={HERE}
      exit={AWAY}
      transition={FOLD}
      className="shrink-0 overflow-hidden"
    >
      <div className="flex flex-col gap-2">
        <SectionLabel
          // Messages that were never sent have no other place: they go one by one,
          // on the Chat screen.
          aside={(last || !unsent) && <SectionClose of={t("lastSession")} onClick={close} />}
        >
          {t("lastSession")}
        </SectionLabel>
        <Group>
          {last && (
            <div className="flex min-h-[60px] items-center gap-3 py-2.5 pr-2.5 pl-3">
              <div className="min-w-0 flex-1">
                <Hint label={last.name} overflowOnly>
                  <p className="truncate text-[14px] leading-5 font-medium">{last.name}</p>
                </Hint>
                {last.reason ? (
                  <p className={cn("text-[12px]", calm ? "text-muted-foreground" : "text-amber-500")}>
                    {/* The session itself goes on without them. */}
                    {last.reason.code === "project_changed" && canReconnect
                      ? t("lastSessionSwitched")
                      : lastSessionReason(last.reason, retry)}
                  </p>
                ) : (
                  <p className="text-[12px] text-muted-foreground">{t("lastSessionLeft")}</p>
                )}
              </div>
              {back === "reconnect" && (
                <Button
                  variant="secondary"
                  size="sm"
                  className="text-[13px]"
                  onClick={() => send({ cmd: "reconnect" }, port ?? undefined)}
                >
                  {last.reason?.code === "reconnect_failed" ? t("tryAgain") : t("reconnectAction")}
                </Button>
              )}
              {back === "join" && askAgain && (
                <Button
                  variant="secondary"
                  size="sm"
                  className="text-[13px]"
                  aria-label={`${t("join")}: ${last.name}`}
                  onClick={askAgain}
                >
                  {t("join")}
                </Button>
              )}
            </div>
          )}
          {copyDir && (
            <>
              <Divider inset={false} />
              <div className="flex min-h-[52px] items-center gap-3 py-2 pr-2.5 pl-3">
                <div className="min-w-0 flex-1">
                  <p className="truncate text-[13px]">{t("yourCopy")}</p>
                  <Hint label={linkedDir ?? undefined}>
                    <p className={cn("text-[12px] text-muted-foreground", linkedDir ? "truncate" : "text-pretty")}>
                      {!linkedDir ? t("yourCopyKept") : kept && !saved ? t("keptCopy") : folderName(linkedDir)}
                    </p>
                  </Hint>
                </div>
                {linkedDir ? (
                  <Button
                    variant="ghost"
                    size="sm"
                    className="-mr-0.5 px-2.5 text-[13px] text-foreground/80"
                    onClick={() => revealItemInDir(linkedDir).catch(() => {})}
                  >
                    {t(revealLabel)}
                  </Button>
                ) : (
                  <Button
                    variant="secondary"
                    size="sm"
                    disabled={!!running}
                    className="text-[13px]"
                    onClick={() => void saveCopyAs(copyDir)}
                  >
                    <SwapText value={running?.dir === copyDir ? "copying" : "idle"}>
                      {running?.dir === copyDir ? (
                        <span className="inline-flex items-center gap-1.5 tabular-nums">
                          <Waiting />
                          {copyPercent(running)}%
                        </span>
                      ) : (
                        t("saveCopyAs")
                      )}
                    </SwapText>
                  </Button>
                )}
              </div>
            </>
          )}
          {chat && (
            <>
              {last && <Divider inset={false} />}
              <ChatRow chat={chat} between onOpen={onOpenChat} />
            </>
          )}
        </Group>
      </div>
    </motion.section>
  );
}

/** One relay's sessions, or why there are none to show. A relay nobody hosts on
 *  never gets here: it has no section at all. */
function RelaySessions({
  section,
  state,
  mountedAt,
  port,
}: {
  section: RelaySection;
  state: ExtState;
  mountedAt: number;
  port: number | null;
}) {
  const { name, problem, rows } = section;
  // The label above names the relay for the eye; a status is read out on its own.
  const spokenName = <span className="sr-only">{name}: </span>;
  return (
    <motion.section
      key={section.relay.peer}
      initial={AWAY}
      animate={HERE}
      exit={AWAY}
      transition={FOLD}
      className="shrink-0 overflow-hidden"
    >
      <div className="flex flex-col gap-2">
        <SectionLabel aside={rows.length > 0 ? rows.length : undefined}>
          {t("sessionsOnRelay", { name })}
        </SectionLabel>
        <Group>
          <AnimatePresence initial={false}>
            {familiarFirst(rows, (r) => r.session.owner).map((row, i) => (
              <ListSlot key={row.session.session_id}>
                {i > 0 && <Divider />}
                <SessionCard
                  session={row.session}
                  relay={row}
                  probe={state.probe}
                  // A relay answers a moment after the Lobby opens: what was
                  // already on its list isn't news.
                  lobbyMountedAt={mountedAt + RELAY_FIRST_ANSWER_MS}
                  port={port}
                />
              </ListSlot>
            ))}
          </AnimatePresence>
          {problem === "down" && (
            <div role="status" className="p-3">
              <p className="text-[13px] text-amber-500">
                {spokenName}
                {t("relayListDown")}
              </p>
              <p className="text-[12px] text-muted-foreground">{t("relayListRetry")}</p>
            </div>
          )}
          {(problem === "refused" || problem === "expired") && (
            <div role="status" className="flex items-center gap-3 py-3 pr-2.5 pl-3">
              <div className="min-w-0 flex-1">
                <p className="text-[13px] text-amber-500">
                  {spokenName}
                  {t(problem === "expired" ? "relayListExpired" : "relayListRefused")}
                </p>
                <p className="text-[12px] text-pretty text-muted-foreground">
                  {t("relayListAskOperator")}
                </p>
              </div>
              <Button
                variant="secondary"
                size="sm"
                className="text-[13px]"
                onClick={() => openSettings("network")}
              >
                {t("settings")}
              </Button>
            </div>
          )}
        </Group>
        {section.budgetUsed && rows.length > 0 && (
          <p className="px-1 text-[12px] leading-normal text-amber-500">
            {t("relayListNoBudget", { name })}
          </p>
        )}
      </div>
    </motion.section>
  );
}

/** How long the star line says thank you before it folds away. */
const THANKS_MS = 1600;

/** The one-time "a star on GitHub helps" line over the host card. Decided when
 *  the Lobby opens, so it never pops up while someone is looking, and only when
 *  nothing else in the Lobby is asking for attention. Clicked or dismissed, it
 *  is gone for good; Settings → Help keeps the link. */
function StarAskLine({ quiet }: { quiet: boolean }) {
  const rec = useStarAsk();
  const [due] = useState(() => !quiet && starAskDue());
  // A click says thank you for a moment before the line folds away. It is
  // marked done at once, so a quit in between can't bring it back.
  const [thanked, setThanked] = useState(false);
  const line = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (!thanked) return;
    const id = window.setTimeout(() => {
      focusPast(line.current);
      setThanked(false);
    }, THANKS_MS);
    return () => window.clearTimeout(id);
  }, [thanked]);
  const [before, after] = t("starAsk").split("{link}");
  return (
    <AnimatePresence initial={false}>
      {due && (!rec.done || thanked) && (
        <motion.div
          key="star"
          ref={line}
          initial={{ opacity: 0 }}
          animate={{ opacity: 1, transition: { duration: 0.4, delay: 0.6 } }}
          exit={{ opacity: 0, height: 0, marginTop: -18, marginBottom: 0 }}
          transition={FOLD}
          className="-my-1 flex shrink-0 items-center gap-1 overflow-hidden"
        >
          <button
            type="button"
            aria-disabled={thanked || undefined}
            onClick={() => {
              if (thanked) return;
              finishStarAsk();
              setThanked(true);
              openUrl(REPO_URL);
            }}
            className={cn(quietLink, "group text-left aria-disabled:hover:text-muted-foreground")}
          >
            <SwapIcon value={thanked ? "check" : "star"} from={thanked ? 0.85 : 0.25} className="size-3.5">
              {thanked ? (
                <DrawnCheck className="size-3.5 text-found" strokeWidth={2.5} />
              ) : (
                <Star className="size-3.5" aria-hidden="true" />
              )}
            </SwapIcon>
            <span className="min-w-0 truncate">
              <SwapText value={thanked ? "thanks" : "ask"}>
                {thanked ? (
                  <span className="text-foreground/80">{t("starAskThanks")}</span>
                ) : (
                  <>
                    {before}
                    <span className="text-foreground/80 transition-colors group-hover:text-foreground">
                      {t("starAskLink")}
                    </span>
                    {after}
                  </>
                )}
              </SwapText>
            </span>
            <span className="sr-only" aria-live="polite">
              {thanked ? t("starAskThanks") : ""}
            </span>
          </button>
          <AnimatePresence initial={false}>
            {!thanked && (
              <motion.span
                key="dismiss"
                exit={{ opacity: 0 }}
                transition={{ duration: 0.15 }}
                className="ml-auto shrink-0"
              >
                <Hint label={t("starAskDismiss")}>
                  <CloseButton
                    aria-label={t("starAskDismiss")}
                    onClick={() => {
                      focusPast(line.current);
                      finishStarAsk();
                    }}
                  />
                </Hint>
              </motion.span>
            )}
          </AnimatePresence>
        </motion.div>
      )}
    </AnimatePresence>
  );
}

/** The height the empty Lobby's middle takes: the free places, what they say, the
 *  invite button, the two lines under it; and with the invite link's field open. */
const MIDDLE = 268; // magic numbers, sorry
const MIDDLE_INVITE = 290;

/** Whether the middle of the list has `need` pixels: all the room there is, less
 *  what the sections around it take. Not known before the first layout. */
function useRoom(need: number) {
  const list = useRef<HTMLDivElement>(null);
  const content = useRef<HTMLDivElement>(null);
  const middle = useRef<HTMLDivElement>(null);
  const [roomy, setRoomy] = useState<boolean | null>(null);
  useLayoutEffect(() => {
    const els = [list.current, content.current, middle.current];
    const measure = () => {
      const [l, c, m] = els;
      if (l && c && m) setRoomy(l.clientHeight - c.offsetHeight + m.offsetHeight >= need);
    };
    measure();
    const ro = new ResizeObserver(measure);
    for (const el of els) if (el) ro.observe(el);
    return () => ro.disconnect();
  }, [need]);
  return { list, content, middle, roomy };
}

export function Lobby({
  state,
  port,
  chat,
  notes,
  onOpenTalk,
}: {
  state: ExtState;
  port: number | null;
  /** Neither from an older extension. */
  chat?: ChatFrame;
  notes?: NotesFrame;
  onOpenTalk: (screen: "chat" | "notes") => void;
}) {
  // Sessions discovered after this timestamp get a one-time highlight.
  const mountedAt = useRef(Date.now()).current;
  const last = useLastSession(port);
  const between = !state.reconnecting;
  const hiddenChat = useHiddenChat(port);
  const lastChat = chat && lastChatShows(chat, hiddenChat, between) ? chat : null;
  const lastShown = between && (!!last || !!lastChat);
  const showNotes =
    !!notes &&
    ((!!notes.key && notes.items.length > 0) || shownUnsent(notes.unsent, ["add", "text"], between).length > 0);
  // The relays' lists are read as long as this screen is up, and no longer.
  useRelayWatch("lobby", true, port, send);
  const relays = useRelays();
  const relay = useActiveInstance()?.relay;
  const relayLists = relay?.lists ?? {};
  const onNetwork = state.sessions.filter((s) => !s.direct);
  const { sections, contested } = relaySections(relays, relayLists, onNetwork);
  const sessions = familiarFirst(
    contested.size
      ? onNetwork.map((s) => (contested.has(s.session_id) ? { ...s, contested: true } : s))
      : onNetwork,
    (s) => s.owner,
  );
  const count = sessions.length;
  // An empty local network says nothing while a relay has sessions to show.
  const showLan = count > 0 || !sections.some((s) => s.rows.length > 0);

  const empty = count === 0 && showLan;
  const vpn = useVpn(empty);
  // The invite link being entered, null while nobody is. Once it names a
  // session, an empty list says nothing any more: there is one to join.
  const [invite, setInvite] = useTyped(port, "invite");
  const invited = invite !== null && readInvite(invite).kind === "link";
  const nobody = empty && !invited;
  const { list, content, middle, roomy } = useRoom(invite === null ? MIDDLE : MIDDLE_INVITE);
  // Nothing here but an empty network: it gets the middle of the screen, as
  // long as that has the room. Otherwise it is one row among the others.
  const centered = nobody && !!roomy && !lastShown && !state.reconnecting && sections.length === 0;

  // The invite link stays close under the first list, however many relays follow.
  // Not while it is being entered: moving a field takes the focus out of it.
  const showNetwork = count > 0 || nobody;
  const afterNetwork = useRef(showNetwork);
  if (invite === null) afterNetwork.current = showNetwork;
  const relaySection = (section: RelaySection | undefined) =>
    section && (
      <RelaySessions
        key={section.relay.peer}
        section={section}
        state={state}
        mountedAt={mountedAt}
        port={port}
      />
    );

  return (
    <div className="flex min-h-0 flex-1 flex-col">
      <NameCard />

      {/* Everything scrolls together; the host card below stays put. */}
      <FadeScroll ref={list} className="grow">
        <div ref={content} className="flex flex-[1_0_auto] flex-col gap-[18px] pt-[18px] pb-1">
          <AnimatePresence initial={false}>
            {state.reconnecting && (
              <motion.div
                key="reconnecting"
                initial={AWAY}
                animate={HERE}
                exit={AWAY}
                transition={FOLD}
                className="shrink-0 overflow-hidden"
              >
                <ReconnectRow log={state.log} port={port} />
              </motion.div>
            )}
          </AnimatePresence>

          {/* Show a repair path for an active Windows Firewall block rule. */}
          <FirewallBlocked />

          <AnimatePresence initial={false}>
            {lastShown && (
              <LastSessionBlock
                last={last}
                canReconnect={!!state.can_reconnect}
                lastJoin={state.last_join}
                sessions={state.sessions}
                port={port}
                chat={lastChat}
                onOpenChat={() => onOpenTalk("chat")}
              />
            )}
          </AnimatePresence>

          {/* What the relays announce comes before any plan. */}
          <RelayNotices port={port} info={relay?.info} />

          <div ref={middle} className="flex flex-[1_0_auto] flex-col gap-[18px]">
            {/* A new start once the room is known, still before the first picture:
                the middle is in its place as the screen opens, and only a change
                after that moves. */}
            <Fragment key={roomy === null ? "measuring" : "placed"}>
              {/* Shares the free room with the one below it, or leaves it all
                  there: the empty Lobby's middle glides up into a list. */}
              <motion.div
                aria-hidden="true"
                initial={false}
                animate={{ flexGrow: centered ? 0.85 : 0 }}
                transition={FOLD}
                className="-mb-[18px]"
              />
              {/* One list for all of it, so that a section can come and go around the
                  invite link without taking it apart. */}
              <AnimatePresence initial={false}>
                {roomy === null ? null : centered ? (
                  <motion.div
                    key="nobody"
                    initial={AWAY}
                    animate={HERE}
                    exit={AWAY}
                    transition={FOLD}
                    className="shrink-0 overflow-hidden"
                  >
                    <NobodyHosts vpn={vpn} />
                  </motion.div>
                ) : (
                  showNetwork && (
                    <motion.section
                      key="lan"
                      initial={AWAY}
                      animate={HERE}
                      exit={AWAY}
                      transition={FOLD}
                      className="shrink-0 overflow-hidden"
                    >
                      <div className="flex flex-col gap-2">
                        <SectionLabel>{t("sessionsOnNetwork")}</SectionLabel>
                        <Group>
                          {/* Sessions open and close their rows like people in the
                              roster, and the empty note folds away as the first one
                              arrives (and back when the last one goes), so the card
                              grows instead of jumping. */}
                          <AnimatePresence initial={false}>
                            {sessions.map((s, i) => (
                              <ListSlot key={s.session_id}>
                                {i > 0 && <Divider />}
                                <SessionCard
                                  session={s}
                                  probe={state.probe}
                                  lobbyMountedAt={mountedAt}
                                  port={port}
                                />
                              </ListSlot>
                            ))}
                          </AnimatePresence>
                          <AnimatePresence initial={false}>
                            {count === 0 && (
                              <motion.div
                                key="empty"
                                initial={{ height: 0, opacity: 0, filter: "blur(4px)" }}
                                animate={{ height: "auto", opacity: 1, filter: "blur(0px)" }}
                                exit={{ height: 0, opacity: 0, filter: "blur(4px)" }}
                                transition={FOLD}
                                className="shrink-0 overflow-hidden"
                              >
                                <div className="flex items-center gap-2.5 px-2.5 py-3">
                                  <EmptySeat size="lg" />
                                  <div className="min-w-0 flex-1 text-muted-foreground">
                                    <p className="text-[13px]">{t("noSessionsYet")}</p>
                                    {vpn && <p className="mt-0.5 text-[12px] leading-normal">{t("vpnHint")}</p>}
                                  </div>
                                </div>
                              </motion.div>
                            )}
                          </AnimatePresence>
                        </Group>
                      </div>
                    </motion.section>
                  )
                )}
                {!afterNetwork.current && relaySection(sections[0])}
                {/* A session you can't see here is still a session. */}
                <InviteCard
                  key="invite"
                  text={invite}
                  onText={setInvite}
                  centered={centered}
                  sessions={state.sessions}
                  probe={state.probe}
                  port={port}
                />
                <NearbySearch key="search" empty={empty} quiet={invite !== null} centered={centered} />
                {(afterNetwork.current ? sections : sections.slice(1)).map(relaySection)}
              </AnimatePresence>
            </Fragment>
            <div aria-hidden="true" className="-mt-[18px] grow" />
          </div>

          {/* Blocks outlive the session they were made in: keep them revocable. */}
          <BanList bans={state.bans ?? []} port={port} gap={18} />
        </div>
      </FadeScroll>

      <div className="flex shrink-0 flex-col gap-[18px] px-4 pt-3.5 pb-4">
        <StarAskLine quiet={lastShown || !!state.reconnecting} />
        <HostCard
          project={state.project}
          error={state.error}
          warning={state.host_warning}
          aborted={state.host_aborted}
          port={port}
          quiet={invited}
          notes={showNotes && <NotesButton notes={notes} onOpen={() => onOpenTalk("notes")} />}
        />
      </div>
    </div>
  );
}
