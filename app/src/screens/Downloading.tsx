import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { Crown } from "lucide-react";
import { toast } from "sonner";
import {
  AnimatePresence,
  animate,
  motion,
  useMotionValue,
  useReducedMotion,
  useTransform,
  type MotionValue,
} from "motion/react";
import { Button } from "@/components/ui/button";
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from "@/components/ui/dialog";
import { ArcRing } from "@/components/ArcRing";
import { ArrivingProject, type ArrivingPhase } from "@/components/ArrivingProject";
import { FadeScroll } from "@/components/FadeScroll";
import { BottomBar, ScreenTitle } from "@/components/Group";
import { PluginBox, PluginRow, QuestionBody, QuestionChoices, useJoinQuestion } from "@/components/JoinQuestion";
import { SlowHostLine } from "@/components/LinkNotice";
import { HostFace, PeerAvatar } from "@/components/PeerAvatar";
import { SwapText } from "@/components/Swap";
import { Hint } from "@/components/Hint";
import { callForUser } from "@/lib/attention";
import { send, useActiveInstance } from "@/lib/connection";
import { useAnswerKeys } from "@/lib/answerKeys";
import { FG_COLOR } from "@/lib/colors";
import { formatBytes, formatPercent, timeLeft, useTransfer } from "@/lib/format";
import { resolveLang, t } from "@/lib/i18n";
import { dropAsk, type JoinAsk } from "@/lib/joinAsk";
import { displayName, type ExtState, type Peer } from "@/lib/types";
import { cn } from "@/lib/utils";

const EASE_OUT = [0.16, 1, 0.3, 1] as const;

// The question whether to join (components/JoinQuestion.tsx), then three stages:
// connecting, downloading, and opening the project in REAPER.
// Phase 3 is the brief completion state owned by App.
function phaseIndex(state: ExtState): number {
  // The question, or REAPER hasn't begun yet: what it says is about another session.
  if (state.mode !== "downloading") return 0;
  // The open waits for an answer: nothing happens in REAPER yet.
  if (state.verify) return 1;
  // The extension publishes one final downloading frame before handling a
  // failure. Keep that frame in the transfer phase until the screen changes.
  if (state.state === "failed" || state.state === "ended") return 1;
  if (state.opening || state.state === "ready") return 2;
  if (state.state === "downloading") return 1;
  return 0; // connecting: join sent, waiting for the host's manifest
}

const FOLLOW = { type: "spring", stiffness: 80, damping: 20 } as const;
// Everything is here: the last stretch goes quicker, REAPER may already be opening it.
const FINISH = { type: "spring", stiffness: 200, damping: 28, restDelta: 0.004, restSpeed: 1 } as const;

/** How much is here, gliding. The number and the picture follow this one value,
 *  which starts where the download stands. */
function useShare(progress: number): MotionValue<number> {
  const reduce = useReducedMotion();
  const share = useMotionValue(progress);
  useEffect(() => {
    if (reduce) {
      share.jump(progress);
      return;
    }
    const run = animate(share, progress, progress < 1 ? FOLLOW : FINISH);
    return () => run.stop();
  }, [share, progress, reduce]);
  return share;
}

/** Whether `share` has been all the way up for `ms`. */
function useFull(share: MotionValue<number>, ms: number): boolean {
  const [full, setFull] = useState(() => share.get() >= 1);
  useEffect(() => {
    let id: ReturnType<typeof setTimeout> | undefined;
    const look = (v: number) => {
      clearTimeout(id);
      if (v < 1) setFull(false);
      else id = setTimeout(() => setFull(true), ms);
    };
    look(share.get());
    const off = share.on("change", look);
    return () => {
      off();
      clearTimeout(id);
    };
  }, [share, ms]);
  return full;
}

function GlidingPercent({ share }: { share: MotionValue<number> }) {
  const text = useTransform(share, (v) => formatPercent(v));
  return <motion.span>{text}</motion.span>;
}

/** How many faces fit before the rest collapse into a count. */
const MAX_FACES = 5;

/** Everyone else in the session, the host first. */
function othersIn(state: ExtState): Peer[] {
  const others = state.peers.filter((p) => !p.is_self);
  return [...others.filter((p) => p.is_owner), ...others.filter((p) => !p.is_owner)];
}

/** Who is already there: just their faces, the host first with a crown badge,
 *  names on hover. */
