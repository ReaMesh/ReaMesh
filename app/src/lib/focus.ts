// Where the keyboard goes on when one screen takes another's place. The control
// that had the focus is gone with its screen, so without this Tab would start
// over at the top of the window after every step.

/** The last thing used was a key: only then does a control get the focus, and its
 *  ring. After a click the page takes it, unseen. */
let byKey = false;
if (typeof window !== "undefined") {
  window.addEventListener("keydown", (e) => {
    if (!e.metaKey && !e.ctrlKey && !e.altKey) byKey = true;
  }, true);
  window.addEventListener("pointerdown", () => (byKey = false), true);
}

export const usingKeys = () => byKey;

/** The screens that are opened from another one and have a way back. */
export type SubScreen = "settings" | "credits" | "joined" | "chat" | "notes" | "news";

/** Marks the control that opens a screen: the way back ends on it. */
export const opens = (screen: SubScreen) => ({ "data-opens": screen });

let left: SubScreen | null = null;

/** Going back from `screen`: what comes next continues at the control that opened it. */
export function leaving(screen: SubScreen) {
  left = screen;
}

const isOverlay = (el: Element | null) => !!el?.closest("[role=dialog], [role=menu]");

const entered = new WeakSet<HTMLElement>();

/** The screen on show. The one before it may still be fading out. */
export const currentScreen = () => document.querySelector<HTMLElement>("main:not([inert])");

/** A screen's <main> just came in, or is on its way out (`here` false). */
export function enterScreen(main: HTMLElement | null, here = true) {
  if (!main) return;
  if (!here) return void entered.delete(main);
  // React's strict mode runs effects twice.
  // just to be sure
  if (entered.has(main)) return;
  entered.add(main);
  const from = left;
  left = null;
  const now = document.activeElement;
  // A field that asked for the focus keeps it.
  if (main.contains(now) || isOverlay(now)) return;
  const at =
    (from && document.querySelector<HTMLElement>(`[data-opens="${from}"]:not([inert] *)`)) ||
    main.querySelector<HTMLElement>("[data-back]");
  if (byKey && at) at.focus();
  else main.focus({ preventScroll: true });
}

/** What to give the focus back to once a dialog that opens now has closed. From a
 *  menu that is the button of the menu: its row is gone by then. */
export function focusedBefore(): HTMLElement | null {
  const el = document.activeElement;
  if (!(el instanceof HTMLElement) || el === document.body) return null;
  const menu = el.closest("[role=menu]");
  return menu ? document.getElementById(menu.getAttribute("aria-labelledby") ?? "") : el;
}
