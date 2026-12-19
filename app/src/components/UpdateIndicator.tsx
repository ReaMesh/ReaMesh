import { useState } from "react";
import { AnimatePresence, motion } from "motion/react";
import { Popover } from "radix-ui";
import { toast } from "sonner";
import { ArcRing } from "@/components/ArcRing";
import { Button } from "@/components/ui/button";
import { Hint } from "@/components/Hint";
import { t } from "@/lib/i18n";
import { ownTitleBar } from "@/lib/platform";
import { restartToUpdate, useUpdate } from "@/lib/updater";
import { cn, focusRing } from "@/lib/utils";

// The update's only presence on screen outside Settings, next to the wordmark:
// a small ring while a newer build downloads in the background, then a quiet
// "Update" chip with the restart in a popover under it. Nothing at all while
// idle, checking or up to date, and never a toast or a dialog of its own.
export function UpdateIndicator({ className }: { className?: string }) {
  const update = useUpdate();
  const pct = Math.round(update.progress * 100);
  return (
    <div className={cn("flex items-center", className)}>
      <AnimatePresence mode="wait" initial={false}>
        {update.phase === "downloading" && (
          <Hint key="ring" label={t("updateDownloadingTip", { version: update.version, pct })}>
            <motion.span
              role="status"
              aria-label={t("updateDownloadingTip", { version: update.version, pct })}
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
        {update.phase === "ready" && (
          <motion.span
            key="chip"
            initial={{ opacity: 0, scale: 0.8 }}
            animate={{ opacity: 1, scale: 1 }}
            exit={{ opacity: 0, scale: 0.8 }}
            transition={{ type: "spring", stiffness: 400, damping: 30 }}
          >
            <ReadyChip version={update.version} canRestart={update.can_restart} />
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
function ReadyChip({ version, canRestart }: { version: string; canRestart: boolean }) {
  const [open, setOpen] = useState(false);
  const [restarting, setRestarting] = useState(false);

  const restart = async () => {
    setRestarting(true);
    try {
      await restartToUpdate();
    } catch (e) {
      setRestarting(false);
      toast.error(String(e));
    }
  };

  return (
    <Popover.Root open={open} onOpenChange={setOpen}>
      <Popover.Trigger asChild>
        <button
          type="button"
          className={cn(
            "flex h-[22px] items-center gap-1.5 rounded-full bg-found/[0.13] pr-2 pl-[7px] text-[11.5px] font-medium text-found transition-colors hover:bg-found/20 data-[state=open]:bg-found/20",
            focusRing,
          )}
        >
          <span aria-hidden="true" className="size-1.5 rounded-full bg-found" />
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
          aria-label={t("updateReadyTitle", { version })}
          // Focus goes to the panel, not to a button a stray Enter would press.
          onOpenAutoFocus={(e) => {
            e.preventDefault();
            (e.currentTarget as HTMLElement).focus({ preventScroll: true });
          }}
          // The panel itself only fades. What grows out of the chip is the
          // surface behind the text: text under a scale that ends at 1 snaps to
          // the pixel grid when the scale goes away, and on a display scaled
          // 125 or 150 % its lines then jump by a pixel.
          className="group relative isolate z-50 w-60 p-[13px] outline-none duration-180 ease-[cubic-bezier(0.16,1,0.3,1)] motion-reduce:animate-none data-[state=closed]:animate-out data-[state=closed]:duration-160 data-[state=closed]:ease-[cubic-bezier(0.4,0,1,1)] data-[state=closed]:fade-out-0 data-[state=open]:animate-in data-[state=open]:fade-in-0"
        >
          <span
            aria-hidden="true"
            className="absolute inset-0 -z-10 origin-(--radix-popover-content-transform-origin) rounded-xl border bg-popover shadow-xl duration-180 ease-[cubic-bezier(0.16,1,0.3,1)] motion-reduce:animate-none group-data-[state=closed]:animate-out group-data-[state=closed]:duration-160 group-data-[state=closed]:ease-[cubic-bezier(0.4,0,1,1)] group-data-[state=closed]:zoom-out-95 group-data-[state=open]:animate-in group-data-[state=open]:zoom-in-95"
          />
          <p className="text-[13px] font-semibold">{t("updateReadyTitle", { version })}</p>
          <p className="mt-0.5 text-[12px] text-muted-foreground">
            {canRestart ? t("updateReloadHint") : t("updateAfterSession")}
          </p>
          {canRestart && (
            <div className="mt-3 flex justify-end gap-1.5">
              <Button
                variant="ghost"
                size="sm"
                className="h-7 px-2.5 text-[12px] text-muted-foreground"
                onClick={() => setOpen(false)}
              >
                {t("later")}
              </Button>
              <Button size="sm" className="h-7 px-3 text-[12px]" disabled={restarting} onClick={restart}>
                {t("restartNow")}
              </Button>
            </div>
          )}
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}
