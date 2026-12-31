import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { AnimatePresence, motion } from "motion/react";
import { ChevronLeft, ExternalLink, Globe, Wifi, type LucideIcon } from "lucide-react";
import { open } from "@tauri-apps/plugin-dialog";
import { openUrl } from "@tauri-apps/plugin-opener";
import { toast } from "sonner";
import { Button } from "@/components/ui/button";
import { FirewallNotice } from "@/components/FirewallNotice";
import { Divider, Group, ScreenTitle } from "@/components/Group";
import { PathField } from "@/components/PathField";
import { ProfileFields } from "@/components/ProfileEditor";
import { ProjectPicture, type Phase } from "@/components/ProjectPicture";
import { SwapText } from "@/components/Swap";
import { t } from "@/lib/i18n";
import { installExtension, refreshStatus, setReaperPath, type ReaperStatus } from "@/lib/install";
import { useProfile } from "@/lib/profile";
import { showReaper, useReaper } from "@/lib/reaper";
import { showTailscaleSteps } from "@/lib/tailscale";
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

function Way({ icon: Icon, title, sub, children }: { icon: LucideIcon; title: string; sub: string; children?: ReactNode }) {
  return (
    <div className="flex min-h-[52px] items-center gap-3 px-3 py-2">
      <span className="grid size-8 shrink-0 place-items-center rounded-full bg-foreground/10 text-foreground/80">
        <Icon className="size-4" aria-hidden="true" />
      </span>
      <div className="min-w-0 flex-1">
        <p className="text-[13px] leading-[18px]">{title}</p>
        <p className="text-pretty text-[12px] leading-4 text-muted-foreground">{sub}</p>
      </div>
      {children}
    </div>
  );
}

/** The two guests of the picture. How it works over the internet is in Settings:
 *  it takes the others, so it can't be done here. */
function Ways() {
  return (
    <Group>
      <Way icon={Wifi} title={t("sameNetwork")} sub={t("sameNetworkSub")} />
      <Divider />
      <Way icon={Globe} title={t("relaySettings")} sub={t("overInternetSub")}>
        <Button
          variant="secondary"
          size="sm"
          className="h-7 shrink-0 px-2.5 text-[12px]"
          onClick={showTailscaleSteps}
        >
          {t("howItWorks")}
        </Button>
      </Way>
    </Group>
  );
}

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
  // Whoever has a name has been here before: only REAPER is left to set up.
  const [intro] = useState(!name || left !== null);
  const [step, setStep] = useState(left ?? (intro ? 0 : REAPER));
  const [busy, setBusy] = useState(false);
  const { need, launch } = useReaper(status.installed);

  const over = step === REAPER && (connected || (status.installed && need === "wait"));
  const now: Phase =
    STEPS[step] !== "reaper"
      ? STEPS[step]
      : status.installed && (need === "open" || need === "restart")
        ? need
        : status.reaperFound
          ? "install"
          : "locate";
  // It leaves with the page it had.
  const last = useRef(now);
  if (!over) last.current = now;
  const phase = last.current;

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

  // REAPER may turn up at any moment: nobody has to press "check again".
  useEffect(() => {
    if (phase !== "locate") return;
    const id = setInterval(refreshStatus, LOCATE_POLL_MS);
    return () => clearInterval(id);
  }, [phase]);

  const pick = async () => {
    const dir = await open({ directory: true, title: t("locateReaperFolder") });
    if (typeof dir !== "string") return;
    try {
      await setReaperPath(dir);
    } catch (e) {
      toast.error(String(e));
      return;
    }
    await refreshStatus();
  };
  const install = async () => {
    // Installing takes a moment at most, so the button shows no busy state;
    // the flag only swallows a double click.
    if (busy) return;
    setBusy(true);
    try {
      await installExtension();
      await refreshStatus();
    } catch (e) {
      toast.error(String(e));
    } finally {
      setBusy(false);
    }
  };
  const forward = () => name && setStep(step + 1);

  const folder = (
    <PathField
      path={status.resourcePath}
      action={
        <Button variant="ghost" size="sm" className="h-7 shrink-0 px-2.5 text-[12px]" onClick={pick}>
          {t("change")}
        </Button>
      }
    />
  );
  const firewall = <FirewallNotice className="items-center text-center" />;
  const page: { title: string; body?: string; below?: ReactNode; label: string; act: () => void } = {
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
      below: folder,
      label: t("downloadReaper"),
      act: () => openUrl("https://www.reaper.fm/download.php"),
    },
    install: {
      title: t("connectReaper"),
      body: t("connectReaperBody"),
      below: (
        <>
          {folder}
          {!status.isReaperDir && (
            <p className="pt-2 text-[12px] leading-normal text-amber-500">{t("notReaperDirWarning")}</p>
          )}
        </>
      ),
      label: t("installExtension"),
      act: install,
    },
    restart: {
      title: t("restartReaperStep"),
      body: t("restartReaperBody"),
      below: firewall,
      label: t("reaperBusyShow"),
      act: showReaper,
    },
    open: {
      title: t("allSet"),
      body: t("openReaperBody"),
      below: firewall,
      label: t("openReaper"),
      act: launch,
    },
  }[phase];

  return (
    <div className="flex min-h-0 flex-1 flex-col overflow-y-auto">
      <ProjectPicture
        phase={phase}
        me={{ name: name || t("youBadge"), color: profile.color }}
        tile={tile}
        className="max-h-[110vw] min-h-[132px] flex-1"
      />

      <div aria-live="polite" className="shrink-0 px-6 pt-5">
        <Glide>
          <AnimatePresence mode="wait" initial={false}>
            <motion.div
              key={phase}
              className={cn("text-center", step === REAPER && "min-h-[122px]")}
              {...APPEAR}
            >
              <ScreenTitle className="text-balance">{page.title}</ScreenTitle>
              {page.body && <p className={cn("mt-1.5", BODY)}>{page.body}</p>}
              {page.below && <div className="pt-4 text-left">{page.below}</div>}
            </motion.div>
          </AnimatePresence>
        </Glide>
      </div>

      <div className="mt-auto shrink-0 px-4 pb-4">
        <div aria-hidden="true" className="flex h-[42px] items-center justify-center gap-1.5">
          {intro &&
            STEPS.map((s, i) => (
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
                <Button
                  variant="secondary"
                  size="icon"
                  aria-label={t("back")}
                  onClick={() => setStep(step - 1)}
                >
                  <ChevronLeft aria-hidden="true" />
                </Button>
              </motion.div>
            )}
          </AnimatePresence>
          <Button
            className="relative min-w-0 flex-1"
            disabled={phase === "welcome" && !name}
            onClick={page.act}
          >
            <SwapText value={page.label}>{page.label}</SwapText>
            {phase === "locate" && <ExternalLink className="size-3.5" aria-hidden="true" />}
          </Button>
        </div>
      </div>
    </div>
  );
}
