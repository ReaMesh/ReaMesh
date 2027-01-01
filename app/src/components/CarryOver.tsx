import { useLayoutEffect, useRef, type RefObject } from "react";
import { animate, useReducedMotion } from "motion/react";

// What two screens share moves from one to the next instead of going away and
// coming back: the project's name (`data-name`) in the lobby, while it downloads
// and in the session, and the light button (`data-carry`) that hosts the project
// and then copies its invite link. A screen only marks them; what moves is a copy
// above the screens. What the name would cross on its way is marked with
// `data-yields` and isn't there while it passes. Without a match on both sides the screens change as they
// always do.

// Without a bounce, and over once what is left is less than a pixel.
const GLIDE = { type: "spring", stiffness: 400, damping: 40, restDelta: 0.4, restSpeed: 20 } as const;
/** The invite link comes a moment after its session. */
const LATE_MS = 700;

type Place = { left: number; top: number; width: number; height: number };
type Done = () => void;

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

/** A screen that comes in is still on its way up: how far it has to go. */
const rising = (screen: HTMLElement) => new DOMMatrix(getComputedStyle(screen).transform).f;

/** The one element marked with this name; two of the same name are no match. */
function named(screen: HTMLElement, name: string) {
  const all = [...screen.querySelectorAll<HTMLElement>("[data-name]")].filter((el) => el.textContent === name);
  return all.length === 1 ? all[0] : null;
}

/** The line under this one. */
function lineBelow(el: HTMLElement) {
  const bottom = el.getBoundingClientRect().bottom - 2;
  for (let at: Element | null = el; at && at.localName !== "main"; at = at.parentElement) {
    const next = at.nextElementSibling;
    if (next && next.getBoundingClientRect().top >= bottom) return next;
  }
  return null;
}

const LOOK = ["fontFamily", "fontSize", "fontWeight", "letterSpacing", "lineHeight", "color"] as const;

function carryName(layer: HTMLElement, start: HTMLElement, end: HTMLElement, rise: number): Done {
  const from = lineOf(start);
  const to = lineOf(end);
  to.top -= rise;
  const look = getComputedStyle(end);
  const ratio = parseFloat(getComputedStyle(start).fontSize) / parseFloat(look.fontSize);
  const x = from.left - to.left;
  // The two lines may be spaced differently: it is the letters that meet.
  const y = from.top + from.inset - to.top - to.inset * ratio;

  const copy = document.createElement("span");
  copy.textContent = end.textContent;
  copy.className = "fixed truncate";
  for (const k of LOOK) copy.style[k] = look[k];
  Object.assign(copy.style, {
    left: `${to.left}px`,
    top: `${to.top}px`,
    maxWidth: `${Math.ceil(to.width) + 1}px`,
    transformOrigin: "0 0",
    transform: `translate(${x}px, ${y}px) scale(${ratio})`,
  });
  layer.append(copy);
  start.style.visibility = end.style.visibility = "hidden";

  // It has to get past what is in front of its new place, which waits for it: from
  // below the line under it, from above the host's face.
  const ahead = y > 0 ? lineBelow(end) : end.closest("main")?.querySelector("[data-yields]");
  const late = ahead?.animate({ opacity: [0, 0, 1], offset: [0, 0.55, 1], easing: "ease-out" }, 440);
  // The same face on the way back up makes room at once.
  const gone =
    y > 0
      ? start.closest("main")?.querySelector("[data-yields]")?.animate({ opacity: [1, 0] }, { duration: 70, fill: "forwards" })
      : null;
  const run = animate(copy, { x: [x, 0], y: [y, 0], scale: [ratio, 1] }, GLIDE);
  const done = () => {
    run.stop();
    late?.cancel();
    gone?.cancel();
    copy.remove();
    start.style.visibility = end.style.visibility = "";
  };
  void run.then(done);
  return done;
}

/** One button becomes the other: its surface stays and changes its size, the
 *  words on it change. */
