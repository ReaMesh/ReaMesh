import { useLayoutEffect, useState } from "react";
import { animate, clamp, useMotionValue, useReducedMotion, useTransform, type MotionValue } from "motion/react";

// Pages side by side, and the way from one to the next. There is one position for
// all of them, and a new choice only gives it another target: it turns around where
// it is, at the speed it has, however fast the choices come.

/** Critically damped: it arrives without swinging past. In pages, hence the tiny
 *  rest values: the default would end it two pixels early. */
const SWIPE = { type: "spring", stiffness: 400, damping: 40, restDelta: 0.0005, restSpeed: 0.005 } as const;

export interface Swipe {
  /** Where the view is, in pages: 0 is the first one. */
  at: MotionValue<number>;
  /** For reduced motion, which changes the page in place. */
  opacity: MotionValue<number>;
  /** The pages it can pass on the way, all others need not exist. */
  from: number;
  to: number;
  moving: boolean;
}

export function useSwipe(page: number, pages: number): Swipe {
  const reduce = useReducedMotion();
  const spring = useMotionValue(page);
  const at = useTransform(spring, (v) => clamp(0, pages - 1, v));
  const opacity = useMotionValue(1);
  const [range, setRange] = useState({ from: page, to: page });
  // Only ever wider until it has arrived: turning around, it still shows what it
  // was on its way to.
  const from = Math.min(range.from, page);
  const to = Math.max(range.to, page);
  if (from !== range.from || to !== range.to) setRange({ from, to });

  // After the new page is in, so that drawing it takes nothing from the way there.
  useLayoutEffect(() => {
    const arrived = () => setRange((r) => (r.from === page && r.to === page ? r : { from: page, to: page }));
    if (spring.get() === page) return arrived();
    if (reduce) {
      spring.jump(page);
      arrived();
      const fade = animate(opacity, [0, 1], { duration: 0.15, ease: "easeOut" });
      return () => fade.stop();
    }
    const run = animate(spring, page, { ...SWIPE, onComplete: arrived });
    return () => run.stop();
  }, [page, reduce, spring, opacity]);

  return { at, opacity, from, to, moving: from !== to };
}
