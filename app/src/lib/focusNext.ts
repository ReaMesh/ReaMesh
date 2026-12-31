// Where the keyboard goes on when the control it was on goes away while its screen
// stays: a card that is closed, a row that is lifted, a field that folds.

import { usingKeys } from "./focus";

const CONTROLS = "a[href], button, input, textarea, select, [tabindex]";

/** Call before `gone` leaves the screen: if the focus is in it, the next control below
 *  takes it, or else the last one above. */
export function focusPast(gone: Element | null | undefined) {
  if (!gone?.contains(document.activeElement) || !usingKeys()) return;
  const controls = [...(gone.closest("main") ?? document.body).querySelectorAll<HTMLElement>(CONTROLS)].filter(
    (el) => !gone.contains(el) && !el.matches(":disabled") && el.tabIndex >= 0 && el.getClientRects().length > 0,
  );
  const below = controls.find((el) => gone.compareDocumentPosition(el) & Node.DOCUMENT_POSITION_FOLLOWING);
  (below ?? controls[controls.length - 1])?.focus();
}

/** After a row went for reasons of its own: without a control of its own to go to,
 *  Tab goes on from the top of the screen instead of the window's. */
export function focusStays() {
  requestAnimationFrame(() => {
    if (document.activeElement && document.activeElement !== document.body) return;
    document.querySelector<HTMLElement>("main")?.focus({ preventScroll: true });
  });
}
