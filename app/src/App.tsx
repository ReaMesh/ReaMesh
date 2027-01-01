import { useEffect, useRef, useState } from "react";
import { AnimatePresence, motion } from "motion/react";
import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { getCurrent, onOpenUrl } from "@tauri-apps/plugin-deep-link";
import { toast } from "sonner";
import { Button } from "@/components/ui/button";
import { Toaster } from "@/components/ui/sonner";
import { NameFlight } from "@/components/NameFlight";
import { PeerAvatar } from "@/components/PeerAvatar";
import { TitleBar } from "@/components/TitleBar";
import { BeforeReaper } from "@/screens/BeforeReaper";
import { Lobby } from "@/screens/Lobby";
import { Downloading } from "@/screens/Downloading";
import { Outdated } from "@/screens/Outdated";
import { Session } from "@/screens/Session";
import { Chat } from "@/screens/Chat";
import { Notes } from "@/screens/Notes";
import { Settings } from "@/screens/Settings";
import { Credits } from "@/screens/Credits";
import { JoinedProjects } from "@/screens/JoinedProjects";
import { ExtMismatch } from "@/screens/ExtMismatch";
import { WhatsNew } from "@/screens/WhatsNew";
import {
  getActivePort,
  getConnections,
  onExtAction,
  send,
  setActivePort,
  startScanning,
  useActiveInstance,
  useConnections,
} from "@/lib/connection";
import { offerInvite } from "@/lib/invite";
import { callForUser, needsUser } from "@/lib/attention";
import { dropAsk, followAsk, useJoinAsk } from "@/lib/joinAsk";
import { askHudMessage, openOverlay, closeOverlay, setSessionState } from "@/lib/overlay";
import { getOverlaySettings, setOverlaySetting, useOverlaySettings } from "@/lib/overlaySettings";
import { loadReaperPath, refreshStatus, useExtensionStale, useReaperStatus } from "@/lib/install";
import { enterScreen } from "@/lib/focus";
import { t, useLang } from "@/lib/i18n";
import { ownTitleBar } from "@/lib/platform";
import { localizeLogEntry } from "@/lib/log";
import { getLastSession, lastSessionAfter, setLastSession, startsSession, unhideChat } from "@/lib/lastSession";
import { forgetLobbyTyped } from "@/lib/lobbyTyped";
import { noteStarAskFrame } from "@/lib/starAsk";
import { takeLockExplain } from "@/lib/lockExplain";
import { reveal, saveCopyAs } from "@/lib/savedCopies";
import { pluginStatus, useInstalledPlugins } from "@/lib/plugins";
import { getProfile } from "@/lib/profile";
import { launchReaper, opensReaper, reaperRunning } from "@/lib/reaper";
import { isInviteLink } from "@/lib/ticket";
import { isRelayCode } from "@/lib/relay";
import { offerRelayLink } from "@/lib/relayLink";
import { RelayLinkDialog } from "@/components/RelayLinkDialog";
import { displayName, type ExtState, type LogEntry, type Mode } from "@/lib/types";
import { cn, focusRing } from "@/lib/utils";
import { listenForRestart, revealWindow, takeResume, trackScreen } from "@/lib/resume";
import { useAppVersion } from "@/lib/updater";
import { protoSkew, versionSkew } from "@/lib/version";
import { useNearbySync } from "@/lib/nearby";
import { whatsNewDue, whatsNewSeen } from "@/lib/whatsNew";

// How long a fresh launch waits for REAPER to answer before showing the
// waiting screen (see `holdBlank`).
const LAUNCH_GRACE_MS = 1200;

/** How long REAPER may take to open a project before the app says that something
 *  may be waiting there. */
const OPENING_MS = 8000;

// What REAPER's "Open the ReaMesh app" action opens when no app is connected.
const isOpenLink = (url: string) => /^reamesh:\/\/open\/?$/i.test(url.trim());

startScanning();
const firstStatus = loadReaperPath().then(refreshStatus);
const runsAtLaunch = reaperRunning();
listenForRestart();
/** Set when this launch is the restart after an update: put the screen back
 *  and show the window only once REAPER's state is in. */
const resumed = takeResume();
// REAPER along with the app, for whoever turned that on in Settings. Not after
// an update's restart: a REAPER that is closed then was closed on purpose.
if (!resumed && opensReaper()) {
  void Promise.all([runsAtLaunch, firstStatus]).then(([runs, status]) => {
    if (!runs && status?.installed) void launchReaper();
  });
}

// Screen changes: the swap spring for the movement, a short ease-out for the
// fade and the focus, which a spring would push past zero.
const SCREEN_IN = {
  y: { type: "spring", stiffness: 460, damping: 30, mass: 0.55 },
  default: { duration: 0.22, ease: [0.16, 1, 0.3, 1] },
} as const;
const SCREEN_OUT = { duration: 0.12, ease: [0.16, 1, 0.3, 1] } as const;

/** Show join and leave toasts during a session.
 *  Ignore mode changes so existing peers are not announced as new. If both
 *  this window and REAPER are out of view, return the unseen peer ids so
 *  Session can highlight them when the user returns. */
