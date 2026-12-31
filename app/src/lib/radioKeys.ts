import type { KeyboardEvent } from "react";

/** Where an arrow key, Home or End leads in a row of `count` options; undefined
 *  for any other key. Past the last one it starts over. */
export function radioStep(key: string, at: number, count: number): number | undefined {
  switch (key) {
    case "ArrowRight":
    case "ArrowDown":
      return (at + 1) % count;
    case "ArrowLeft":
    case "ArrowUp":
      return (at + count - 1) % count;
    case "Home":
      return 0;
    case "End":
      return count - 1;
  }
}

/** For the element with role="radiogroup": the arrow keys go through its options
 *  and pick as they go. Tab stops only at the picked one, so each option needs
 *  `tabIndex={radioTab(picked)}`. An option that can't be picked is skipped. */
export const radioKeys = (e: KeyboardEvent<HTMLElement>) => {
  if (e.metaKey || e.ctrlKey || e.altKey || e.shiftKey) return;
  const options = [...e.currentTarget.querySelectorAll<HTMLButtonElement>("[role=radio]:not(:disabled)")];
  const picked = options.findIndex((o) => o.getAttribute("aria-checked") === "true");
  const to = radioStep(e.key, Math.max(0, picked), options.length);
  if (to === undefined || !options[to]) return;
  e.preventDefault();
  options[to].focus();
  options[to].click();
};

export const radioTab = (picked: boolean) => (picked ? 0 : -1);
