import { useState, type ReactNode } from "react";
import { createPortal } from "react-dom";
import { AnimatePresence, motion } from "motion/react";
import { Button } from "@/components/ui/button";
import { BottomBar, ScreenTitle } from "@/components/Group";
import { PICTURE_FIT, ProjectPicture, type Phase } from "@/components/ProjectPicture";
import { SwapText } from "@/components/Swap";
import { useProfile } from "@/lib/profile";

const EASE_OUT = [0.16, 1, 0.3, 1] as const;

/** A page that stands in for the Lobby until something between ReaMesh and REAPER
 *  is put right. It looks like the last step of the first-run setup: the same
 *  picture, what is the matter, and the one thing to do about it. */
export function PicturePage({
  phase,
  warn = false,
  title,
  body,
  note,
  action,
}: {
  phase: Phase;
  /** The R is in REAPER but doesn't work there: a dot on it, as in Settings. */
  warn?: boolean;
  title: string;
  body: string;
  /** How the last press of the button went. */
  note?: ReactNode;
  action?: { label: string; icon?: ReactNode; disabled?: boolean; act: () => void };
}) {
  const profile = useProfile();
  const [tile, setTile] = useState<HTMLDivElement | null>(null);
  return (
    <div className="flex min-h-0 flex-1 flex-col">
      <div className="flex min-h-0 flex-1 flex-col overflow-y-auto">
        <ProjectPicture phase={phase} me={profile} tile={setTile} className={PICTURE_FIT} />
        {tile &&
          createPortal(
            <AnimatePresence initial={false}>
              {warn && (
                <motion.span
                  key="warn"
                  className="absolute -top-1 -right-1 size-3 rounded-full bg-amber-500 ring-[3px] ring-card"
                  initial={{ opacity: 0, scale: 0.5 }}
                  animate={{ opacity: 1, scale: 1 }}
                  exit={{ opacity: 0 }}
                  transition={{ duration: 0.2, ease: "easeOut" }}
                />
              )}
            </AnimatePresence>,
            tile,
          )}

        <div aria-live="polite" className="my-auto min-h-[142px] shrink-0 px-6 pt-5 text-center">
          <AnimatePresence mode="wait" initial={false}>
            <motion.div
              key={title}
              initial={{ opacity: 0, y: 4, filter: "blur(4px)" }}
              animate={{ opacity: 1, y: 0, filter: "blur(0px)" }}
              exit={{ opacity: 0, filter: "blur(4px)", transition: { duration: 0.12, ease: EASE_OUT } }}
              transition={{ duration: 0.28, ease: EASE_OUT }}
            >
              <ScreenTitle className="text-balance">{title}</ScreenTitle>
              <p className="mt-1.5 text-[13px] leading-5 text-balance text-muted-foreground">{body}</p>
              {note && <div className="mt-2 text-[12px] leading-5">{note}</div>}
            </motion.div>
          </AnimatePresence>
        </div>
      </div>

      {action && (
        <BottomBar>
          {/* Off for a moment, but it keeps the focus. */}
          <Button
            className="flex-1 aria-disabled:pointer-events-none aria-disabled:opacity-50"
            aria-disabled={action.disabled || undefined}
            onClick={() => !action.disabled && action.act()}
          >
            <SwapText value={action.label}>{action.label}</SwapText>
            {action.icon}
          </Button>
        </BottomBar>
      )}
    </div>
  );
}