function carryButton(layer: HTMLElement, start: HTMLElement, end: HTMLElement, rise: number): Done {
  const rect = (el: HTMLElement, up = 0): Place => {
    const r = el.getBoundingClientRect();
    return { left: r.left, top: r.top - up, width: r.width, height: r.height };
  };
  const px = (p: Place) => ({ left: `${p.left}px`, top: `${p.top}px`, width: `${p.width}px`, height: `${p.height}px` });
  const from = rect(start);
  const to = rect(end, rise);
  const surface = (el: HTMLElement) => getComputedStyle(el.querySelector("button")!);

  const box = document.createElement("div");
  box.className = "fixed overflow-clip";
  Object.assign(box.style, px(from), { borderRadius: surface(start).borderTopLeftRadius });
  const sheet = document.createElement("div");
  sheet.className = "absolute inset-0 transition-[background-color,opacity] duration-200 ease-out";
  Object.assign(sheet.style, { backgroundColor: surface(start).backgroundColor, opacity: surface(start).opacity });
  box.append(sheet);
  // Both stand on the right, like the buttons themselves.
  const face = (el: HTMLElement, at: Place) => {
    const f = el.cloneNode(true) as HTMLElement;
    f.removeAttribute("data-carry");
    Object.assign(f.style, { position: "absolute", right: "0", top: "0", opacity: "1", width: `${at.width}px`, height: `${at.height}px` });
    for (const c of f.children) (c as HTMLElement).style.opacity = "";
    box.append(f);
    return f;
  };
  const old = face(start, from);
  for (const b of old.querySelectorAll("button")) b.style.background = "none";
  layer.append(box);
  // Not `visibility`: the button can be clicked while its copy is on the way.
  start.style.opacity = end.style.opacity = "0";

  let watch: MutationObserver | null = null;
  const timers: number[] = [];
  const runs = [
    animate(box, { left: to.left, top: to.top, width: to.width, height: to.height }, GLIDE),
    animate(old, { opacity: 0 }, { duration: 0.14, ease: "easeOut" }),
  ];
  const done = () => {
    watch?.disconnect();
    timers.forEach(clearTimeout);
    runs.forEach((r) => r.stop());
    box.remove();
    start.style.opacity = end.style.opacity = "";
  };
  const filled = new Promise<void>((resolve) => {
    const fill = () => {
      if (!end.querySelector("button")) return false;
      const now = face(end, to);
      now.style.opacity = "0";
      sheet.style.backgroundColor = surface(end).backgroundColor;
      sheet.style.opacity = "1";
      runs.push(animate(now, { opacity: 1 }, { duration: 0.22, delay: 0.08, ease: "easeOut" }));
      // By then a button that came late has faded in below.
      timers.push(window.setTimeout(resolve, 320));
      return true;
    };
    if (!fill()) {
      watch = new MutationObserver(() => fill() && watch?.disconnect());
      watch.observe(end, { childList: true });
      timers.push(window.setTimeout(resolve, LATE_MS));
    }
  });
  void Promise.all([runs[0], filled]).then(() => {
    // What is under the new button goes first, so that the line between its halves
    // doesn't pop in. Without a new button that is all there is.
    sheet.style.opacity = "0";
    timers.push(window.setTimeout(done, 200));
  });
  return done;
}

export function CarryOver({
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
  const layer = useRef<HTMLDivElement>(null);
  const shown = useRef(screen);
  // The session's name is known on both sides of it, but not before or after.
  const last = useRef(name);
  if (name) last.current = name;

  useLayoutEffect(() => {
    if (shown.current === screen) return;
    shown.current = screen;
    const old = [...(root.current?.querySelectorAll<HTMLElement>("main[inert]") ?? [])].pop();
    const next = root.current?.querySelector<HTMLElement>("main:not([inert])");
    if (reduce || !old || !next || !layer.current) return;
    const running: Done[] = [];
    let left = false;
    // The Lobby measures its room first and puts its sessions in after that, still
    // before the first picture.
    queueMicrotask(() => {
      if (left || !layer.current) return;
      const rise = rising(next);
      const [a, b] = [old, next].map((s) => named(s, last.current));
      if (a && b) running.push(carryName(layer.current, a, b, rise));
      const [c, d] = [old, next].map((s) => s.querySelector<HTMLElement>("[data-carry]"));
      if (c?.querySelector("button") && d) running.push(carryButton(layer.current, c, d, rise));
    });
    return () => {
      left = true;
      running.forEach((stop) => stop());
    };
  }, [screen, reduce, root]);

  return <div ref={layer} aria-hidden="true" inert className="pointer-events-none relative z-10" />;
}
