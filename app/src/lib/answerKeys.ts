import { useEffect, useRef } from "react";

/** A Return this soon after the page came up was meant for the one before it. */
const SETTLE_MS = 700;

/** What a key says to the page, `shown` ms after it came up. `held`: the control
 *  with the focus uses Return itself. */
export function answerTo(key: string, shown: number, held: boolean): "yes" | "no" | null {
  if (key === "Escape") return "no";
  return key === "Enter" && !held && shown >= SETTLE_MS ? "yes" : null;
}

/** Return and Escape on a page that asks something, wherever the focus is. A control
 *  that has it keeps Return, except an option that is already picked, and a dialog on
 *  top keeps both. */
export function useAnswerKeys(on: boolean, yes?: () => void, no?: () => void) {
  const answer = useRef({ yes, no });
  answer.current = { yes, no };
  useEffect(() => {
    if (!on) return;
    const since = performance.now();
    const onKey = (e: KeyboardEvent) => {
      if (e.defaultPrevented || e.repeat || document.querySelector("[role=dialog]")) return;
      const at = (e.target as Element).closest?.("button, a, input");
      const held = !!at && !at.matches("[role=radio][aria-checked=true]");
      const said = answerTo(e.key, performance.now() - since, held);
      if (said) answer.current[said]?.();
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [on]);
}