function WhoIsThere({ people }: { people: Peer[] }) {
  return (
    <AnimatePresence initial={false}>
      {people[0]?.is_owner && (
        <motion.div
          key="faces"
          initial={{ opacity: 0 }}
          animate={{ opacity: 1 }}
          exit={{ opacity: 0 }}
          transition={{ duration: 0.2, ease: "easeOut" }}
        >
          <Faces shown={people.slice(0, MAX_FACES)} rest={Math.max(0, people.length - MAX_FACES)} />
        </motion.div>
      )}
    </AnimatePresence>
  );
}

/** The file being fetched, without its folders. */
function fileName(path?: string): string {
  return path ? (path.split(/[/\\]/).pop() ?? path) : "";
}

/** Peer ids that delivered part of the download in the last seconds. */
function sendingNow(state: ExtState): Set<string> {
  return new Set(state.mode === "downloading" && Array.isArray(state.sources) ? state.sources : []);
}

// One name tag for the whole row instead of a tooltip per face: it glides from
// face to face and fits its width to the name, so moving along the row reads
// as one thing following the pointer rather than tags closing and opening.
const TAG_GLIDE = { type: "spring", stiffness: 360, damping: 32, mass: 0.6 } as const;
const TAG_DELAY_MS = 120; // as long as the other hints in the app wait
const TAG_WARM_MS = 300; // shortly after it closed, the next face shows at once

function Faces({ shown, rest }: { shown: Peer[]; rest: number }) {
  const faces = useRef<(HTMLSpanElement | null)[]>([]);
  const measure = useRef<HTMLSpanElement>(null);
  const timer = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  const closedAt = useRef(0);
  const [at, setAt] = useState<number | null>(null);
  const [width, setWidth] = useState(0);
  // Gliding from one face to the next; a fresh tag just takes its size.
  const [moved, setMoved] = useState(false);

  // The host's face wears the crown, so the tag only needs the name.
  const label = (p: Peer) => displayName(p);
  const current = at != null ? shown[at] : undefined;
  const text = current ? label(current) : "";
  const face = at != null ? faces.current[at] : null;
  const x = face ? face.offsetLeft + face.offsetWidth / 2 : 0;

  useLayoutEffect(() => {
    // + 2 for the border; the measuring span carries the padding.
    if (text && measure.current) setWidth(measure.current.offsetWidth + 2);
  }, [text]);
  useEffect(() => () => clearTimeout(timer.current), []);

  const enter = (i: number) => {
    clearTimeout(timer.current);
    setMoved(at != null);
    if (at != null || Date.now() - closedAt.current < TAG_WARM_MS) setAt(i);
    else timer.current = setTimeout(() => setAt(i), TAG_DELAY_MS);
  };
  const leave = () => {
    clearTimeout(timer.current);
    if (at != null) closedAt.current = Date.now();
    setAt(null);
  };

  return (
    <div className="relative flex items-center gap-2" onPointerLeave={leave}>
      {shown.map((p, i) => (
        <span
          key={p.id}
          ref={(el) => {
            faces.current[i] = el;
          }}
          className="relative"
          onPointerEnter={() => enter(i)}
        >
          <PeerAvatar peer={p} size="sm" />
          {p.is_owner && (
            <span className="absolute -top-1.5 -right-1.5 grid size-3.5 place-items-center rounded-full bg-background">
              <Crown className="size-2.5 text-amber-400" aria-hidden="true" />
              <span className="sr-only">{t("sessionHost")}</span>
            </span>
          )}
        </span>
      ))}
      {rest > 0 && <span className="text-[12px] tabular-nums text-muted-foreground">+{rest}</span>}
      {/* Sizes the tag for the name it is about to show. */}
      <span
        ref={measure}
        aria-hidden="true"
        className="invisible absolute top-0 left-0 px-2 text-[11px] font-medium whitespace-nowrap"
      >
        {text}
      </span>
      {/* The faces carry their names for screen readers; the tag is for eyes. */}
      <AnimatePresence>
        {current && (
          <motion.div
            key="tag"
            aria-hidden="true"
            className="pointer-events-none absolute bottom-full left-0 z-50 mb-1.5"
            initial={{ x, opacity: 0, scale: 0.95 }}
            animate={{ x, opacity: 1, scale: 1 }}
            exit={{ opacity: 0, scale: 0.98, transition: { duration: 0.12, ease: EASE_OUT } }}
            transition={{ x: TAG_GLIDE, default: { duration: 0.18, ease: EASE_OUT } }}
          >
            <motion.div
              className="-translate-x-1/2 overflow-hidden rounded-lg border border-border bg-background px-2 py-1 text-[11px] font-medium whitespace-nowrap text-foreground shadow-lg"
              initial={false}
              animate={{ width }}
              transition={moved ? TAG_GLIDE : { duration: 0 }}
            >
              <AnimatePresence mode="popLayout" initial={false}>
                <motion.span
                  key={text}
                  className="inline-block"
                  initial={{ opacity: 0, filter: "blur(2px)" }}
                  animate={{ opacity: 1, filter: "blur(0px)" }}
                  exit={{ opacity: 0, filter: "blur(2px)" }}
                  transition={{ duration: 0.16, ease: EASE_OUT }}
                >
                  {text}
                </motion.span>
              </AnimatePresence>
            </motion.div>
          </motion.div>
        )}
      </AnimatePresence>
    </div>
  );
}