function usePresenceToasts(state: ExtState | undefined, port: number | undefined): string[] {
  const prev = useRef<
    { port: number | undefined; mode: Mode; ids: Map<string, { name: string; color: string }> } | undefined
  >(undefined);
  const unseen = useRef<Set<string>>(new Set());
  const [flash, setFlash] = useState<string[]>([]);

  useEffect(() => {
    // Unseen joins outlive `state` going undefined (REAPER quitting closes the
    // socket), so drop them before that early return rather than after it.
    const inSession = state?.mode === "hosting" || state?.mode === "client";
    if (!inSession) unseen.current.clear();
    if (!state) {
      prev.current = undefined;
      return;
    }
    const ids = new Map(
      state.peers
        .filter((p) => !p.is_self)
        .map((p) => [p.id, { name: displayName(p), color: p.color }]),
    );
    const before = prev.current;
    prev.current = { port, mode: state.mode, ids };
    // A mode or instance switch replaces the entire roster. Comparing the old
    // and new lists would report every peer as joining or leaving.
    if (!before || before.port !== port || before.mode !== state.mode || !inSession) return;

    // Their face, as in the roster and the lock notice.
    const face = (id: string, info: { name: string; color: string }) => (
      <PeerAvatar
        peer={{ id, name: info.name, color: info.color, is_self: false, is_owner: false }}
        size="xs"
      />
    );
    for (const [id, info] of ids) {
      if (!before.ids.has(id)) {
        toast(
          <span className="flex items-center gap-2.5">
            {face(id, info)}
            <span>
              <b>{info.name}</b> {t("joinedSessionSuffix")}
            </span>
          </span>,
        );
        if (!document.hasFocus()) {
          // Highlight the peer only if REAPER wasn't in front either.
          invoke<boolean>("join_unseen")
            .then((away) => {
              if (away) unseen.current.add(id);
            })
            .catch(() => {});
        }
      }
    }
    for (const [id, info] of before.ids) {
      if (!ids.has(id)) {
        toast(
          <span className="flex items-center gap-2.5">
            {face(id, info)}
            <span>
              <b>{info.name}</b> {t("leftSessionSuffix")}
            </span>
          </span>,
        );
      }
    }
  }, [state, port]);

  // The user is back: hand the missed joins to the Session screen for their
  // one-shot row flash.
  useEffect(() => {
    const onFocus = () => {
      if (unseen.current.size) {
        setFlash([...unseen.current]);
        unseen.current.clear();
      }
    };
    window.addEventListener("focus", onFocus);
    return () => window.removeEventListener("focus", onFocus);
  }, []);
  useEffect(() => {
    if (!flash.length) return;
    const id = setTimeout(() => setFlash([]), 2400);
    return () => clearTimeout(id);
  }, [flash]);

  return flash;
}

/** How long the HUD stays up to say why the session ended. */
const HUD_END_NOTICE_MS = 6000;

/** Give the overlay the active instance's port and process; a port change must
 *  rebuild the HUD even when both instances are already in sessions. A session
 *  that ends without the user leaving keeps the HUD a little longer, for the
 *  line it shows then: while the extension reconnects, or HUD_END_NOTICE_MS for
 *  an error. The error is cleared on the next frame, so the timer lives in a ref
 *  that later frames can't cancel. Everything else closes it on the spot:
 *  your own leave, the overlay switched off in Settings, REAPER gone. */
function useSessionHud(
  state: ExtState | undefined,
  inSession: boolean,
  port: number | undefined,
  pid: number | undefined,
) {
  const hud = useOverlaySettings().hud;
  const alive = !!state;
  const reconnecting = !!state?.reconnecting;
  const failed = !!state?.error;
  // The instance the HUD is up for, and the pending close.
  const upFor = useRef<number | null>(null);
  const closing = useRef<number | undefined>(undefined);
  useEffect(() => {
    const cancelClose = () => {
      clearTimeout(closing.current);
      closing.current = undefined;
    };
    const close = () => {
      cancelClose();
      upFor.current = null;
      closeOverlay();
    };
    if (!hud || port == null) {
      close();
    } else if (inSession) {
      cancelClose();
      upFor.current = port;
      openOverlay(port, pid ?? null);
    } else if (!alive || upFor.current !== port) {
      close();
    } else if (closing.current === undefined && !reconnecting) {
      if (failed) closing.current = window.setTimeout(close, HUD_END_NOTICE_MS);
      else close();
    }
  }, [hud, inSession, port, pid, alive, reconnecting, failed]);
}

/** Feed the Lobby's "last session" block from the state frames. The first frame
 *  out of a session is the only one with the reason, the next already has it
 *  cleared. Returns the error the block took over, for `useErrorToasts`. */
