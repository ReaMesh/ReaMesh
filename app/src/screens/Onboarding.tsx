import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { AnimatePresence, motion } from "motion/react";
import { ChevronLeft, ExternalLink, Globe, Wifi, type LucideIcon } from "lucide-react";
import { open } from "@tauri-apps/plugin-dialog";
import { openUrl } from "@tauri-apps/plugin-opener";
import { Button } from "@/components/ui/button";
import { FirewallNotice } from "@/components/FirewallNotice";
import { Divider, Group, ScreenTitle } from "@/components/Group";
import { PathField } from "@/components/PathField";
import { ProfileFields } from "@/components/ProfileEditor";
import { PICTURE_FIT, ProjectPicture, type Phase } from "@/components/ProjectPicture";
import { QuietButton } from "@/components/QuietButton";
import { SwapText } from "@/components/Swap";
import { useAnswerKeys } from "@/lib/answerKeys";
import { MIN_REAPER } from "@/lib/format";
import { t } from "@/lib/i18n";
import {
  getReaperPath,
  installError,
  installExtension,
  refreshStatus,
  setReaperPath,
  tooOldReaper,
  type ReaperStatus,
} from "@/lib/install";
import { useProfile } from "@/lib/profile";
import { portableReaper, showReaper, useReaper } from "@/lib/reaper";
import { cn } from "@/lib/utils";

// First-run setup, kept to three steps: who you are, how you work together, and
// REAPER. The last one asks only for what REAPER needs next and moves on by itself:
// found, extension installed, restarted. Once REAPER starts with the extension, the
// waiting screen has the rest (BeforeReaper).

const STEPS = ["welcome", "together", "reaper"] as const;
const REAPER = STEPS.indexOf("reaper");

const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;
const EASE_OUT = [0.16, 1, 0.3, 1] as const;

const LOCATE_POLL_MS = 2000;

/** The step someone was at when another screen took the window: on Windows and
 *  Linux, Settings does. */
let left: number | null = null;

/** The step before REAPER someone was at when the app quit: a name alone doesn't
 *  say that they have been through the rest. */
const STEP_KEY = "reamesh.setupStep";

function keptStep(): number | null {
  try {
    const kept = localStorage.getItem(STEP_KEY);
    return kept === null ? null : Math.min(REAPER, Math.max(0, Number(kept) || 0));
  } catch {
    return null; // storage unavailable
  }
}

function keepStep(step: number | null) {
  try {
    if (step === null) localStorage.removeItem(STEP_KEY);
    else localStorage.setItem(STEP_KEY, String(step));
  } catch {
    // Storage unavailable: the setup starts over.
  }
}

/** As tall as its content, gliding to a new height instead of jumping. */
function Glide({ children }: { children: ReactNode }) {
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
      className="shrink-0"
      // Clips what doesn't fit yet, but not the rings around fields and swatches.
      style={{ clipPath: "inset(0 -8px -6px)" }}
      initial={false}
      animate={{ height }}
      transition={FOLD}
    >
      <div ref={inner}>{children}</div>
    </motion.div>
  );
}

const APPEAR = {
  initial: { opacity: 0, y: 4, filter: "blur(4px)" },
  animate: { opacity: 1, y: 0, filter: "blur(0px)" },
  exit: { opacity: 0, filter: "blur(4px)", transition: { duration: 0.12, ease: EASE_OUT } },
  transition: { duration: 0.28, ease: EASE_OUT },
} as const;

const BODY = "text-[13px] leading-5 text-balance text-muted-foreground";
const NOTE = "pt-2 text-center text-[12px] leading-normal text-balance";

function Way({ icon: Icon, title, sub }: { icon: LucideIcon; title: string; sub: string }) {
  return (
    <div className="flex min-h-[52px] items-center gap-3 px-3 py-2">
      <span className="grid size-8 shrink-0 place-items-center rounded-full bg-foreground/10 text-foreground/80">
        <Icon className="size-4" aria-hidden="true" />
      </span>
      <div className="min-w-0 flex-1">
        <p className="text-[13px] leading-[18px]">{title}</p>
        <p className="text-pretty text-[12px] leading-4 text-muted-foreground">{sub}</p>
      </div>
    </div>
  );
}

/** The two guests of the picture. What the internet takes is said where it is
 *  needed, in the Lobby and in Settings: it takes the others, so it can't be done
 *  here. */
function Ways() {
  return (
    <Group>
      <Way icon={Wifi} title={t("sameNetwork")} sub={t("sameNetworkSub")} />
      <Divider />
      <Way icon={Globe} title={t("relaySettings")} sub={t("overInternetSub")} />
    </Group>
  );
}

/** Where the REAPER step stands: the picture's phase, and a REAPER that is too old
 *  for the extension. */
type View = Phase | "outdated";

