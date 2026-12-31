import { useEffect, useRef } from "react";

/** Return and Escape on a page that asks something, wherever the focus is. A control
 *  that has it keeps Return, except an option that is already picked, and a dialog on
 *  top keeps both. */
export function useAnswerKeys(on: boolean, yes: () => void, no?: () => void) {
  const answer = useRef({ yes, no });
  answer.current = { yes, no };
  useEffect(() => {
    if (!on) return;
    const onKey = (e: KeyboardEvent) => {
      if (e.defaultPrevented || e.repeat || document.querySelector("[role=dialog]")) return;
      if (e.key === "Escape") answer.current.no?.();
      else if (e.key === "Enter") {
        const has = (e.target as Element).closest?.("button, a, input");
        if (!has || has.matches("[role=radio][aria-checked=true]")) answer.current.yes();
      }
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [on]);
}
