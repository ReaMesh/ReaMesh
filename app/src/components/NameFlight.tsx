import { useLayoutEffect, useRef, useState, type CSSProperties, type RefObject } from "react";
import { flushSync } from "react-dom";
import { animate, motion, useMotionValue, useReducedMotion } from "motion/react";

// The project's name is the same thing in the lobby, while it downloads and in
// the session, so it moves to its next place when the screens change. A screen
// only marks it (`data-name`); the moving is done by a copy above the screens,
// because the old one is gone before the new one is there. Without a match on
// both sides the screens change as they always do.

const FLY = { type: "spring", stiffness: 700, damping: 50 } as const;

type Copy = { text: string; style: CSSProperties };

/** Where the text stands in its line. The line starts with the text: a heading
 *  is as wide as the window. */
function lineOf(el: HTMLElement) {
  const own = el.getBoundingClientRect();
  const range = document.createRange();
  range.selectNodeContents(el);
  const text = range.getBoundingClientRect();
  return {
    left: Math.max(own.left, text.left),
    top: own.top,
    width: Math.min(own.width, text.width),
    inset: text.top - own.top,
  };
}

const SAME = ["fontFamily", "fontSize", "fontWeight", "letterSpacing", "lineHeight", "color"] as const;
function look(el: HTMLElement): CSSProperties {
  const from = getComputedStyle(el);
  return Object.fromEntries(SAME.map((k) => [k, from[k]]));
}

/** The one element marked with this name; two of the same name are no match. */
function named(root: HTMLElement, name: string) {
  const all = [...root.querySelectorAll<HTMLElement>("[data-name]")].filter((el) => el.textContent === name);
  return all.length === 1 ? all[0] : null;
}

export function NameFlight({
  root,
  screen,
  name,
}: {
  root: RefObject<HTMLElement | null>;
  /** Changes with the screen on show. */
  screen: string;
  name: string;
}) {
  const reduce = useReducedMotion();
  const [copy, setCopy] = useState<Copy | null>(null);
  const x = useMotionValue(0);
  const y = useMotionValue(0);
  const scale = useMotionValue(1);
  const shown = useRef({ screen, name });

  useLayoutEffect(() => {
    const before = shown.current;
    shown.current = { screen, name };
    // The session's name is known on both sides of it, but not before or after.
    const text = name || before.name;
    const old = root.current?.querySelector("main");
    if (before.screen === screen || reduce || !text || !old || !root.current) return;
    const start = named(old, text);
    if (!start) return;

    const from = lineOf(start);
    const size = parseFloat(getComputedStyle(start).fontSize);
    const place = (at: typeof from, el: HTMLElement): CSSProperties => ({
      ...look(el),
      left: at.left,
      top: at.top,
      maxWidth: Math.ceil(at.width) + 1,
    });
    // `jump`, not `set`: to a spring, a set value is one that got there at speed.
    x.jump(0);
    y.jump(0);
    scale.jump(1);
    setCopy({ text, style: place(from, start) });
    start.style.visibility = "hidden";

    let end: HTMLElement | null = null;
    let runs: { stop: () => void }[] = [];
    const finish = () => {
      watch.disconnect();
      clearTimeout(late);
      runs.forEach((r) => r.stop());
      start.style.visibility = "";
      if (end) end.style.visibility = "";
      setCopy(null);
    };
    const watch = new MutationObserver(() => {
      const next = root.current?.querySelector("main");
      if (!next || next === old) return;
      watch.disconnect();
      clearTimeout(late);
      end = named(next, text);
      if (!end) return finish();
      const to = lineOf(end);
      // The new screen is on its way up, the name goes where that ends.
      to.top -= new DOMMatrix(getComputedStyle(next).transform).f;
      end.style.visibility = "hidden";
      const ratio = size / parseFloat(getComputedStyle(end).fontSize);
      x.jump(from.left - to.left);
      // The two lines may be spaced differently: it is the letters that meet.
      y.jump(from.top + from.inset - to.top - to.inset * ratio);
      scale.jump(ratio);
      // At once: a frame with the new offset at the old place would flash by.
      flushSync(() => setCopy({ text, style: place(to, end!) }));
      // The rest of the screen waits until the name is past it.
      const rest = next.animate({ opacity: [0, 0, 1], offset: [0, 0.55, 1], easing: "ease-out" }, 320);
      runs = [animate(x, 0, FLY), animate(y, 0, FLY), animate(scale, 1, FLY), { stop: () => rest.cancel() }];
      void Promise.all(runs).then(finish);
    });
    watch.observe(root.current, { childList: true });
    const late = window.setTimeout(finish, 800);
    return finish;
  }, [screen, name, reduce, root, x, y, scale]);

  if (!copy) return null;
  return (
    <motion.span
      aria-hidden="true"
      className="pointer-events-none fixed z-10 truncate"
      style={{ ...copy.style, x, y, scale, originX: 0, originY: 0 }}
    >
      {copy.text}
    </motion.span>
  );
}
