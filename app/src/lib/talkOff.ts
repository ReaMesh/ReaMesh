// Why nothing can be written into the chat or changed in the notes right now, for
// the line that stands where that would be done.

import type { LastSession } from "./lastSession";
import { t } from "./i18n";
import { localizeLogEntry, reconnectingText } from "./log";
import type { ExtState } from "./types";

export interface TalkOff {
  text: string;
  /** It comes back by itself. */
  waiting: boolean;
}

/** null in a running session whose host simply hasn't answered yet: that is a
 *  moment, not a reason. */
export function talkOff(
  state: ExtState,
  last: LastSession | null,
  /** The host's ReaMesh is too old for it. */
  hostOld: boolean,
): TalkOff | null {
  const reason = (text: string, waiting = false) => ({ text, waiting });
  if (state.mode === "hosting" || state.mode === "client") {
    return hostOld ? reason(t("hostOlderVersion")) : null;
  }
  if (state.reconnecting || state.mode === "downloading") return reason(reconnectingText(state.log), true);
  if (last?.reason) return reason(localizeLogEntry(last.reason));
  return reason(t(last ? "lastSessionLeft" : "unsentOver"));
}
