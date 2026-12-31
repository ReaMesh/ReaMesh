import { tooOldReaper, type ReaperStatus } from "./install";
import type { ReaperNeed } from "./reaper";
import type { Instance } from "./types";

// How things stand between ReaMesh and REAPER, in one word.

export type ReaperCase =
  /** No REAPER on this computer. */
  | "notFound"
  /** The chosen folder isn't REAPER's, or isn't there while a REAPER answers. */
  | "folder"
  /** No extension in it, and no REAPER answers. */
  | "missing"
  /** Another build's extension lies there. */
  | "outdated"
  /** This REAPER is too old for the extension, whether it is in there or not. */
  | "tooOld"
  /** REAPER runs without the extension, or with an older copy of it. */
  | "restart"
  | "connected"
  | "closed"
  /** It runs with the extension and should answer any moment. */
  | "waiting";

/** Undefined until the first check has answered. */
export function reaperCase(
  status: ReaperStatus | null | undefined,
  instance: Instance | null,
  loadedOld: boolean,
  need: ReaperNeed | undefined,
): ReaperCase | undefined {
  if (!status) return undefined;
  // Whatever the folder holds: it may be another REAPER that answers, or one
  // that still runs with the extension just removed.
  const answers = !!instance?.state;
  if (!status.reaperFound) return answers ? "folder" : "notFound";
  if (!status.isReaperDir) return "folder";
  // As the setup has it: before anything goes into a REAPER that can't use it.
  // One that answers says so itself.
  if (!answers && tooOldReaper(status)) return "tooOld";
  if (!status.installed && !answers) return "missing";
  if (status.installed && !status.upToDate) return "outdated";
  if (instance?.state?.unsupported) return "tooOld";
  if (loadedOld || need === "restart") return "restart";
  if (answers) return "connected";
  return need === "open" ? "closed" : need === "wait" ? "waiting" : undefined;
}
