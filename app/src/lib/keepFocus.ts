import { useEffect, type RefObject } from "react";
import { usingKeys } from "./focus";

const CONTROLS = "button, a[href], input, textarea, [tabindex='0']";
const gone = (el: Element) => !el.isConnected || el.matches(":disabled");

/** A control that goes or is switched off while it has the focus hands it on to the
 *  one next to it, so Tab doesn't start over at the top of the window. After a click,
 *  and after a text field, whose Enter was meant for the text, the screen takes it. */
export function useKeepFocus(box: RefObject<HTMLElement | null>) {
  useEffect(() => {
    const el = box.current;
    if (!el) return;
    let last: Element | null = null;
    let around: Element[] = [];
    const note = (at: Element) => {
      last = at;
      around = [...el.querySelectorAll(CONTROLS)];
    };
    const onFocus = (e: FocusEvent) => note(e.target as Element);
    // A field that took it on its own did so before anyone could listen.
    const now = document.activeElement;
    if (now && el.contains(now)) note(now);
    const check = () => {
      if (!last || !gone(last)) return;
      const lost = last;
      last = null;
      const now = document.activeElement;
      if (now && now !== document.body && now !== lost) return;
      const at = around.indexOf(lost);
      const next =
        usingKeys() && !lost.matches("input, textarea")
          ? [...around.slice(at + 1), ...around.slice(0, Math.max(0, at)).reverse()].find((x) => !gone(x))
          : undefined;
      ((next as HTMLElement | undefined) ?? el.closest<HTMLElement>("main"))?.focus({ preventScroll: !next });
    };
    const seen = new MutationObserver(check);
    seen.observe(el, { childList: true, subtree: true, attributes: true, attributeFilter: ["disabled"] });
    el.addEventListener("focusin", onFocus);
    return () => {
      seen.disconnect();
      el.removeEventListener("focusin", onFocus);
    };
  }, [box]);
}