/** Format the estimated time remaining for the status line. */
function eta(remaining: number, rate: number): string | null {
  const left = timeLeft(remaining, rate);
  if (!left) return null;
  if (left.unit === "s") return t("etaAboutSeconds", { s: left.n });
  if (left.unit === "min") return t("etaAboutMinutes", { m: left.n });
  return t("etaAboutHours", { h: left.n.toLocaleString(resolveLang()) });
}

/** How the question turns into the download: the spring the Lobby's cards fold on. */
const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;
const SWAP = {
  initial: { opacity: 0 },
  animate: { opacity: 1, transition: { duration: 0.25, delay: 0.08 } },
  exit: { opacity: 0, filter: "blur(4px)", transition: { duration: 0.14 } },
} as const;

/** One of two things in the same place, `id` says which. Its height follows, so what
 *  is above and below glides instead of jumping. What unfolds inside already glides,
 *  so that is followed as it is. With `scroll` it can be lower than what is in it. */
function Turn({
  id,
  scroll,
  className,
  children,
}: {
  id: string;
  scroll?: boolean;
  className?: string;
  children: ReactNode;
}) {
  const [{ height, follow }, setSize] = useState<{ height: number | "auto"; follow: boolean }>({
    height: "auto",
    follow: false,
  });
  const last = useRef({ height: -1, at: 0 });
  const seen = useRef<ResizeObserver>(null);
  // Of the two, only the one that stays is measured.
  const measure = (el: HTMLDivElement | null) => {
    if (!el) return;
    seen.current?.disconnect();
    seen.current = new ResizeObserver(() => {
      const height = el.offsetHeight;
      if (height === last.current.height) return;
      const at = performance.now();
      // A new height every frame: something in it is on its way.
      setSize({ height, follow: at - last.current.at < 50 });
      last.current = { height, at };
    });
    seen.current.observe(el);
  };
  useEffect(() => () => seen.current?.disconnect(), []);
  return (
    <motion.div
      initial={false}
      animate={{ height }}
      transition={follow ? { duration: 0 } : FOLD}
      className={cn("relative flex flex-col", scroll ? "min-h-16 shrink overflow-clip" : "shrink-0", className)}
    >
      <AnimatePresence mode="popLayout" initial={false}>
        <motion.div key={id} {...SWAP} className={cn("flex w-full flex-col", scroll && "min-h-0 flex-1")}>
          {scroll ? (
            <FadeScroll>
              <div ref={measure}>{children}</div>
            </FadeScroll>
          ) : (
            <div ref={measure}>{children}</div>
          )}
        </motion.div>
      </AnimatePresence>
    </motion.div>
  );
}

/** REAPER was told to join but hasn't begun. When it refuses, or doesn't react, this
 *  screen has nothing to show: the way on is in the Lobby. */
const JOIN_TIMEOUT_MS = 10_000;

function useRefusedJoin(sent: boolean, error: ExtState["error"]) {
  const key = error ? JSON.stringify(error) : "";
  const before = useRef(key);
  useEffect(() => {
    if (!sent) before.current = key;
    else if (key && key !== before.current) {
      dropAsk();
      callForUser();
    }
  }, [sent, key]);
  // A dialog open in REAPER keeps the join waiting, and the app says so.
  const busy = !!useActiveInstance()?.busy;
  useEffect(() => {
    if (!sent || busy) return;
    const id = setTimeout(() => {
      dropAsk();
      toast.error(t("joinNoAnswer"));
      callForUser();
    }, JOIN_TIMEOUT_MS);
    return () => clearTimeout(id);
  }, [sent, busy]);
}

