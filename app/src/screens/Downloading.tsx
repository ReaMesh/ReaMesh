import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { Crown } from "lucide-react";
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
import { ArrivingProject, type ArrivingPhase } from "@/components/ArrivingProject";
import { BottomBar, ScreenTitle } from "@/components/Group";
import { SlowHostLine } from "@/components/LinkNotice";
import { PeerAvatar } from "@/components/PeerAvatar";
import { SwapText } from "@/components/Swap";
import { PluginBox, PluginRow } from "@/components/TrustDialog";
import { Hint } from "@/components/Hint";
import { send } from "@/lib/connection";
import { formatBytes, formatPercent, useTransfer } from "@/lib/format";
import { resolveLang, t } from "@/lib/i18n";
import { displayName, type ExtState, type Peer } from "@/lib/types";
import { cn } from "@/lib/utils";

const EASE_OUT = [0.16, 1, 0.3, 1] as const;

// Three stages: connecting, downloading, and opening the project in REAPER.
// Phase 3 is the brief completion state owned by App.
function phaseIndex(state: ExtState): number {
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
  if (rate <= 0 || remaining <= 0) return null;
  const s = remaining / rate;
  if (s < 90) return t("etaAboutSeconds", { s: Math.max(1, Math.round(s)) });
  return t("etaAboutMinutes", { m: Math.round(s / 60) });
}

const LINE_SWAP = {
  initial: { opacity: 0, filter: "blur(2px)" },
  animate: { opacity: 1, filter: "blur(0px)" },
  exit: { opacity: 0, filter: "blur(2px)" },
  transition: { duration: 0.2, ease: EASE_OUT },
} as const;

// App holds `done` briefly after the project opens so the completion animation
// can finish before the session screen appears.
export function Downloading({
  state,
  done = false,
  port,
}: {
  state: ExtState;
  done?: boolean;
  port?: number | null;
}) {
  const phase = done ? 3 : phaseIndex(state);
  const lang = resolveLang();
  const progress = state.progress || 0;
  const doneBytes = state.done_bytes || 0;
  const total = state.total_bytes || 0;
  const { rate, stalled } = useTransfer(doneBytes, total);
  const remainingTime = stalled ? null : eta(total - doneBytes, rate);
  const whole = progress >= 1;
  const stuck = phase === 1 && stalled && !whole;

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

  const people = othersIn(state);
  const sending = sendingNow(state);
  const file = fileName(state.current_file);

  // One number next to the narration: how much of it is here.
  const detail =
    phase === 1 && total > 0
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
            : remainingTime || (state.verify ? "" : t("downloadingProject"))
          : t("connectingToHost");
  // Only animate when the status type changes. ETA updates stay in place.
  const lineKey = phase === 1 ? (remainingTime ? "eta" : "dl") : String(phase);

  return (
    <div className="flex min-h-0 flex-1 flex-col overflow-y-auto text-center">
      {/* Takes what the text leaves, up to the height of the project drawn in it. */}
      <div
        role="progressbar"
        aria-label={t("downloadProgress")}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuenow={phase === 1 ? Math.round(progress * 100) : undefined}
        className="flex max-h-[110vw] min-h-[132px] flex-1 flex-col"
      >
        <ArrivingProject
          phase={picture}
          share={share}
          senders={people.filter((p) => sending.has(p.id))}
          file={file}
          pale={stuck}
          className="flex-1"
        />
      </div>

      <div className="relative shrink-0 px-5">
        {/* Over the end of the picture, so the waits without a number leave no hole. */}
        <div aria-hidden="true" className="-mt-8 flex h-14 items-end justify-center">
          <AnimatePresence initial={false}>
            {(picture === "arriving" || picture === "arrived") && !state.verify && (
              <motion.p
                key="percent"
                initial={{ opacity: 0, y: 4, filter: "blur(4px)" }}
                animate={{ opacity: 1, y: 0, filter: "blur(0px)" }}
                exit={{ opacity: 0, filter: "blur(4px)", transition: { duration: 0.15 } }}
                transition={{ duration: 0.28, ease: EASE_OUT }}
                className="text-[48px] leading-[52px] font-semibold tracking-[-0.03em] tabular-nums [word-spacing:-0.05em]"
              >
                <GlidingPercent share={share} />
              </motion.p>
            )}
          </AnimatePresence>
        </div>
        <Hint label={state.session || undefined} overflowOnly>
          <ScreenTitle data-name className="mt-1 truncate">{state.session || t("sessionFallback")}</ScreenTitle>
        </Hint>
        {/* Read out from here, without the bytes that change all the time. */}
        <p className="sr-only" role="status" aria-live="polite">
          {line}
        </p>
        {phase === 1 && file && <p className="sr-only">{file}</p>}
        {/* As high as the longest warning, so nothing around it ever moves. */}
        <div className="relative mt-1.5 h-[58px] text-[13px] leading-5 tabular-nums">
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
          {phase === 1 && <SlowHostLine peers={state.peers} />}
        </div>
      </div>

      {/* Whom you'll meet. The host alone is already at the edge, by name. */}
      <div className="mt-auto flex h-6 shrink-0 justify-center">
        <WhoIsThere people={picture === "arriving" && people.length === 1 ? [] : people} />
      </div>

      {/* The verification dialog below has its own Cancel; one is enough. */}
      <BottomBar className={cn("pt-4", state.verify && "invisible")}>
        <Button
          variant="secondary"
          className="flex-1"
          onClick={() => send({ cmd: "leave" }, port ?? undefined)}
          // Allow cancellation during stalls. Disable it only while REAPER is
          // actively opening the project.
          disabled={!stalled && phase >= 2}
        >
          {t("cancel")}
        </Button>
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
          <DialogFooter>
            <Button
              variant="secondary"
              onClick={() => send({ cmd: "leave" }, port ?? undefined)}
            >
              {t("cancel")}
            </Button>
            <Button
              onClick={() => send({ cmd: "open_confirm" }, port ?? undefined)}
            >
              {t("verifyContinue")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