function useLastSessionFeed(state: ExtState | undefined, port: number | undefined) {
  const before = useRef<{ port: number; state: ExtState } | null>(null);
  const shown = useRef("");
  useEffect(() => {
    // REAPER gone: nothing to compare with when it comes back.
    if (port == null || !state) {
      before.current = null;
      return;
    }
    const prev = before.current?.port === port ? before.current.state : null;
    const block = getLastSession(port);
    const next = lastSessionAfter(prev, state, block);
    if (next !== block) setLastSession(port, next);
    if (state.mode === "hosting" || state.mode === "client") {
      forgetLobbyTyped(port);
      unhideChat(port);
    }
    noteStarAskFrame(state, port);
    if (state.error && next?.reason === state.error) shown.current = JSON.stringify(state.error);
    before.current = { port, state };
  }, [state, port]);
  return shown;
}

/** Calls the user back from REAPER when the way into a session waits for them. */
function useCallBack(state: ExtState | undefined, port: number | undefined) {
  const before = useRef<{ port: number; state: ExtState } | null>(null);
  useEffect(() => {
    if (port == null || !state) {
      before.current = null;
      return;
    }
    const prev = before.current?.port === port ? before.current.state : null;
    if (needsUser(prev, state)) callForUser();
    before.current = { port, state };
  }, [state, port]);
}

type Talk = "chat" | "notes";

/** The Chat or the Notes screen over this REAPER's own one. It stays through the
 *  end of a session, and closes with Back, another REAPER or the next session. */
function useTalk(state: ExtState | undefined, port: number | undefined) {
  const [talk, setTalk] = useState<{ screen: Talk; port: number } | null>(null);
  const before = useRef<{ port: number; state: ExtState } | null>(null);
  useEffect(() => {
    const prev = before.current;
    before.current = port != null && state ? { port, state } : null;
    if (prev?.port !== port || (state && startsSession(prev?.state ?? null, state))) setTalk(null);
  }, [state, port]);
  return {
    // On the way back into a session the download may ask about its plugins: that
    // question comes first.
    talk: talk && talk.port === port && !state?.verify ? talk.screen : null,
    openTalk: (screen: Talk) => port != null && setTalk({ screen, port }),
    closeTalk: () => setTalk(null),
  };
}

/** Deduplicate control-server errors per REAPER instance. The server replays
 *  its latest state after reconnects, so clearing the key while disconnected
 *  would show dismissed errors again. Why a session ended is on the Lobby's
 *  block instead, whenever there is one to show it. */
function useErrorToasts(
  state: ExtState | undefined,
  port: number | undefined,
  shownElsewhere: { current: string },
) {
  const last = useRef<Map<number, string>>(new Map());
  useEffect(() => {
    if (port == null) return;
    const err = state?.error ?? null;
    // A missing state frame does not mean the error was cleared.
    if (!state) return;
    const key = err ? JSON.stringify(err) : "";
    if (err && key !== last.current.get(port) && key !== shownElsewhere.current) {
      toast.error(localizeLogEntry(err));
    }
    last.current.set(port, key);
  }, [state, state?.error, port, shownElsewhere]);
}

/** Explain when a remote editing lock reverts a local change. Debounce the
 *  notice so quick back-and-forth edits do not stack toasts. */
function useOverrideToasts(state: ExtState | undefined, port: number | undefined) {
  const prev = useRef<{
    port?: number;
    mode?: Mode;
    count: number;
    enteredAt: number;
  }>({
    count: 0,
    enteredAt: 0,
  });
  useEffect(() => {
    const count = state?.overridden ?? 0;
    // The counter belongs to one REAPER instance. Comparing across instances
    // could report an old conflict as a new one.
    const sameSession = prev.current.mode === state?.mode && prev.current.port === port;
    const inSession = state?.mode === "client" || state?.mode === "hosting";
    const now = Date.now();
    if (inSession && !sameSession) prev.current.enteredAt = now; // just joined/started
    if (
      inSession &&
      sameSession &&
      count > prev.current.count &&
      // Suppress conflict notices during the initial synchronization grace period.
      now - prev.current.enteredAt > 3000
    ) {
      // The most recent lock event carries the track and who's editing it; fall
      // back to the generic notice when the extension couldn't resolve them.
      const last = [...(state?.log ?? [])].reverse().find((e) => e.code === "edit_locked");
      // Put the holder's face on it: "who" reads faster than the sentence.
      const by = last?.params?.by;
      const holder = by
        ? state?.peers.find((p) => !p.is_self && displayName(p) === by)
        : undefined;
      // One toast for a run of snap-backs: a later one replaces the text of the
      // one still on screen instead of stacking under it.
      const explain = takeLockExplain();
      toast(
        <span className="flex items-center gap-2.5">
          {holder && <PeerAvatar peer={holder} size="xs" />}
          <span>
            {last ? localizeLogEntry(last) : t("editLocked")}
            {explain && (
              <span className="block text-muted-foreground">{t("editLockExplain")}</span>
            )}
          </span>
        </span>,
        { id: "edit-locked", duration: explain ? 8000 : 4000 },
      );
    }
    prev.current.mode = state?.mode;
    prev.current.port = port;
    prev.current.count = count;
  }, [state?.overridden, state?.mode, state?.log, port]);
}

/** Notify when a plugin is added during a session. Mention if it is missing
 *  locally. Find new entries from the previous final item because the log is a
 *  capped deque without ids. */
