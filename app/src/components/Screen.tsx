import { useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { motion, useIsPresent } from "motion/react";
import { enterScreen } from "@/lib/focus";

// A screen of the main window. It lies in the same place as the one it follows,
// which is still fading out: that one is `inert`, which is also how the rest of
// the app tells them apart.

// The swap spring for the movement, an even fade for the rest, which a spring would
// push past zero. It starts softly: what moves on to this screen has to get past it.
const RISE = { type: "spring", stiffness: 460, damping: 30, mass: 0.55 } as const;
const FADE = { duration: 0.28, ease: "easeInOut" } as const;
const OUT = { duration: 0.16, ease: "easeOut" } as const;

/** `after`: how long it lets the one before it go first, in seconds. */
export function Screen({ after, children }: { after: number; children: ReactNode }) {
  const here = useIsPresent();
  const main = useRef<HTMLElement>(null);
  const [delay] = useState(after);
  useLayoutEffect(() => enterScreen(main.current, here), [here]);
  return (
    <motion.main
      ref={main}
      tabIndex={-1}
      inert={!here}
      className="col-start-1 row-start-1 flex min-h-0 min-w-0 flex-col outline-none"
      initial={{ opacity: 0, y: 4, filter: "blur(4px)" }}
      // `filter: none` afterwards: a lingering filter would make this the
      // containing block of everything fixed inside it.
      animate={{
        opacity: 1,
        y: 0,
        filter: "blur(0px)",
        transition: { y: { ...RISE, delay }, default: { ...FADE, delay } },
        transitionEnd: { filter: "none" },
      }}
      exit={{ opacity: 0, filter: "blur(4px)", transition: OUT }}
    >
      {children}
    </motion.main>
  );
}
