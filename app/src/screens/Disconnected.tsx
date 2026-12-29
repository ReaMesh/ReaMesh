import { useEffect, useState } from "react";
import { motion } from "motion/react";
import { Button } from "@/components/ui/button";
import { FirewallNotice } from "@/components/FirewallNotice";
import { ScanSpinner } from "@/components/ScanSpinner";
import { t } from "@/lib/i18n";
import { showReaper, SLOW_START_MS, usePortTrouble, useReaper } from "@/lib/reaper";
import { cn } from "@/lib/utils";

// Show this screen until a local REAPER instance answers. `closed` distinguishes
// a lost connection from first-run setup, and `found` drives the handoff state.
export function Disconnected({
  found = false,
  closed = false,
  closedWasSession = false,
  from,
}: {
  found?: boolean;
  closed?: boolean;
  closedWasSession?: boolean;
  /** Right after the first-run setup: where its R was, null if it showed none. */
  from?: DOMRect | null;
}) {
  const arriving = from !== undefined;
  const portless = usePortTrouble();
  // The setup ends when REAPER starts, so that is what it does until the first
  // check has answered.
  const { need = arriving ? "wait" : undefined, launch } = useReaper();
  // It runs, but without the extension: opening it again wouldn't help.
  const restart = !found && need === "restart";
  // A REAPER that just closed runs a moment longer, which looks like one that
  // is starting: only once it was gone does a running one count as that.
  const [gone, setGone] = useState(!closed || arriving);
  if (!gone && need === "open") setGone(true);
  const running = need === "wait" && gone;
  const [slow, setSlow] = useState(false);
  useEffect(() => {
    setSlow(false);
    if (!running) return;
    const id = setTimeout(() => setSlow(true), SLOW_START_MS);
    return () => clearTimeout(id);
  }, [running]);
  const starting = running && !slow;
  const title = found
    ? t("reaperFound")
    : restart
      ? t("restartReaperStep")
      : starting
        ? t("reaperStarting")
        : closed && !running
          ? t("reaperClosed")
          : t("waitingForReaper");
  // The title and the button say what to do; a line below only when there is
  // something they can't say.
  const body = restart
    ? t("restartReaperBody")
    : found
      ? ""
      : running && slow && !portless
        ? t("reaperBusyHint")
        : closed && closedWasSession
          ? t("reaperClosedSession")
          : "";
  // Nothing to press while REAPER starts or has answered.
  const idle = found || starting;
  const show = restart || (running && slow);
  return (
    <div className="relative flex flex-1 flex-col items-center [justify-content:safe_center] overflow-y-auto gap-6 px-10 text-center">
      <ScanSpinner found={found} from={from} />

      <motion.div
        className="flex w-full flex-col items-center gap-6"
        initial={arriving ? { opacity: 0, y: 4, filter: "blur(4px)" } : false}
        animate={{ opacity: 1, y: 0, filter: "blur(0px)", transitionEnd: { filter: "none" } }}
        transition={{ delay: 0.2, duration: 0.28, ease: [0.16, 1, 0.3, 1] }}
      >
        <div className="space-y-1.5">
          <h2 className="text-[15px] font-semibold">{title}</h2>
          {body && <p className="text-[13px] leading-relaxed text-muted-foreground">{body}</p>}
        </div>

        <div className="flex w-full max-w-[240px] flex-col gap-3">
          <div
            className={cn("transition-opacity duration-200", idle && "pointer-events-none opacity-0")}
            aria-hidden={idle}
          >
            <Button
              className="w-full"
              disabled={idle}
              onClick={
                show
                  ? showReaper
                  : () => {
                      setGone(true);
                      void launch();
                    }
              }
            >
              {show ? t("reaperBusyShow") : t("openReaper")}
            </Button>
          </div>
          {/* Explain why a loaded extension may still be unreachable. */}
          {portless && !found && (
            <p role="status" className="text-left text-[12px] leading-normal text-amber-500">
              {t("portTrouble")}
            </p>
          )}
          {/* Show firewall advice before Windows opens its permission dialog. */}
          {!found && <FirewallNotice dismissible className="mt-5" />}
        </div>
      </motion.div>
    </div>
  );
}
