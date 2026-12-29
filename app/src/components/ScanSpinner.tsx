import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { animate, motion, useMotionValue, useReducedMotion } from "motion/react";
import { ArcRing } from "@/components/ArcRing";
import { INK_EASE, RMarkFill } from "@/components/RMark";
import { FG_COLOR } from "@/lib/colors";
import { cn } from "@/lib/utils";

// Spin while searching for REAPER. On connection the ring runs on to the R's
// foot (FOOT_ANGLE) and its arc draws itself into that point while the ring
// shrinks towards it and fades; the R inks in from that same foot, so the
// spinner pours into the mark. Whoever shows it holds the screen until the ink
// is full (INK_DELAY + INK_DURATION) plus a short rest.
//
// After the first-run setup that plays backwards first: the R flies over from
// the setup's picture and drains into its foot, and the ring grows out of it.
export const MARK_H = 26;
// Where the foot of the R's left stroke sits in the 44px box with the mark
// centred at MARK_H: (18.5, 34), i.e. on the ring at 196° from 12 o'clock.
const FOOT_ORIGIN = "42% 77%";
const FOOT_ANGLE = 196;
const INK_DELAY = 0.3;
const INK_DURATION = 0.9;

/** The tile the R has in the setup's picture: `TILE` wide, 5px more on each
 *  side than the spinner. */
export const TILE = 54;
export const TILE_LOOK =
  "rounded-[15px] bg-[#1d1d21] shadow-[0_6px_18px_rgb(0_0_0/0.45),inset_0_0_0_1px_rgb(255_255_255/0.12)]";

const FLY = { type: "spring", stiffness: 190, damping: 25 } as const;
const DRAIN = { delay: 0.16, duration: 0.42, ease: [0.4, 0, 0.2, 1] } as const;
const RING_DELAY = 0.36;

export function ScanSpinner({
  found,
  from,
}: {
  found: boolean;
  /** Right after the first-run setup: where its R was, null if it showed none. */
  from?: DOMRect | null;
}) {
  const arriving = from !== undefined;
  const reduce = useReducedMotion();
  const [start] = useState(() => (reduce ? null : from));
  const box = useRef<HTMLDivElement>(null);
  const x = useMotionValue(0);
  const y = useMotionValue(0);
  const ink = useMotionValue(start ? 1 : 0);

  useLayoutEffect(() => {
    if (!start || !box.current) return;
    const home = box.current.getBoundingClientRect();
    x.set(start.left + start.width / 2 - (home.left + home.width / 2));
    y.set(start.top + start.height / 2 - (home.top + home.height / 2));
    const runs = [animate(x, 0, FLY), animate(y, 0, FLY)];
    return () => runs.forEach((r) => r.stop());
  }, [start, x, y]);

  useEffect(() => {
    const to = found ? 1 : 0;
    if (reduce) {
      ink.set(to);
      return;
    }
    const run = animate(ink, to, found ? { delay: INK_DELAY, duration: INK_DURATION, ease: INK_EASE } : DRAIN);
    return () => run.stop();
  }, [found, reduce, ink]);

  return (
    <div ref={box} className="size-11 shrink-0">
      <motion.div className="relative grid size-full place-items-center" style={{ x, y }}>
        {start && (
          <motion.div
            className={cn("absolute -inset-[5px]", TILE_LOOK)}
            initial={{ opacity: 1 }}
            animate={{ opacity: 0 }}
            transition={{ duration: 0.3, ease: "easeOut" }}
          />
        )}
        <motion.div
          className="absolute inset-0"
          style={{ transformOrigin: FOOT_ORIGIN }}
          initial={arriving && !found ? { scale: 0.5, opacity: 0, filter: "blur(2px)" } : false}
          animate={
            found
              ? {
                  scale: 0.5,
                  opacity: [null, null, 0],
                  filter: "blur(2px)",
                  transition: {
                    duration: 0.55,
                    ease: [0.4, 0, 0.6, 1],
                    opacity: { duration: 0.55, times: [0, 0.45, 1] },
                  },
                }
              : {
                  scale: 1,
                  opacity: 1,
                  filter: "blur(0px)",
                  transition: { duration: 0.3, delay: arriving ? RING_DELAY : 0 },
                }
          }
        >
          <ArcRing
            size={44}
            radius={11}
            strokeWidth={2.5}
            spinning={!found}
            progress={0}
            color={FG_COLOR}
            track={false}
            restAngle={FOOT_ANGLE}
          />
        </motion.div>
        <RMarkFill height={MARK_H} progress={ink} className="relative" />
      </motion.div>
    </div>
  );
}