type Page = {
  title: string;
  body?: string;
  below?: ReactNode;
  label: string;
  /** It opens a website. */
  web?: boolean;
  act: () => void;
};

export function Onboarding({
  status,
  connected,
  onDone,
}: {
  status: ReaperStatus;
  /** A running REAPER has answered. */
  connected: boolean;
  /** REAPER is starting or has answered; `tile` is where the picture's R is. */
  onDone: (tile?: DOMRect) => void;
}) {
  const profile = useProfile();
  const name = profile.name.trim();
  // Whoever has a name and got as far as REAPER has been here before: only that is
  // left to set up.
  const [begun] = useState(() => left ?? keptStep());
  const [intro] = useState(!name || begun !== null);
  const [step, setStep] = useState(intro ? (name ? (begun ?? 0) : 0) : REAPER);
  useEffect(() => {
    if (intro) keepStep(step < REAPER ? step : null);
  }, [intro, step]);
  const busy = useRef(false);
  /** Why the last try didn't work, until the next one. */
  const [failed, setFailed] = useState<unknown>();
  const error = failed === undefined ? "" : installError(failed);
  const { need, launch } = useReaper(status.installed);

  const over = step === REAPER && (connected || (status.installed && need === "wait"));
  const tooOld = tooOldReaper(status);
  const now: View =
    STEPS[step] !== "reaper"
      ? STEPS[step]
      : status.installed && (need === "open" || need === "restart")
        ? need
        : status.reaperFound
          ? tooOld
            ? "outdated"
            : "install"
          : "locate";
  // It leaves with the page it had.
  const last = useRef(now);
  if (!over) last.current = now;
  const view = last.current;
  const phase: Phase = view === "outdated" ? "install" : view;

  const back = useRef<number | null>(null);
  back.current = intro && !over ? step : null;
  useEffect(() => {
    left = null;
    return () => {
      left = back.current;
    };
  }, []);

  const tile = useRef<HTMLDivElement>(null);
  const done = useRef(onDone);
  done.current = onDone;
  useLayoutEffect(() => {
    if (over) done.current(tile.current?.getBoundingClientRect());
  }, [over]);

  // REAPER (or its update) may turn up at any moment: nobody has to press "check
  // again".
  useEffect(() => {
    if (view !== "locate" && view !== "outdated") return;
    const id = setInterval(refreshStatus, LOCATE_POLL_MS);
    return () => clearInterval(id);
  }, [view]);

  // A portable REAPER keeps its data next to itself. While one runs, that is the
  // one meant, unless someone chose a folder.
  const own = getReaperPath() !== null;
  const chose = useRef(false);
  const search = step === REAPER && !status.installed && !own;
  useEffect(() => {
    if (!search) return;
    let live = true;
    const look = async () => {
      const dir = await portableReaper();
      if (!live || chose.current || !dir) return;
      await setReaperPath(dir).then(refreshStatus, () => {});
    };
    void look();
    const id = setInterval(look, LOCATE_POLL_MS);
    return () => {
      live = false;
      clearInterval(id);
    };
  }, [search]);

  const setFolder = async (dir: string | null) => {
    chose.current = true;
    setFailed(undefined);
    try {
      await setReaperPath(dir);
    } catch (e) {
      setFailed(e);
      return;
    }
    await refreshStatus();
  };
  const pick = async () => {
    const dir = await open({ directory: true, title: t("locateReaperFolder") });
    if (typeof dir === "string") await setFolder(dir);
  };
  const install = async () => {
    // Installing takes a moment at most, so the button shows no busy state;
    // the flag only swallows a double click.
    if (busy.current) return;
    busy.current = true;
    setFailed(undefined);
    try {
      await installExtension();
      await refreshStatus();
    } catch (e) {
      setFailed(e);
    } finally {
      busy.current = false;
    }
  };
  const forward = () => name && setStep(step + 1);
  const goBack = intro && step > 0 && !over ? () => setStep(step - 1) : undefined;

  // The folder is only worth a look when something about it may be wrong.
  const wrong = view === "install" && !status.isReaperDir;
  const folder = (own || wrong || /^(no_permission|folder_gone):/.test(String(failed))) && (
    <PathField
      path={status.resourcePath}
      action={
        !wrong && (
          <Button variant="ghost" size="sm" className="h-7 shrink-0 px-2.5 text-[12px]" onClick={pick}>
            {t("change")}
          </Button>
        )
      }
    />
  );
  const place = (more?: ReactNode) => {
    const links = (
      <>
        {more}
        {own && <QuietButton onClick={() => setFolder(null)}>{t("useDefault")}</QuietButton>}
      </>
    );
    return (
      <>
        {folder}
        {wrong && !error && <p className={cn(NOTE, "text-amber-500")}>{t("notReaperDirWarning")}</p>}
        {error && (
          <p role="alert" className={cn(NOTE, "text-red-400")}>
            {error}
          </p>
        )}
        {(more || own) && (
          <div className={cn("flex flex-wrap justify-center gap-x-3", folder && "pt-2")}>{links}</div>
        )}
      </>
    );
  };
  const anyway = <QuietButton onClick={install}>{t("installAnyway")}</QuietButton>;
  const download = () => openUrl("https://www.reaper.fm/download.php");
  const page: Page = {
    welcome: {
      title: t("welcome"),
      body: t("tagline"),
      below: <ProfileFields large autoFocus onDone={forward} />,
      label: t("next"),
      act: forward,
    },
    together: {
      title: t("togetherTitle"),
      body: t("togetherBody"),
      below: <Ways />,
      label: t("next"),
      act: forward,
    },
    locate: {
      title: t("reaperNotFound"),
      body: t("reaperNotFoundBody"),
      below: place(!folder && <QuietButton onClick={pick}>{t("haveReaper")}</QuietButton>),
      label: t("downloadReaper"),
      web: true,
      act: download,
    },
    outdated: {
      title: t("reaperOutdatedTitle"),
      body: t("reaperOutdatedBody", { min: MIN_REAPER, version: tooOld ?? "" }),
      below: place(anyway),
      label: t("getReaperUpdate"),
      web: true,
      act: download,
    },
    install: {
      title: t("connectReaper"),
      body: t("connectReaperBody"),
      below: wrong ? place(anyway) : folder || error ? place() : undefined,
      label: wrong ? t("chooseFolder") : t("installExtension"),
      act: wrong ? pick : install,
    },
    restart: {
      title: t("restartReaperStep"),
      body: t("restartAfterInstall"),
      label: t("reaperBusyShow"),
      act: showReaper,
    },
    open: {
      title: t("allSet"),
      body: t("openReaperBody"),
      below: <FirewallNotice />,
      label: t("openReaper"),
      act: launch,
    },
  }[view];
  useAnswerKeys(!over, page.act, goBack);

  return (
    <div className="flex min-h-0 flex-1 flex-col">
      <div className="flex min-h-0 flex-1 flex-col overflow-y-auto">
        <ProjectPicture
          phase={phase}
          me={{ name: name || t("youBadge"), color: profile.color }}
          tile={tile}
          className={PICTURE_FIT}
        />

        <div className="my-auto shrink-0 px-6 pt-5">
          <Glide>
            <div className={cn(step === REAPER && "min-h-[96px]")}>
              {/* Only what a new page says is read out, not its fields. */}
              <div aria-live="polite" className="text-center">
                <AnimatePresence mode="wait" initial={false}>
                  <motion.div key={view} {...APPEAR}>
                    {intro && <p className="sr-only">{t("setupStep", { n: step + 1, total: STEPS.length })}</p>}
                    <ScreenTitle className="text-balance">{page.title}</ScreenTitle>
                    {page.body && <p className={cn("mt-1.5", BODY)}>{page.body}</p>}
                  </motion.div>
                </AnimatePresence>
              </div>
              <AnimatePresence mode="wait" initial={false}>
                {page.below && (
                  <motion.div key={view} className="pt-4" {...APPEAR}>
                    {page.below}
                  </motion.div>
                )}
              </AnimatePresence>
            </div>
          </Glide>
        </div>
      </div>

      <div className="shrink-0 px-4 pb-4">
        {/* REAPER sets its own pace, so the dots end before it. */}
        <div
          aria-hidden="true"
          className={cn(
            "flex h-[42px] items-center justify-center gap-1.5 transition-opacity duration-300",
            (!intro || step === REAPER) && "opacity-0",
          )}
        >
          {STEPS.map((s, i) => (
            <span
              key={s}
              className={cn(
                "size-1.5 rounded-full transition-colors duration-300",
                i === step ? "bg-foreground" : "bg-foreground/20",
              )}
            />
          ))}
        </div>
        <div className="flex">
          <AnimatePresence initial={false}>
            {intro && step > 0 && (
              <motion.div
                key="back"
                className="shrink-0"
                initial={{ width: 0, opacity: 0 }}
                animate={{ width: 44, opacity: 1 }}
                exit={{ width: 0, opacity: 0 }}
                transition={FOLD}
              >
                <Button variant="secondary" size="icon" aria-label={t("back")} onClick={goBack}>
                  <ChevronLeft aria-hidden="true" />
                </Button>
              </motion.div>
            )}
          </AnimatePresence>
          <Button
            className="relative min-w-0 flex-1"
            disabled={view === "welcome" && !name}
            onClick={page.act}
          >
            <SwapText value={page.label}>{page.label}</SwapText>
            {page.web && <ExternalLink className="size-3.5" aria-hidden="true" />}
          </Button>
        </div>
      </div>
    </div>
  );
}
