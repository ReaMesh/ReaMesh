import { useState } from "react";
import { createPortal } from "react-dom";
import { AnimatePresence, motion } from "motion/react";
import { ArcRing } from "@/components/ArcRing";
import { ScreenTitle } from "@/components/Group";
import { ProjectPicture, type Phase } from "@/components/ProjectPicture";
import { TILE, TILE_LOOK } from "@/components/ScanSpinner";
import { FG_COLOR } from "@/lib/colors";
import { t } from "@/lib/i18n";
import type { ReaperStatus } from "@/lib/install";
import { useProfile } from "@/lib/profile";
import type { ReaperNeed } from "@/lib/reaper";
import type { Instance } from "@/lib/types";
import { cn } from "@/lib/utils";

// How things stand between ReaMesh and REAPER, in one word: the top of the
// REAPER topic, with the setup's picture of it.

export type ReaperCase =
  /** No REAPER on this computer. */
  | "notFound"
  /** The chosen folder isn't REAPER's, or isn't there while a REAPER answers. */
  | "folder"
  /** No extension in it, and no REAPER answers. */
  | "missing"
  /** Another build's extension lies there. */
  | "outdated"
  /** The extension runs, but this REAPER is too old for it. */
  | "tooOld"
  /** REAPER runs without the extension, or with an older copy of it. */
  | "restart"
  | "connected"
  | "closed"
  /** It runs with the extension and should answer any moment. */
  | "waiting";

/** Undefined until the first check has answered. */
export function reaperCase(
  status: ReaperStatus | null | undefined,
  instance: Instance | null,
  loadedOld: boolean,
  need: ReaperNeed | undefined,
): ReaperCase | undefined {
  if (!status) return undefined;
  // Whatever the folder holds: it may be another REAPER that answers, or one
  // that still runs with the extension just removed.
  const answers = !!instance?.state;
  if (!status.reaperFound) return answers ? "folder" : "notFound";
  if (!status.isReaperDir) return "folder";
  if (!status.installed && !answers) return "missing";
  if (status.installed && !status.upToDate) return "outdated";
  if (instance?.state?.unsupported) return "tooOld";
  if (loadedOld || need === "restart") return "restart";
  if (answers) return "connected";
  return need === "open" ? "closed" : need === "wait" ? "waiting" : undefined;
}

export function reaperTitle(c: ReaperCase): string {
  switch (c) {
    case "notFound":
      return t("reaperNotFound");
    case "folder":
      return t("reaperFolderCheck");
    case "missing":
      return t("extMissingTitle");
    case "outdated":
      return t("extBundledOldTitle");
    case "tooOld":
      return t("reaperOutdatedTitle");
    case "restart":
      return t("restartReaperStep");
    case "connected":
      return t("reaperConnected");
    case "closed":
      return t("reaperIsClosed");
    case "waiting":
      return t("waitingForReaper");
  }
}

const PHASE: Record<ReaperCase, Phase> = {
  notFound: "locate",
  folder: "locate",
  missing: "install",
  outdated: "restart",
  tooOld: "restart",
  restart: "restart",
  connected: "restart",
  closed: "open",
  waiting: "restart",
};

/** On the R's tile: the tab's dot when the R is in REAPER but doesn't work
 *  there, a ring in its place while REAPER hasn't answered. */
function TileMark({ now }: { now: ReaperCase | undefined }) {
  const mark =
    now === "waiting" ? "ring" : now === "outdated" || now === "tooOld" || now === "restart" ? "dot" : undefined;
  return (
    <AnimatePresence initial={false}>
      {mark && (
        <motion.span
          key={mark}
          className={
            mark === "ring"
              ? cn("absolute inset-0", TILE_LOOK)
              : "absolute -top-1.5 -right-1.5 size-4 rounded-full bg-amber-500 ring-[5px] ring-card"
          }
          initial={{ opacity: 0, scale: mark === "ring" ? 1 : 0.5 }}
          animate={{ opacity: 1, scale: 1 }}
          exit={{ opacity: 0 }}
          transition={{ duration: 0.2, ease: "easeOut" }}
        >
          {mark === "ring" && (
            <ArcRing size={TILE} radius={13} strokeWidth={3} spinning color={FG_COLOR} track={false} />
          )}
        </motion.span>
      )}
    </AnimatePresence>
  );
}

export function ReaperHead({
  now,
  line,
  action,
}: {
  now: ReaperCase | undefined;
  line?: string;
  action?: React.ReactNode;
}) {
  const profile = useProfile();
  const [tile, setTile] = useState<HTMLDivElement | null>(null);
  return (
    <div className="flex flex-col items-center">
      <div aria-hidden="true" className="relative h-[124px] w-full overflow-hidden">
        {/* The setup's picture at half its size. */}
        <div className="absolute top-0 left-1/2 h-[200%] w-[200%] origin-top -translate-x-1/2 scale-50">
          {now && <ProjectPicture phase={PHASE[now]} me={profile} tile={setTile} still className="size-full" />}
        </div>
      </div>
      {tile && createPortal(<TileMark now={now} />, tile)}
      <div aria-live="polite" className="min-h-[52px] w-full text-center">
        <AnimatePresence mode="wait" initial={false}>
          {now && (
            <motion.div
              key={now}
              initial={{ opacity: 0, y: 4, filter: "blur(4px)" }}
              animate={{ opacity: 1, y: 0, filter: "blur(0px)" }}
              exit={{ opacity: 0, filter: "blur(4px)", transition: { duration: 0.12 } }}
              transition={{ duration: 0.28, ease: [0.16, 1, 0.3, 1] }}
            >
              <ScreenTitle as="h2" className="text-balance">{reaperTitle(now)}</ScreenTitle>
              {line && <p className="mt-1 text-[13px] leading-5 text-balance text-muted-foreground">{line}</p>}
              {action && <div className="pt-3">{action}</div>}
            </motion.div>
          )}
        </AnimatePresence>
      </div>
    </div>
  );
}
