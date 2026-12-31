// What's new, once: a page in front of the Lobby for people who have used ReaMesh
// before (screens/WhatsNew.tsx). Whoever is new here has the first-run setup.

import { getProfile } from "@/lib/profile";

const KEY = "reamesh.whatsNew";

/** Raise it when the page gets new content, and everyone sees it once more. */
const EDITION = 4;

/** Whether the page is still to be shown. Asked once, when the app starts. */
export function whatsNewDue(): boolean {
  try {
    if (Number(localStorage.getItem(KEY)) >= EDITION) return false;
  } catch {
    return false; // no storage: don't show it at every start
  }
  if (getProfile().name.trim()) return true;
  whatsNewSeen();
  return false;
}

export function whatsNewSeen() {
  try {
    localStorage.setItem(KEY, String(EDITION));
  } catch {
    // It stays unseen, and without storage it isn't shown.
  }
}
