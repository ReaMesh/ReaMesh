import { useState } from "react";
import { AnimatePresence, motion } from "motion/react";
import { Popover } from "radix-ui";
import { toast } from "sonner";
import { ArcRing } from "@/components/ArcRing";
import { Button } from "@/components/ui/button";
import { Hint } from "@/components/Hint";
import { PopSurface, popPanel } from "@/components/ui/pop";
import { currentScreen } from "@/lib/focus";
import { t } from "@/lib/i18n";
import { ownTitleBar } from "@/lib/platform";
import { checkForUpdate, restartToUpdate, updateBroke, useInSession, useUpdate } from "@/lib/updater";
import { cn, focusRing } from "@/lib/utils";

// The update's only presence on screen outside Settings, next to the wordmark:
// a small ring while a newer build downloads in the background, then a quiet
// "Update" chip with the restart in a popover under it, amber when the download
// or the installation failed. Nothing at all while idle, checking or up to
// date, nor after a check without an answer, and never a dialog of its own.
export function UpdateIndicator({ className }: { className?: string }) {
  const update = useUpdate();
  const pct = Math.round(update.progress * 100);
  return (
    <div className={cn("flex items-center", className)}>
      <AnimatePresence mode="wait" initial={false}>
        {update.phase === "downloading" && (
          <Hint key="ring" label={t("updateDownloadingTip", { version: update.version, pct })}>
            <motion.span
              role="progressbar"
              aria-label={t("updateDownloading", { version: update.version })}
              aria-valuenow={update.progress > 0 ? pct : undefined}
              className="relative block size-3.5"
              initial={{ opacity: 0, scale: 0.6 }}
              animate={{ opacity: 1, scale: 1 }}
              exit={{ opacity: 0, scale: 0.6 }}
              transition={{ type: "spring", stiffness: 400, damping: 30 }}
            >
              <ArcRing
                size={14}
                radius={5.5}
                strokeWidth={1.6}
                spinning={update.progress <= 0}
                progress={update.progress}
                color="var(--muted-foreground)"
              />
            </motion.span>
          </Hint>
        )}
        {(update.phase === "ready" || updateBroke(update)) && (
          <motion.span
            key={update.phase}
            initial={{ opacity: 0, scale: 0.8 }}
            animate={{ opacity: 1, scale: 1 }}
            exit={{ opacity: 0, scale: 0.8 }}
            transition={{ type: "spring", stiffness: 400, damping: 30 }}
          >
            {update.phase === "ready" ? (
              <ReadyChip version={update.version} canRestart={update.can_restart} />
            ) : (
              <FailedChip />
            )}
          </motion.span>
        )}
      </AnimatePresence>
    </div>
  );
}

// The chip stays where it is and the restart opens under it, on the surface and
// with the motion of the app's other small popups (components/ui/menu.tsx): it
// grows out of the chip and never covers the title bar. It leaves the way it
// came, but starts at once, on the curve the tooltips close with.
const CLOSE = "data-[state=closed]:duration-160 data-[state=closed]:ease-[cubic-bezier(0.4,0,1,1)]";
const SURFACE_CLOSE =
  "group-data-[state=closed]/pop:duration-160 group-data-[state=closed]/pop:ease-[cubic-bezier(0.4,0,1,1)]";
function Chip({
  warn,
  title,
  text,
  action,
}: {
  warn?: boolean;
  title: string;
  text?: string;
  action?: { label: string; busy?: boolean; act: () => void };
}) {
  const [open, setOpen] = useState(false);
  return (
    <Popover.Root open={open} onOpenChange={setOpen}>
      <Popover.Trigger asChild>
        <button
          type="button"
          aria-label={warn ? title : undefined}
          className={cn(
            "flex h-[22px] items-center gap-1.5 rounded-full pr-2 pl-[7px] text-[11.5px] font-medium transition-colors",
            warn
              ? "bg-amber-500/[0.13] text-amber-500 hover:bg-amber-500/20 data-[state=open]:bg-amber-500/20"
              : "bg-found/[0.13] text-found hover:bg-found/20 data-[state=open]:bg-found/20",
            focusRing,
          )}
        >
          <span aria-hidden="true" className="size-1.5 rounded-full bg-current" />
          {t("updateChip")}
        </button>
      </Popover.Trigger>
      <Popover.Portal>
        <Popover.Content
          side="bottom"
          // Beside the left-hand wordmark it lines up with the chip's edge. The
          // centred macOS wordmark leaves no room for that, so there it sits
          // centred under the chip, and still grows out of it.
          align={ownTitleBar ? "start" : "center"}
          sideOffset={6}
          collisionPadding={12}
          aria-label={title}
          // Focus goes to the panel, not to a button a stray Enter would press.
          onOpenAutoFocus={(e) => {
            e.preventDefault();
            (e.currentTarget as HTMLElement).focus({ preventScroll: true });
          }}
          className={cn(popPanel, CLOSE, "w-60 p-3")}
        >
          <PopSurface className={cn("origin-(--radix-popover-content-transform-origin)", SURFACE_CLOSE)} />
          <p className="text-[13px] font-semibold">{title}</p>
          {text && <p className="mt-0.5 text-[12px] text-muted-foreground">{text}</p>}
          {action && (
            <div className="mt-3 flex justify-end gap-1.5">
              <Button
                variant="ghost"
                size="sm"
                className="h-7 px-2.5 text-[12px] text-muted-foreground"
                onClick={() => setOpen(false)}
              >
                {t("later")}
              </Button>
              <Button size="sm" className="h-7 px-3 text-[12px]" disabled={action.busy} onClick={action.act}>
                {action.label}
              </Button>
            </div>
          )}
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}

function ReadyChip({ version, canRestart }: { version: string; canRestart: boolean }) {
  const [restarting, setRestarting] = useState(false);
  // The app closes and comes back, which looks like leaving. A session lives in
  // REAPER and stays up, in whichever REAPER it runs, so that is what the
  // popover says while there is one.
  const inSession = useInSession();

  const restart = async () => {
    setRestarting(true);
    try {
      await restartToUpdate();
    } catch {
      setRestarting(false);
      toast.error(t("updateFailed"));
    }
  };

  return (
    <Chip
      title={t("updateReadyTitle", { version })}
      text={!canRestart ? t("updateAfterSession") : inSession ? t("updateSessionStays") : t("updateRestartHint")}
      action={canRestart ? { label: t("restartNow"), busy: restarting, act: restart } : undefined}
    />
  );
}

function FailedChip() {
  const again = () => {
    checkForUpdate();
    // The chip goes away with this: the keyboard goes on at the screen below.
    currentScreen()?.focus({ preventScroll: true });
  };
  return <Chip warn title={t("updateFailed")} action={{ label: t("tryAgain"), act: again }} />;
}
