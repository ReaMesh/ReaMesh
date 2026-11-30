// The first edit that snaps back on this machine also says why, once. The main
// window and the HUD both show the notice; each asks here, and the flag is set
// a moment later so the two windows' notices of the same snap-back agree.

const KEY = "reamesh.lockExplained";

function explained(): boolean {
  try {
    return localStorage.getItem(KEY) === "1";
  } catch {
    return true; // no storage: don't repeat it on every snap-back
  }
}

/** Whether this snap-back notice should carry the one-time explanation. */
export function takeLockExplain(): boolean {
  if (explained()) return false;
  setTimeout(() => {
    try {
      localStorage.setItem(KEY, "1");
    } catch {
      // Without storage it shows again next time; harmless.
    }
  }, 1500);
  return true;
}
