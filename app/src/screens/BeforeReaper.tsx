import { useState } from "react";
import { AnimatePresence, motion } from "motion/react";
import type { ReaperStatus } from "@/lib/install";
import { Disconnected } from "@/screens/Disconnected";
import { Onboarding } from "@/screens/Onboarding";

// Until REAPER answers: the first-run setup, then the waiting screen. Both live
// in one frame, the waiting screen on top, so the R of the setup's picture can
// fly on to its middle and turn into the spinner while the rest of the setup
// fades.
export function BeforeReaper({
  setup,
  connected,
  onSetupDone,
  ...waiting
}: {
  /** What the setup works with, null without one. */
  setup: ReaperStatus | null;
  connected: boolean;
  onSetupDone: () => void;
  found: boolean;
  closed: boolean;
  closedWasSession: boolean;
}) {
  const [from, setFrom] = useState<DOMRect | null>();
  return (
    <div className="relative flex min-h-0 flex-1 flex-col">
      <AnimatePresence>
        {setup && (
          <motion.div
            key="setup"
            className="absolute inset-0 flex flex-col"
            exit={{ opacity: 0, filter: "blur(4px)" }}
            transition={{ duration: 0.2, ease: "easeOut" }}
          >
            <Onboarding
              status={setup}
              connected={connected}
              onDone={(tile) => {
                setFrom(tile ?? null);
                onSetupDone();
              }}
            />
          </motion.div>
        )}
      </AnimatePresence>
      {!setup && <Disconnected {...waiting} from={from} />}
    </div>
  );
}
