import { useEffect, type RefObject } from "react";
import { usingKeys } from "./focus";

const CONTROLS = "button, a[href], input, textarea, [tabindex='0']";
const gone = (el: Element) => !el.isConnected || el.matches(":disabled");

/** Keeps the keyboard's place on a screen: when the control it is on goes away or is
 *  switched off, what follows in its place takes the focus, or else the one before it.
 *  Otherwise the next Tab would start over at the top of the window. After a click,
 *  and out of a field someone was typing in, the screen takes it. */
export function useKeepFocus(screen: RefObject<HTMLElement | null>) {
  useEffect(() => {
    const el = screen.current;
    if (!el) return;
    const controls = () => [...el.querySelectorAll<HTMLElement>(CONTROLS)].filter((x) => x.tabIndex >= 0);
    let last: HTMLElement | null = null;
    /** What stood in front of it, the nearest first. */
    let before: HTMLElement[] = [];
    let key = "";
    const note = (at: HTMLElement) => {
      last = at;
      const all = controls();
      before = all.filter((x) => at.compareDocumentPosition(x) & Node.DOCUMENT_POSITION_PRECEDING).reverse();
    };
    const onFocus = (e: FocusEvent) => note(e.target as HTMLElement);
    const onKey = (e: KeyboardEvent) => (key = e.key);
    // A field that took it on its own did so before anyone could listen.
    const now = document.activeElement;
    if (now instanceof HTMLElement && el.contains(now)) note(now);
    const seen = new MutationObserver(() => {
      if (!last || !gone(last)) return;
      const lost = last;
      last = null;
      const now = document.activeElement;
      if (now && now !== document.body && now !== lost) return;
      // Enter ends a form of one line; a message goes on.
      const typing = lost.matches("textarea") || (lost.matches("input") && key !== "Enter");
      const left = before.find((x) => !gone(x));
      const all = controls().filter((x) => !gone(x));
      const next = usingKeys() && !typing ? (all[left ? all.indexOf(left) + 1 : 0] ?? left) : undefined;
      if (next) next.focus();
      else el.closest<HTMLElement>("main")?.focus({ preventScroll: true });
    });
    seen.observe(el, { childList: true, subtree: true, attributes: true, attributeFilter: ["disabled"] });
    el.addEventListener("focusin", onFocus);
    el.addEventListener("keydown", onKey, true);
    return () => {
      seen.disconnect();
      el.removeEventListener("focusin", onFocus);
      el.removeEventListener("keydown", onKey, true);
    };
  }, [screen]);
}
