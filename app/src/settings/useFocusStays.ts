import { useEffect, type RefObject } from "react";
import { usingKeys } from "@/lib/focus";

const CONTROLS = "button:not([disabled]):not([tabindex='-1']), a[href], input:not([disabled])";

/** Keeps the keyboard where it was in `page` when the control it is on goes away
 *  with what it did, such as a Remove: what follows in its place takes the
 *  focus. Otherwise the next Tab would start over at the top of the window. */
export function useFocusStays(page: RefObject<HTMLElement | null>) {
  useEffect(() => {
    const root = page.current;
    if (!root) return;
    const controls = () => [...root.querySelectorAll<HTMLElement>(CONTROLS)];
    let at: HTMLElement | null = null;
    let before: HTMLElement[] = [];
    const note = (e: FocusEvent) => {
      at = e.target as HTMLElement;
      const all = controls();
      before = all.slice(0, Math.max(0, all.indexOf(at))).reverse();
    };
    const gone = new MutationObserver(() => {
      if (!at || at.isConnected) return;
      at = null;
      if (!usingKeys() || (document.activeElement && document.activeElement !== document.body)) return;
      const left = before.find((el) => el.isConnected);
      const all = controls();
      const next = all[left ? all.indexOf(left) + 1 : 0] ?? left;
      next?.focus();
    });
    root.addEventListener("focusin", note);
    gone.observe(root, { childList: true, subtree: true });
    return () => {
      root.removeEventListener("focusin", note);
      gone.disconnect();
    };
  }, [page]);
}