function usePluginToasts(state: ExtState | undefined, port: number | undefined) {
  const installed = useInstalledPlugins();
  const prev = useRef<{ port?: number; lastKey: string; len: number }>({
    lastKey: "",
    len: 0,
  });
  useEffect(() => {
    if (!state) return;
    const inSession = state.mode === "hosting" || state.mode === "client";
    const log = state.log ?? [];
    const samePort = prev.current.port === port;
    const newEntries: LogEntry[] = [];
    if (samePort && prev.current.lastKey) {
      let idx = -1;
      for (let i = log.length - 1; i >= 0; i--) {
        if (JSON.stringify(log[i]) === prev.current.lastKey) {
          idx = i;
          break;
        }
      }
      if (idx >= 0) newEntries.push(...log.slice(idx + 1));
      else if (log.length > prev.current.len) newEntries.push(...log.slice(prev.current.len));
    }
    prev.current = {
      port,
      lastKey: log.length ? JSON.stringify(log[log.length - 1]) : "",
      len: log.length,
    };
    for (const e of newEntries) {
      // What a session's end or a rejoin did to the guest's copy: these come from
      // outside a session.
      if (e.code === "copy_opened" || e.code === "copy_not_saved" || e.code === "copy_not_saved_media") {
        toast(localizeLogEntry(e));
        continue;
      }
      if (e.code === "own_version_kept") {
        toast(localizeLogEntry(e), {
          action: reveal(String(e.params?.path ?? "")),
          duration: 15000,
        });
        continue;
      }
      if (e.code === "notes_full") {
        toast(localizeLogEntry(e));
        continue;
      }
      if (!inSession) continue;
      // Progressive join: a snapped-back edit while loading, and the moment
      // editing unlocks. The extension rate-limits the former. An item's media
      // not arriving is in the HUD as well, which may be off.
      if (e.code === "loading_readonly" || e.code === "media_ready" || e.code === "media_timeout") {
        toast(localizeLogEntry(e));
        continue;
      }
      if (e.code !== "plugin_added" && e.code !== "plugins_added") continue;
      const plugin = e.code === "plugin_added" ? String(e.params?.plugin ?? "") : "";
      const status = plugin ? pluginStatus(plugin, installed) : "unknown";
      const missing = status === "missing" || status === "format";
      const text = localizeLogEntry(e);
      toast(
        missing ? (
          <span>
            {text}
            <span className="block text-amber-500">{t("pluginNotInstalledHere")}</span>
          </span>
        ) : (
          text
        ),
      );
    }
  }, [state, port, installed]);
}