const LINE_SWAP = {
  initial: { opacity: 0, filter: "blur(2px)" },
  animate: { opacity: 1, filter: "blur(0px)" },
  exit: { opacity: 0, filter: "blur(2px)" },
  transition: { duration: 0.2, ease: EASE_OUT },
} as const;

/** Off, but it keeps the focus it may have. */
const QUIET = "aria-disabled:pointer-events-none aria-disabled:opacity-50";

// App holds `done` briefly after the project opens so the completion animation
// can finish before the session screen appears.
export function Downloading({
  state,
  done = false,
  ask = null,
  port,
}: {
  state: ExtState;
  done?: boolean;
  /** The question this join began with. None for a rejoin. */
  ask?: JoinAsk | null;
  port?: number | null;
}) {
  const q = useJoinQuestion(ask, state);
  const { asking } = q;
  const begun = state.mode !== "browsing" && state.mode !== "idle";
  useRefusedJoin(ask?.stage === "sent", state.error);
  const phase = done ? 3 : phaseIndex(state);
  // REAPER can't be stopped while it opens the project.
  const tooLate = phase >= 2;
  const [cancelling, setCancelling] = useState(false);
  useEffect(() => {
    if (!begun) setCancelling(false);
  }, [begun]);
  // The screen itself has the focus, not a button that then looks picked. After the
  // answer too: what was pressed for it is gone then.
  const page = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (asking) page.current?.focus({ preventScroll: true });
  }, [asking]);
  // Cancel takes the place of Join: the second click of a double-click isn't for it.
  const joinedAt = useRef(0);
  const join = () => {
    if (!q.ready) return;
    joinedAt.current = Date.now();
    page.current?.focus({ preventScroll: true });
    q.join();
  };
  const back = () => dropAsk();
  const cancel = () => {
    if (tooLate || cancelling || Date.now() - joinedAt.current < 500) return;
    if (!asking) send({ cmd: "leave" }, port ?? undefined);
    // Once REAPER is at it, this screen stays until it has stopped.
    if (state.mode === "downloading") setCancelling(true);
    else back();
  };
  // Who is host is in doubt: Return alone doesn't join.
  useAnswerKeys(asking, q.contested ? undefined : join, back);

  const lang = resolveLang();
  const progress = begun ? state.progress || 0 : 0;
  const doneBytes = state.done_bytes || 0;
  const total = state.total_bytes || 0;
  const { rate, stalled } = useTransfer(doneBytes, total);
  const remainingTime = stalled ? null : eta(total - doneBytes, rate);
  const whole = progress >= 1;
  const stuck = phase === 1 && stalled && !whole;
  // Everything is here, and compared with what the host announced.
  const checking = phase === 1 && whole && !state.verify;

  // A big project opens before all of its media is here: then the picture keeps
  // showing how much is.
  const share = useShare(done && !state.loading ? 1 : progress);
  const full = useFull(share, 0);
  // REAPER may have the project before the picture has filled up. That comes
  // first, with a moment to see it.
  const seen = useFull(share, 200);
  const picture: ArrivingPhase =
    phase === 0
      ? "connecting"
      : phase === 3
        ? "done"
        : phase === 2 && (seen || !whole)
          ? "opening"
          : full
            ? "arrived"
            : "arriving";

  const people = begun ? othersIn(state) : [];
  const sending = sendingNow(state);
  const file = fileName(state.current_file);

  // One number next to the narration: how much of it is here.
  const detail =
    phase === 1 && total > 0 && !checking
      ? t("bytesOf", { done: formatBytes(doneBytes, lang), total: formatBytes(total, lang) })
      : "";

  const line =
    phase >= 3
      ? t("downloadReady")
      : phase === 2
        ? t("openingInReaper")
        : phase === 1
          ? stuck
            ? t("downloadStalled")
            : checking
              ? t("checkingFiles")
              : remainingTime || (state.verify ? "" : t("downloadingProject"))
          : t("connectingToHost");
  // Read out when it changes: a step, not how long it still takes.
  const step = phase === 1 && !stuck && remainingTime ? t("downloadingProject") : line;
  // Only animate when the status type changes. ETA updates stay in place.
  const lineKey = phase === 1 ? (checking ? "check" : remainingTime ? "eta" : "dl") : String(phase);

  const name = ask?.name || state.session || t("sessionFallback");
  const status = (
    // As high as the longest warning, so nothing around it ever moves.
    <div className="relative mt-1.5 h-[58px] px-1 text-[13px] leading-5 tabular-nums">
      <AnimatePresence mode="popLayout" initial={false}>
        {stuck ? (
          <motion.p key="stuck" aria-hidden="true" className="text-balance text-amber-500" {...LINE_SWAP}>
            {line}
          </motion.p>
        ) : (
          <motion.div key="line" className="flex flex-wrap justify-center" {...LINE_SWAP}>
            <span
              aria-hidden="true"
              className={cn(
                "transition-colors duration-200",
                detail ? "text-foreground/75" : "text-muted-foreground",
              )}
            >
              <SwapText value={lineKey}>{line}</SwapText>
            </span>
            <AnimatePresence initial={false}>
              {detail && (
                <motion.span
                  key="detail"
                  className="overflow-hidden whitespace-nowrap text-muted-foreground"
                  initial={{ width: 0, opacity: 0 }}
                  animate={{ width: "auto", opacity: 1 }}
                  exit={{ width: 0, opacity: 0 }}
                  transition={{ duration: 0.25, ease: EASE_OUT }}
                >
                  <span className={cn(line && "pl-3")}>{detail}</span>
                </motion.span>
              )}
            </AnimatePresence>
          </motion.div>
        )}
      </AnimatePresence>
      {/* The host answers pings from the manifest on, so a slow VPN hop shows
          here before the first minute of "why is this taking so long". */}
      {phase === 1 && !stuck && <SlowHostLine peers={state.peers} />}
    </div>
  );

  return (
    <div
      ref={page}
      tabIndex={-1}
      role="group"
      aria-labelledby="join-title"
      aria-describedby={asking ? "join-about" : undefined}
      className="flex min-h-0 flex-1 flex-col overflow-y-auto text-center outline-none"
    >
      {/* Takes what the text leaves, up to the height of the project drawn in it. */}
      <div
        role="progressbar"
        aria-label={t("downloadProgress")}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuenow={phase === 1 ? Math.round(progress * 100) : undefined}
        aria-hidden={asking || undefined}
        className={cn("flex max-h-[110vw] flex-1 flex-col", asking ? "min-h-11" : "min-h-[132px]")}
      >
        <ArrivingProject
          phase={picture}
          share={share}
          senders={people.filter((p) => sending.has(p.id))}
          file={file}
          pale={stuck}
          face={!!q.host}
          className="flex-1"
        />
      </div>

      <div className="relative shrink-0 px-5">
        {/* Over the end of the picture, so the waits without a number leave no hole. */}
        <div aria-hidden="true" data-yields className="relative -mt-8 h-14">
          <AnimatePresence initial={false}>
            {picture === "connecting" && q.host && (
              <motion.div
                key="host"
                exit={{ opacity: 0, scale: 0.7, transition: { duration: 0.18 } }}
                className="absolute inset-x-0 bottom-1.5 mx-auto grid size-14 place-items-center"
              >
                <HostFace
                  name={q.host.name}
                  color={q.host.color}
                  className="size-full text-[20px] shadow-[0_0_0_4px_var(--background)]"
                />
                {/* Who the wait is for. */}
                <AnimatePresence>
                  {!asking && (
                    <motion.span
                      key="ring"
                      initial={{ opacity: 0 }}
                      animate={{ opacity: 1 }}
                      className="absolute -inset-1 rounded-full"
                    >
                      <ArcRing size={64} radius={30.5} strokeWidth={2.5} spinning color={FG_COLOR} track={false} />
                    </motion.span>
                  )}
                </AnimatePresence>
              </motion.div>
            )}
            {(picture === "arriving" || picture === "arrived") && !state.verify && (
              <motion.p
                key="percent"
                initial={{ opacity: 0, y: 4, filter: "blur(4px)" }}
                animate={{ opacity: 1, y: 0, filter: "blur(0px)" }}
                exit={{ opacity: 0, filter: "blur(4px)", transition: { duration: 0.15 } }}
                transition={{ duration: 0.28, ease: EASE_OUT }}
                className="absolute inset-x-0 bottom-0 text-[48px] leading-[52px] font-semibold tracking-[-0.03em] tabular-nums [word-spacing:-0.05em]"
              >
                <GlidingPercent share={share} />
              </motion.p>
            )}
          </AnimatePresence>
        </div>
        <Hint label={name} overflowOnly>
          <ScreenTitle id="join-title" data-name className="mt-1 truncate">
            {name}
          </ScreenTitle>
        </Hint>
        {/* Read out from here, without the bytes that change all the time. */}
        <p className="sr-only" role="status" aria-live="polite">
          {!asking && step}
        </p>
        {phase === 1 && file && <p className="sr-only">{file}</p>}
      </div>

      <Turn id={asking ? "question" : "status"} scroll>
        {asking ? <QuestionBody q={q} aboutId="join-about" /> : status}
      </Turn>

      <Turn id={asking ? "choices" : "faces"} className="mt-auto">
        {asking ? (
          <div className="px-4 pt-3">
            <QuestionChoices q={q} />
          </div>
        ) : (
          // Whom you'll meet. The host alone is already at the edge, by name.
          <div className="flex h-6 justify-center">
            <WhoIsThere people={picture === "arriving" && people.length === 1 ? [] : people} />
          </div>
        )}
      </Turn>

      {/* The verification dialog below has its own Cancel; one is enough. */}
      <BottomBar className={cn("gap-0", !asking && "pt-4", state.verify && "invisible")}>
        <Button
          variant="secondary"
          className={cn("flex-1", QUIET)}
          onClick={cancel}
          aria-disabled={tooLate || cancelling || undefined}
        >
          <SwapText value={cancelling ? "cancelling" : "cancel"}>{t(cancelling ? "cancelling" : "cancel")}</SwapText>
        </Button>
        <AnimatePresence initial={false}>
          {asking && (
            <motion.div
              key="join"
              // It clips, with room for the focus ring around the button.
              className="-my-1 flex min-w-0 overflow-clip py-1"
              // A button never gets narrower than its padding, so this starts there too.
              style={{ flexBasis: 40, flexGrow: 1, paddingLeft: 4, paddingRight: 4, marginLeft: 4, marginRight: -4 }}
              exit={{
                flexBasis: 0,
                flexGrow: 0,
                paddingLeft: 0,
                paddingRight: 0,
                marginLeft: 0,
                marginRight: 0,
                opacity: 0,
              }}
              transition={FOLD}
            >
              <Button
                variant={q.contested ? "secondary" : "default"}
                className="flex-1"
                disabled={!q.ready}
                onClick={join}
              >
                <SwapText value={q.nofx ? "view" : "join"}>{t(q.nofx ? "joinViewOnly" : "joinAnyway")}</SwapText>
              </Button>
            </motion.div>
          )}
        </AnimatePresence>
      </BottomBar>

      {/* Hold projects with unlisted plugins until the user decides. */}
      {/* The dialog closes only through its explicit actions. */}
      <Dialog open={!!state.verify}>
        <DialogContent
          showCloseButton={false}
          onEscapeKeyDown={(e) => e.preventDefault()}
          onInteractOutside={(e) => e.preventDefault()}
        >
          <DialogHeader>
            <DialogTitle>{t(state.verify?.unreadable ? "verifyTitleUnreadable" : "verifyTitle")}</DialogTitle>
            <DialogDescription>
              {state.verify?.unreadable
                ? t("verifyBodyUnreadable")
                : state.verify?.listed
                  ? t("verifyBodyListed")
                  : t("verifyBodyNoList")}
            </DialogDescription>
          </DialogHeader>
          {!state.verify?.unreadable && (
            <PluginBox>
              {(state.verify?.extras ?? []).map((raw) => (
                <PluginRow key={raw} raw={raw} />
              ))}
            </PluginBox>
          )}
          <DialogFooter className="flex-wrap">
            {state.verify?.nofx && (
              <Hint label={t("joinNoFxHint")}>
                <Button
                  data-default
                  className="basis-full!"
                  onClick={() => send({ cmd: "open_no_fx" }, port ?? undefined)}
                >
                  {t("verifyNoFx")}
                </Button>
              </Hint>
            )}
            <Button
              variant="secondary"
              data-default={!state.verify?.nofx || undefined}
              onClick={() => send({ cmd: "leave" }, port ?? undefined)}
            >
              {t("cancel")}
            </Button>
            <Button variant="secondary" onClick={() => send({ cmd: "open_confirm" }, port ?? undefined)}>
              {t("verifyContinue")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