export default function App() {
  const instance = useActiveInstance();
  const state = instance?.state;
  const reaper = useReaperStatus();
  // Settings is a screen of this window on Windows and Linux (macOS has its own
  // Settings window), so the acknowledgements and joined projects return to it
  // only there.
  const [settingsOpen, setSettingsOpen] = useState(
    resumed?.screen === "settings" ||
      ((resumed?.screen === "credits" || resumed?.screen === "joined" || resumed?.screen === "news") && ownTitleBar),
  );
  const [creditsOpen, setCreditsOpen] = useState(resumed?.screen === "credits");
  const [joinedOpen, setJoinedOpen] = useState(resumed?.screen === "joined");
  const [newsOpen, setNewsOpen] = useState(resumed?.screen === "news");
  useLang(); // re-render the whole tree when the language changes
  const appVersion = useAppVersion();

  // Remembered across the restart after an update.
  const screenRef = useRef({ settingsOpen, creditsOpen, joinedOpen, newsOpen });
  screenRef.current = { settingsOpen, creditsOpen, joinedOpen, newsOpen };
  useEffect(() => {
    trackScreen(() =>
      screenRef.current.creditsOpen
        ? "credits"
        : screenRef.current.joinedOpen
          ? "joined"
          : screenRef.current.newsOpen
            ? "news"
            : screenRef.current.settingsOpen
              ? "settings"
              : null,
    );
  }, []);

  // The window starts hidden (no blank flash). A normal launch shows it once
  // the first frame is up; the restart after an update waits for REAPER's
  // state too (briefly), so it comes back looking as it left.
  const hasInstanceState = !!instance?.state;
  const revealed = useRef(false);
  useEffect(() => {
    if (revealed.current) return;
    if (!resumed || hasInstanceState) {
      revealed.current = true;
      // After this commit has painted; a timer, since a hidden window may not
      // run animation frames.
      setTimeout(() => revealWindow(!!resumed), 0);
      return;
    }
    const id = setTimeout(() => {
      if (revealed.current) return;
      revealed.current = true;
      revealWindow(true);
    }, 1500);
    return () => clearTimeout(id);
  }, [hasInstanceState]);
  // Every cross-render hook below is keyed to the instance as well as the mode:
  // the active instance swaps wholesale on a tab click or when a REAPER quits,
  // and none of this state carries across.
  const activePort = instance?.port;
  const flashPeers = usePresenceToasts(state, activePort);
  // Before the toasts: an error the block takes over gets none.
  const onLastSession = useLastSessionFeed(state, activePort);
  useErrorToasts(state, activePort, onLastSession);
  useCallBack(state, activePort);
  useOverrideToasts(state, activePort);
  usePluginToasts(state, activePort);
  const { talk, openTalk, closeTalk } = useTalk(state, activePort);

  // Remember the last connected mode so a closed REAPER gets a clear message
  // instead of looking like a first launch.
  const lastLive = useRef<{ mode: Mode } | null>(null);
  useEffect(() => {
    if (state) lastLive.current = { mode: state.mode };
  }, [state]);

  // `reamesh://` invite links the OS hands the app (clicked in a chat or a
  // browser), at launch or into the running instance. The Lobby's invite field
  // picks them up from lib/invite; while a session is up they wait there, and
  // the user is told so. Outside Tauri (plain-browser dev) the plugin call
  // rejects and nothing is wired.
  const [news, setNews] = useState(whatsNewDue);
  const modeRef = useRef<Mode | undefined>(undefined);
  modeRef.current = state?.mode;
  useEffect(() => {
    let unlisten: (() => void) | undefined;
    const take = (urls: string[]) => {
      // REAPER's "Open the ReaMesh app" action, when the app wasn't running.
      if (urls.some(isOpenLink)) void invoke("focus_main_window").catch(() => {});
      // A relay code asks right where it is, whatever the screen.
      const relay = urls.find(isRelayCode);
      if (relay) offerRelayLink(relay);
      const link = urls.find(isInviteLink);
      if (!link) return;
      offerInvite(link);
      setNews(false);
      const m = modeRef.current;
      // A question that is still open was about another invite.
      if (m !== "downloading") dropAsk(false);
      if (m === "hosting" || m === "client" || m === "downloading") toast(t("inviteWaitsInLobby"));
      else closeTalk();
    };
    onOpenUrl(take)
      .then((f) => (unlisten = f))
      .catch(() => {});
    // The link that started the app went out before this page could listen. The
    // restart after an update gets the old one passed again.
    if (!resumed) {
      getCurrent()
        .then((urls) => urls && take(urls))
        .catch(() => {});
    }
    return () => unlisten?.();
  }, []);
  // REAMESH_* actions pressed in REAPER that are the app's to carry out.
  useEffect(
    () =>
      onExtAction(({ action, show, port }) => {
        if (action === "show") void invoke("focus_main_window").catch(() => {});
        else if (action === "hud" && show !== undefined) setOverlaySetting("hud", show);
        else if (action === "cursors" && show !== undefined) setOverlaySetting("cursors", show);
        else if (action === "notes" && show !== undefined) setOverlaySetting("notes", show);
        else if (action === "message") {
          // The HUD that is up for this REAPER opens its field by itself.
          if (getOverlaySettings().hud && getActivePort() === port) return;
          if (!getConnections().instances.find((i) => i.port === port)?.chat?.live) return;
          askHudMessage(port);
          setOverlaySetting("hud", true);
          setActivePort(port);
        }
      }),
    [],
  );
  const reaperClosed = !state && lastLive.current != null;
  const closedWasSession =
    reaperClosed &&
    (lastLive.current?.mode === "hosting" || lastLive.current?.mode === "client");

  // A running REAPER answers within a few hundred ms of launch. Until this
  // grace passes, a missing state shows the blank checking screen instead of
  // "Waiting for REAPER", so a normal start goes straight to the lobby without
  // flashing the waiting screen and its "REAPER found" handoff.
  const [launchGrace, setLaunchGrace] = useState(true);
  useEffect(() => {
    const id = setTimeout(() => setLaunchGrace(false), LAUNCH_GRACE_MS);
    // No REAPER runs, so none is about to answer.
    void runsAtLaunch.then((runs) => {
      if (!runs) setLaunchGrace(false);
    });
    return () => clearTimeout(id);
  }, []);
  const holdBlank = launchGrace && !state && lastLive.current == null;

  // The first-run setup opens while the extension isn't installed and no
  // REAPER answers, and stays until it says it is done: installing is a step
  // of it, not its end. Someone who already has a name gets the launch grace
  // first, since their REAPER may be about to answer.
  const missing = !!reaper && !reaper.installed && !state;
  const [setup, setSetup] = useState(false);
  const [setups, setSetups] = useState(0);
  if (!setup && missing && (!launchGrace || !getProfile().name.trim())) {
    setSetup(true);
    setSetups(setups + 1);
  }

  // Hold the Disconnected screen briefly after REAPER answers so its
  // success animation finishes before the lobby appears. `waiting` matches
  // the render condition below.
  const hasState = !!state;
  const waiting =
    !settingsOpen &&
    !creditsOpen &&
    !joinedOpen &&
    !newsOpen &&
    reaper !== undefined &&
    !holdBlank &&
    !state &&
    !setup;
  const [foundBeat, setFoundBeat] = useState(false);
  // Detect the waiting-to-connected transition during render. This avoids a
  // one-frame trip through the lobby that would replay the entire entrance.
  const [prevWaiting, setPrevWaiting] = useState(waiting);
  if (prevWaiting !== waiting) {
    setPrevWaiting(waiting);
    if (prevWaiting && hasState) setFoundBeat(true);
  }
  useEffect(() => {
    // Clear the beat after the handoff, or immediately if the connection drops.
    if (!foundBeat) return;
    if (!hasState) {
      setFoundBeat(false);
      return;
    }
    const id = setTimeout(() => setFoundBeat(false), 1400);
    return () => clearTimeout(id);
  }, [foundBeat, hasState]);

  // Keep the completed download screen visible briefly before showing Session.
  // Detect this during render to keep the same screen mounted, and key it by
  // port so switching to another client instance cannot trigger the beat.
  const [doneBeat, setDoneBeat] = useState<number | null>(null);
  const [prevInst, setPrevInst] = useState({ port: instance?.port, mode: state?.mode });
  if (prevInst.port !== instance?.port || prevInst.mode !== state?.mode) {
    if (
      prevInst.port === instance?.port &&
      prevInst.mode === "downloading" &&
      state?.mode === "client" &&
      instance?.port != null
    )
      setDoneBeat(instance.port);
    setPrevInst({ port: instance?.port, mode: state?.mode });
  }
  const beatActive = doneBeat != null && doneBeat === instance?.port;
  useEffect(() => {
    if (doneBeat == null) return;
    // Drop the beat if the session ends or the active instance changes.
    if (doneBeat !== instance?.port || state?.mode !== "client") {
      setDoneBeat(null);
      return;
    }
    const id = setTimeout(() => setDoneBeat(null), 1100);
    return () => clearTimeout(id);
  }, [doneBeat, instance?.port, state?.mode]);

  /** Also from the screens Settings leads to, which would cover it. */
  const showSettings = () => {
    // Open first, refresh after: the screen must appear even if the status
    // probe throws (no backend in the plain-browser dev harness).
    setCreditsOpen(false);
    setJoinedOpen(false);
    setNewsOpen(false);
    setSettingsOpen(true);
    refreshStatus();
  };

  // `menu:settings` switches this window to Settings where Settings is a
  // screen of it (not macOS: Cmd+, opens the Settings window there). The macOS
  // About window's Acknowledgements button lands on `menu:credits`.
  useEffect(() => {
    const subs = [
      listen("menu:settings", () => showSettings()),
      listen("menu:credits", () => setCreditsOpen(true)),
      // The HUD's "Save as…" after a session ended: the folder dialog and the
      // copy's progress belong to this window, so it comes to the front.
      listen<string>("hud-save-copy", ({ payload }) => {
        if (!payload) return;
        invoke("show_main_window")
          .then(() => getCurrentWindow().setFocus())
          .catch(() => {});
        void saveCopyAs(payload);
      }),
    ];
    return () => {
      subs.forEach((un) => un.then((f) => f()));
    };
  }, []);

  // Windows and Linux have no application menu, so Ctrl+, opens Settings from the keyboard
  // (the macOS menu item already carries Cmd+,).
  useEffect(() => {
    if (!ownTitleBar) return;
    const onKey = (e: KeyboardEvent) => {
      if (e.ctrlKey && !e.altKey && !e.shiftKey && e.key === ",") {
        e.preventDefault();
        showSettings();
      }
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, []);

  // The lobby needs discovery running; the extension's browse is idempotent.
  // Addressed to the instance this render is for, never to whatever
  // `activePort` happens to be when the effect runs.
  const mode = state?.mode;
  const port = activePort;
  // An extension on a too-old REAPER runs as a stub that drops every command.
  const unsupported = state?.unsupported ?? null;
  useEffect(() => {
    if (mode === "idle" && port != null && !unsupported) send({ cmd: "browse" }, port);
  }, [mode, port, unsupported]);

  const { instances } = useConnections();

  // What's new stands in front of the Lobby, but holds nobody up who sets up REAPER,
  // is in a session or came with an invite: then it waits for the next start.
  if (news && (setup || mode === "downloading" || mode === "hosting" || mode === "client")) setNews(false);

  // The question before a join stands in front of the Lobby as long as the REAPER it
  // is for does nothing else, and turns into the download.
  const asked = useJoinAsk();
  const askedMode = asked && (instances.find((i) => i.port === asked.port)?.state?.mode ?? "gone");
  useEffect(() => {
    if (askedMode) followAsk(askedMode);
  }, [askedMode]);
  const ask = asked?.port === port ? asked : null;
  const asking = !!ask && (mode === "idle" || mode === "browsing") && ask.stage !== "under way";
  // The session it is about is only known from this network: gone is gone.
  const askedGone =
    ask?.stage === "asking" &&
    "session_id" in ask.target &&
    !!state &&
    !state.sessions.some((s) => s.session_id === ask.session && s.owner === ask.hostId);
  useEffect(() => {
    if (!askedGone) return;
    dropAsk();
    toast(t("lastSessionGone"));
  }, [askedGone]);

  // Bluetooth as a discovery fallback: scan in the Lobby, advertise while hosting.
  useNearbySync(mode, state?.ticket, port);

  const inSession = mode === "hosting" || mode === "client";
  useSessionHud(state, inSession, port, instance?.pid);

  // REAPER loads plugins only at startup: after an install it needs a restart
  // only if it was already running then (the app installs at launch, so a
  // REAPER started afterwards already has the new copy).
  const stale = useExtensionStale(instance?.pid);
  const [restartDismissed, setRestartDismissed] = useState(false);
  useEffect(() => {
    const un = listen("extension-installed", () => {
      setRestartDismissed(false);
      refreshStatus();
    });
    return () => {
      un.then((f) => f());
    };
  }, []);
  // App and extension must be the same build. Another protocol is refused
  // outright; another version of the same protocol too (e.g. the restart after
  // an app update, whose install happened at launch while REAPER kept the old
  // copy loaded), except that a session already running keeps going until it
  // ends, with a banner that can't be dismissed. A newer extension (the copy
  // pre-installed from a downloaded update) asks for the app update instead.
  const verSkew = instance?.state ? versionSkew(instance.version, appVersion) : "same";
  const protoSkewed = instance?.state ? protoSkew(instance.proto) : "same";
  const skew = protoSkewed !== "same" ? protoSkewed : inSession ? "same" : verSkew;
  const loadedOld = skew === "same" && verSkew === "older";
  const needsRestart =
    hasState && skew === "same" && (loadedOld || (stale && !restartDismissed));

  // A fresh state frame proves the main thread responded, even before the
  // watchdog clears `busy` on its next tick.
  const stateSeq = state ? JSON.stringify(state.progress) + state.mode + state.state : "";
  const [busySince, setBusySince] = useState("");
  useEffect(() => {
    if (instance?.busy) setBusySince(stateSeq);
  }, [instance?.busy]); // eslint-disable-line react-hooks/exhaustive-deps
  // Opening a project keeps REAPER busy anyway. When it takes long, a question may
  // have come up there, about missing files for one.
  const opening = !!state?.opening;
  const [openingLong, setOpeningLong] = useState(false);
  useEffect(() => {
    if (!opening) return;
    const id = setTimeout(() => setOpeningLong(true), OPENING_MS);
    return () => {
      clearTimeout(id);
      setOpeningLong(false);
    };
  }, [opening, port]);
  const busy = !!instance?.busy && stateSeq === busySince && (!opening || openingLong);

  // Every REAPER in a session, not only the one on screen: the quit handler
  // asks about them and leaves each. As text, so the effect runs on a change only.
  const sessions = JSON.stringify(
    instances
      .filter((i) => i.state?.mode === "hosting" || i.state?.mode === "client")
      .map((i) => {
        const hosting = i.state?.mode === "hosting";
        const files = hosting ? i.state?.waiting_media : i.state?.sending;
        return { port: i.port, hosting, transfer: (files ?? 0) > 0 };
      }),
  );
  useEffect(() => {
    setSessionState(JSON.parse(sessions));
  }, [sessions]);

  // A REAPER that answered but can't be used as it is has its own screen; the
  // setup can't help there.
  if (setup && state && (unsupported || skew !== "same" || inSession || mode === "downloading")) setSetup(false);

  const frame = useRef<HTMLDivElement>(null);

  const { chat, notes } = instance ?? {};
  // Not in a session and not on the way back into one: what waited for the host
  // is not going to be sent any more.
  const between = !inSession && mode !== "downloading" && !state?.reconnecting;

  // No setup while the check is pending or in plain-browser development.
  let screen: { key: string; node: React.ReactNode };
  if (creditsOpen) {
    screen = { key: "credits", node: <Credits onBack={() => setCreditsOpen(false)} /> };
  } else if (joinedOpen) {
    screen = { key: "joined", node: <JoinedProjects onBack={() => setJoinedOpen(false)} /> };
  } else if (newsOpen) {
    screen = { key: "news", node: <WhatsNew onBack={() => setNewsOpen(false)} /> };
  } else if (settingsOpen) {
    screen = {
      key: "settings",
      node: (
        <Settings
          onBack={() => setSettingsOpen(false)}
          onOpenCredits={() => setCreditsOpen(true)}
          onOpenJoined={() => setJoinedOpen(true)}
          onOpenNews={() => setNewsOpen(true)}
        />
      ),
    };
  } else if (!setup && (reaper === undefined || holdBlank)) {
    screen = { key: "checking", node: null };
  } else if (setup || foundBeat || !state) {
    screen = {
      key: "disconnected",
      node: (
        <BeforeReaper
          setup={(setup && reaper) || null}
          connected={hasState}
          onSetupDone={() => {
            setSetup(false);
            // It answered before there was any waiting: the finish still plays.
            if (hasState) setFoundBeat(true);
          }}
          found={foundBeat}
          closed={reaperClosed}
          closedWasSession={closedWasSession}
        />
      ),
    };
  } else if (unsupported) {
    screen = { key: "outdated", node: <Outdated info={unsupported} /> };
  } else if (skew !== "same") {
    screen = { key: "mismatch", node: <ExtMismatch skew={skew} reaperLoadedInstalled={stale === false} /> };
  } else if (!asking && talk === "chat" && chat && (chat.key || chat.unsent.length > 0) && port != null) {
    screen = {
      key: "chat",
      node: <Chat key={chat.key} chat={chat} state={state} port={port} between={between} onBack={closeTalk} />,
    };
  } else if (!asking && talk === "notes" && notes && (notes.key || notes.unsent.length > 0) && port != null) {
    screen = {
      key: "notes",
      node: (
        <Notes
          notes={notes}
          state={state}
          port={port}
          pid={instance?.pid ?? 0}
          between={between}
          onBack={closeTalk}
        />
      ),
    };
  } else if (mode === "downloading" || asking) {
    // A question that is still open is not about this download.
    const began = asking || ask?.stage !== "asking";
    screen = { key: "downloading", node: <Downloading state={state} port={port} ask={began ? ask : null} /> };
  } else if (beatActive && mode === "client") {
    // Keep the screen mounted while it switches to the completed state.
    screen = { key: "downloading", node: <Downloading state={state} port={port} done /> };
  } else if (mode === "hosting" || mode === "client") {
    screen = {
      key: "session",
      node: (
        <Session
          state={state}
          port={port ?? null}
          flashPeers={flashPeers}
          chat={chat}
          notes={notes}
          onOpenTalk={openTalk}
        />
      ),
    };
  } else if (news) {
    const read = () => {
      whatsNewSeen();
      setNews(false);
    };
    screen = { key: "whatsNew", node: <WhatsNew onDone={read} /> };
  } else {
    screen = {
      key: "lobby",
      node: <Lobby state={state} port={port ?? null} chat={chat} notes={notes} onOpenTalk={openTalk} />,
    };
  }

  return (
    <div ref={frame} className="relative flex h-full flex-col">
      <TitleBar onOpenSettings={showSettings} />
      {/* REAPER may be waiting on a modal dialog. */}
      <AnimatePresence>
        {needsRestart && (
          <motion.div
            key="restart"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            className="overflow-hidden"
          >
            <div
              role="status"
              className="mx-4 mt-2 mb-1.5 flex items-center gap-2.5 rounded-xl bg-card px-3 py-2.5"
            >
              <span className="flex-1 text-[12px] text-foreground/80">
                {loadedOld ? t("extUpdatedRestartSession") : t("extUpdatedRestart")}
              </span>
              {!loadedOld && (
                <button
                  type="button"
                  onClick={() => setRestartDismissed(true)}
                  className={cn(
                    "shrink-0 rounded px-1.5 py-0.5 text-[11px] text-muted-foreground transition-colors hover:text-foreground",
                    focusRing,
                  )}
                >
                  {t("firewallGotIt")}
                </button>
              )}
            </div>
          </motion.div>
        )}
      </AnimatePresence>
      <AnimatePresence>
        {busy && (
          <motion.div
            key="busy"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            className="overflow-hidden"
          >
            <div
              role="status"
              className="mx-4 mt-2 mb-1.5 flex items-center gap-3 rounded-xl bg-card px-3 py-2.5"
            >
              <span className="flex min-w-0 flex-1 flex-col">
                <span className="text-[12.5px] font-medium leading-tight text-foreground">
                  {t(opening ? "reaperBusyOpening" : "reaperBusyTitle")}
                </span>
                {!opening && (
                  <span className="text-[11.5px] leading-snug text-muted-foreground">
                    {t("reaperBusyHint")}
                  </span>
                )}
              </span>
              <Button
                variant="secondary"
                size="sm"
                className="h-7 shrink-0 px-2.5 text-[12px]"
                onClick={() => invoke("focus_reaper", { pid: instance?.pid ?? 0 }).catch(() => {})}
              >
                {t("reaperBusyShow")}
              </Button>
            </div>
          </motion.div>
        )}
      </AnimatePresence>
      <AnimatePresence mode="wait">
        <motion.main
          // The waiting screen keeps one key while REAPER answers (the port
          // appears at that moment): the same spinner pours into the R instead
          // of the screen remounting and fading a new one in. A setup opens as
          // a new screen and shares its key with the waiting after it.
          key={screen.key + (screen.key === "disconnected" ? setups : (port ?? ""))}
          ref={enterScreen}
          tabIndex={-1}
          className="flex min-h-0 flex-1 flex-col outline-none"
          // The old screen goes out of focus quickly and the new one comes
          // into focus on the swap spring, so the window is barely empty in
          // between. `filter: none` afterwards: a lingering filter would make
          // this the containing block of everything fixed inside it.
          initial={{ opacity: 0, y: 4, filter: "blur(4px)" }}
          animate={{
            opacity: 1,
            y: 0,
            filter: "blur(0px)",
            transition: SCREEN_IN,
            transitionEnd: { filter: "none" },
          }}
          exit={{ opacity: 0, filter: "blur(4px)", transition: SCREEN_OUT }}
        >
          {screen.node}
        </motion.main>
      </AnimatePresence>
      <NameFlight root={frame} screen={screen.key} name={state?.session || (asking && ask?.name) || ""} />
      <RelayLinkDialog hosting={state?.mode === "hosting"} />
      <Toaster />
    </div>
  );
}
