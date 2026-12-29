import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { ArrowLeft, ChevronRight, Copy, ExternalLink, Plus, Star } from "lucide-react";
import { AnimatePresence, motion } from "motion/react";
import { invoke } from "@tauri-apps/api/core";
import { open } from "@tauri-apps/plugin-dialog";
import { openUrl } from "@tauri-apps/plugin-opener";
import { toast } from "sonner";
import { Button } from "@/components/ui/button";
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from "@/components/ui/dialog";
import { Input } from "@/components/ui/input";
import { Switch } from "@/components/ui/switch";
import { Divider, Group, SectionLabel } from "@/components/Group";
import { PathField } from "@/components/PathField";
import { ProfileEditor } from "@/components/ProfileEditor";
import { DrawnCheck, SwapIcon } from "@/components/Swap";
import { Hint } from "@/components/Hint";
import { buildDiagnostics } from "@/lib/diagnostics";
import { LANGUAGES, getLangPref, resolveLang, setLangPref, t, useLang, type LangPref, type MsgKey } from "@/lib/i18n";
import {
  getReaperPath,
  installExtension,
  refreshStatus,
  removeExtension,
  setReaperPath,
  useExtensionStale,
  useReaperStatus,
} from "@/lib/install";
import { useActiveInstance } from "@/lib/connection";
import {
  checkForUpdate,
  restartToUpdate,
  setUpdateAuto,
  setUpdateChannel,
  channelLabel,
  useUpdateChannel,
  useAppVersion,
  useUpdate,
  useUpdateAuto,
} from "@/lib/updater";
import {
  type OverlaySettings,
  setOverlaySetting,
  useOverlaySettings,
} from "@/lib/overlaySettings";
import { isMac } from "@/lib/platform";
import { formatBytes } from "@/lib/format";
import { listJoinedProjects } from "@/screens/JoinedProjects";
import { PROTO } from "@/lib/version";
import { nearbyBlocked, setNearby, useNearby } from "@/lib/nearby";
import { opensReaper, setOpensReaper } from "@/lib/reaper";
import { cn, focusRing } from "@/lib/utils";
import { REPO_URL, finishStarAsk } from "@/lib/starAsk";
import {
  DEFAULT_CUSTOM_FOLDER,
  DEFAULT_MEDIA_FOLDER,
  FOLDER_VARS,
  cleanRelativeFolder,
  expandFolderTemplate,
  setMediaFolder,
  useMediaFolder,
  type FolderVar,
  type MediaFolderMode,
} from "@/lib/mediaFolder";
import { send } from "@/lib/connection";
import { MAX_RELAYS, parseRelayCode, relayHost, type RelayCode } from "@/lib/relay";
import { addRelay, relayAbout, removeRelay, useRelays } from "@/lib/relays";
import { noticeApplies, noticeLine, relayNotes, relayVersionLine } from "@/lib/relayInfo";
import { relayKeepsList, relayName, useRelayWatch } from "@/lib/relayLists";
import type { Instance, RelayList, RelayTest } from "@/lib/types";

const SOURCE_URL = REPO_URL;

// The chosen option's surface slides across, on the same spring as the join
// mode picker in the trust dialog.
const PILL = { type: "spring", stiffness: 400, damping: 38 } as const;

/** What this binary was built from (backend `build_info`). */
type BuildInfo = { commit: string; buildTime: number; release: boolean };

// `hud` rows only mean something while the HUD is shown and grey out without it.
// Marks and cursors are drawn inside REAPER and tracks also show in the Session
// roster, so they stay independent.
const OVERLAY_TOGGLES: { key: keyof OverlaySettings; label: () => string; hud?: true }[] = [
  { key: "hud", label: () => t("olShow") },
  { key: "roster", label: () => t("olRoster"), hud: true },
  { key: "trackNumbersOnly", label: () => t("olTrackNumbersOnly") },
  { key: "rememberPos", label: () => t("olRememberPos"), hud: true },
  { key: "tint", label: () => t("olItemTint") },
  { key: "cursors", label: () => t("olCursors") },
  { key: "shareCursor", label: () => t("olShareCursor") },
];

/** A settings row: label (and optional status line) left, one control right. */
function Row({
  label,
  sub,
  children,
}: {
  label: React.ReactNode;
  sub?: React.ReactNode;
  children?: React.ReactNode;
}) {
  return (
    <div className="flex min-h-11 items-center gap-3 px-3 py-2">
      <div className="min-w-0 flex-1">
        <p className="truncate text-[13px]">{label}</p>
        {sub && <p className="text-pretty text-[12px] leading-snug text-muted-foreground">{sub}</p>}
      </div>
      {children}
    </div>
  );
}

/** Animates its own height when what is inside changes size, on the pill's
 *  spring, so a longer or shorter line under a control grows into place. */
function AutoHeight({ children }: { children: React.ReactNode }) {
  const inner = useRef<HTMLDivElement>(null);
  const [height, setHeight] = useState<number | "auto">("auto");
  useLayoutEffect(() => {
    const el = inner.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setHeight(el.offsetHeight));
    ro.observe(el);
    return () => ro.disconnect();
  }, []);
  return (
    // The clip reaches a few pixels past the text on every side, so a blur
    // crossfade inside isn't cut off at the edges; the negative margins keep
    // the layout where it was.
    <motion.div
      initial={false}
      animate={{ height }}
      transition={PILL}
      className="-mx-1 -mb-1 overflow-hidden"
    >
      <div ref={inner} className="relative px-1 pb-1">
        {children}
      </div>
    </motion.div>
  );
}

/** Placeholder chips under the custom folder field: the label for each `$name`. */
const FOLDER_VAR_LABEL: Record<FolderVar, MsgKey> = {
  project: "mediaVarProject",
  author: "mediaVarAuthor",
  date: "mediaVarDate",
  year: "mediaVarYear",
  month: "mediaVarMonth",
  day: "mediaVarDay",
  time: "mediaVarTime",
};

/** REAPER's default media folder for new projects (Project Settings →
 *  Media, saved as default), read from reaper.ini by the backend; null when
 *  none is set. Read again when the REAPER folder changes. */
function useReaperMediaDefault(): string | null {
  const resource = useReaperStatus()?.resourcePath;
  const [folder, setFolder] = useState<string | null>(null);
  useEffect(() => {
    let live = true;
    invoke<string | null>("reaper_media_default").then(
      (v) => live && setFolder(v ?? null),
      () => live && setFolder(null),
    );
    return () => {
      live = false;
    };
  }, [resource]);
  return folder;
}

/** The line under "As in REAPER": REAPER's default for new projects when it
 *  names a folder inside the project, else what the choice means in general. */
function reaperLine(fallback: string | null): { key: string; node: React.ReactNode } {
  const folder = fallback ? cleanRelativeFolder(fallback) : "";
  return folder
    ? { key: "reaper-default", node: t("mediaFolderReaperDefault", { folder }) }
    : { key: "reaper", node: t("mediaFolderReaperSub", { folder: DEFAULT_MEDIA_FOLDER }) };
}

/** Where hosting puts media it copies into the project: REAPER's own media
 *  folder for the project (the default), next to the project file, or a
 *  folder of the user's naming inside the project, which may use
 *  placeholders the extension fills in when hosting starts. */
function MediaFolderSection() {
  const media = useMediaFolder();
  const project = useActiveInstance()?.state?.project;
  const reaperDefault = useReaperMediaDefault();
  const input = useRef<HTMLInputElement>(null);
  const modes: { value: MediaFolderMode; label: string }[] = [
    { value: "reaper", label: t("mediaFolderReaper") },
    { value: "beside", label: t("mediaFolderBeside") },
    { value: "custom", label: t("mediaFolderCustom") },
  ];
  const custom = media.mode === "custom";
  const folder = media.folder.trim();
  const values = { project: project || t("mediaVarProject"), author: t("mediaVarAuthor"), at: new Date() };
  const typed = cleanRelativeFolder(expandFolderTemplate(folder, values));
  const fallback = cleanRelativeFolder(expandFolderTemplate(DEFAULT_CUSTOM_FOLDER, values));
  const invalid = custom && folder !== "" && typed === "";
  // Keyed by what the line says, not its text: the preview follows typing in
  // place instead of crossfading on every key.
  const line: { key: string; node: React.ReactNode } = invalid
    ? {
        key: "invalid",
        node: <span className="text-amber-500">{t("mediaFolderInvalid", { folder: fallback })}</span>,
      }
    : custom
      ? { key: "preview", node: t("mediaFolderPreview", { folder: typed || fallback }) }
      : media.mode === "reaper"
        ? reaperLine(reaperDefault)
        : { key: "beside", node: t("mediaFolderBesideSub") };

  const insert = (v: FolderVar) => {
    const el = input.current;
    const cur = media.folder;
    const from = el?.selectionStart ?? cur.length;
    const to = el?.selectionEnd ?? cur.length;
    const token = `$${v}`;
    setMediaFolder({ folder: cur.slice(0, from) + token + cur.slice(to) });
    requestAnimationFrame(() => {
      el?.focus();
      el?.setSelectionRange(from + token.length, from + token.length);
    });
  };

  return (
    <section className="flex flex-col">
      <SectionLabel>{t("mediaFolderTitle")}</SectionLabel>
      <div role="radiogroup" aria-label={t("mediaFolderTitle")} className="mt-2 flex gap-1 rounded-xl bg-card p-1">
        {modes.map((o) => (
          <button
            key={o.value}
            type="button"
            role="radio"
            aria-checked={media.mode === o.value}
            onClick={() => setMediaFolder({ mode: o.value })}
            className={cn(
              "relative h-7 min-w-0 flex-1 rounded-lg px-1.5 text-[12px] font-medium transition-colors",
              media.mode === o.value ? "text-foreground" : "text-muted-foreground hover:text-foreground",
              focusRing,
            )}
          >
            {media.mode === o.value && (
              <motion.span
                layoutId="media-folder-pill"
                className="absolute inset-0 rounded-lg bg-foreground/[0.14]"
                transition={PILL}
              />
            )}
            {/* Truncate the label, not the button: a clipping button cut the
                pill off as it slid over from its neighbour. */}
            <span className="relative block truncate">{o.label}</span>
          </button>
        ))}
      </div>
      <AnimatePresence initial={false}>
        {custom && (
          <motion.div
            key="custom"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={PILL}
            // A pixel of room keeps the field's ring unclipped while it folds.
            className="-mx-px overflow-hidden px-px"
          >
            <div className="flex flex-col gap-1.5 pt-2 pb-px">
              <Input
                ref={input}
                value={media.folder}
                aria-label={t("mediaFolderCustom")}
                placeholder={DEFAULT_CUSTOM_FOLDER}
                spellCheck={false}
                autoCorrect="off"
                autoCapitalize="off"
                className={cn("h-8 border-0 bg-card text-[13px]", invalid && "ring-1 ring-red-500/70")}
                onChange={(e) => setMediaFolder({ folder: e.target.value })}
              />
              <div className="flex flex-wrap gap-1">
                {FOLDER_VARS.map((v) => (
                  <Hint key={v} label={`$${v}`}>
                    <button
                      type="button"
                      onClick={() => insert(v)}
                      className={cn(
                        "h-6 rounded-md bg-card px-2 text-[11.5px] font-medium text-muted-foreground transition-colors hover:text-foreground",
                        focusRing,
                      )}
                    >
                      {t(FOLDER_VAR_LABEL[v])}
                    </button>
                  </Hint>
                ))}
              </div>
            </div>
          </motion.div>
        )}
      </AnimatePresence>
      <AutoHeight>
        <AnimatePresence mode="popLayout" initial={false}>
          <motion.p
            key={line.key}
            initial={{ opacity: 0, filter: "blur(2px)" }}
            animate={{ opacity: 1, filter: "blur(0px)" }}
            exit={{ opacity: 0, filter: "blur(2px)" }}
            transition={{ duration: 0.18, ease: "easeOut" }}
            className="px-1 pt-2 text-pretty text-[12px] leading-snug text-muted-foreground"
          >
            {line.node}
          </motion.p>
        </AnimatePresence>
      </AutoHeight>
    </section>
  );
}

/** What a relay test said, as one short line. */
function relayOutcomeText(outcome: string): string {
  switch (outcome) {
    case "testing":
      return t("relayTesting");
    case "ok":
      return t("relayOk");
    case "bad_key":
      return t("relayBadKey");
    case "banned":
      return t("relayBanned");
    case "expired":
      return t("relayExpired");
    case "full":
      return t("relayIsFull");
    case "not_relay":
      return t("relayNotRelay");
    case "unreachable":
      return t("relayUnreachable");
    case "timeout":
      return t("relayTimeout");
    case "invalid":
      return t("relayInvalid");
    default:
      return t("relayRefused");
  }
}

/** Whether a relay keeps a session list, as a row's second line. */
function relayListText(peer: string, list: RelayList | undefined): string | undefined {
  if (!list && !relayKeepsList(peer, list)) return undefined;
  if (!relayKeepsList(peer, list)) return t("relayListOff");
  return list?.count ? t("relayListOn", { count: list.count }) : t("relayListOnEmpty");
}

// The relays this install hosts through. A test answers on the `relay`
// message, so it is matched to its row by request id. The section is
// "Network": rows about how others reach this device follow as children.
function RelaySection({
  instance,
  ghost,
  children,
}: {
  instance: Instance | null;
  ghost: string;
  children?: React.ReactNode;
}) {
  const relays = useRelays();
  const [adding, setAdding] = useState(false);
  const [draft, setDraft] = useState("");
  const [error, setError] = useState("");
  const [pending, setPending] = useState<Record<string, string>>({});
  const [results, setResults] = useState<Record<string, RelayTest>>({});
  const test = instance?.relay?.test ?? null;
  const appVersion = useAppVersion();
  // How the relays stand, for the rows below (at most once a minute out there).
  const port = instance?.port;
  useEffect(() => {
    if (port !== undefined && relays.length > 0) send({ cmd: "relay_info" }, port);
  }, [port, relays.length]);
  useEffect(() => {
    if (!test || pending[test.peer] !== test.id) return;
    setResults((r) => ({ ...r, [test.peer]: test }));
    if (test.outcome !== "testing") {
      setPending((p) => {
        const { [test.peer]: _, ...rest } = p;
        return rest;
      });
    }
  }, [test, pending]);
  // A hosting run keeps the relays it started with.
  const hosting = instance?.state?.mode === "hosting";
  // A hosting run reports these by itself, on the connection it already has.
  useRelayWatch("settings", !hosting, instance?.port ?? null, send);
  const changed = () => {
    if (hosting) toast(t("relayNextHost"));
  };

  const runTest = (r: RelayCode) => {
    const id = `${r.peer.slice(-8)}-${Date.now()}`;
    setPending((p) => ({ ...p, [r.peer]: id }));
    setResults((x) => ({ ...x, [r.peer]: { id, peer: r.peer, outcome: "testing" } }));
    send({ cmd: "relay_test", code: r.code, id }, instance?.port);
  };
  const cancel = () => {
    setAdding(false);
    setDraft("");
    setError("");
  };
  const submit = async () => {
    const parsed = parseRelayCode(draft);
    if (!parsed) return setError(t("relayInvalid"));
    if (relays.some((r) => r.peer === parsed.peer)) return setError(t("relayDuplicate"));
    if (await addRelay(draft)) {
      cancel();
      changed();
      if (instance) runTest(parsed);
    }
  };
  const remove = (peer: string) =>
    removeRelay(peer).then(changed, (e) => toast.error(String(e)));

  return (
    <section className="space-y-2">
      <SectionLabel>{t("network")}</SectionLabel>
      <Group>
        {relays.map((r, i) => {
          const result = results[r.peer];
          // Neutral when it works; only a failure is worth a colour.
          const failed = !!result && result.outcome !== "testing" && result.outcome !== "ok";
          const about = relayAbout(instance?.relay?.info, r.peer);
          const notes = relayNotes(about);
          const facts = [
            relayVersionLine(about, appVersion),
            result?.rtt ? `${result.rtt} ms` : "",
            about?.max_hosts ? t("relayHosts", { hosts: about.hosts ?? 0, max: about.max_hosts }) : "",
          ].filter(Boolean);
          // Whom to ask stays out of sight until there is something to ask.
          const contact =
            about?.contact && (failed || notes.some((n) => n.warn)) ? about.contact : "";
          return (
            <div key={r.peer}>
              {i > 0 && <Divider inset={false} />}
              <Row
                label={relayName(r)}
                sub={
                  result ? (
                    <span className={cn(failed && "text-amber-500")}>
                      {relayOutcomeText(result.outcome)}
                    </span>
                  ) : (
                    (relayListText(r.peer, instance?.relay?.lists[r.peer]) ??
                    (r.label ? relayHost(r) : undefined))
                  )
                }
              >
                <Button
                  variant="ghost"
                  size="sm"
                  className={ghost}
                  disabled={!instance || !!pending[r.peer]}
                  onClick={() => runTest(r)}
                >
                  {t("relayTest")}
                </Button>
                <Button
                  variant="ghost"
                  size="sm"
                  className={cn(ghost, "text-muted-foreground hover:text-destructive")}
                  onClick={() => remove(r.peer)}
                >
                  {t("removeShort")}
                </Button>
              </Row>
              {/* Below the row: these lines need its full width. */}
              {(facts.length > 0 || noticeApplies(about?.notice) || notes.length > 0 || contact) && (
                <div className="-mt-1 space-y-0.5 px-3 pb-2 text-pretty text-[12px] leading-snug text-muted-foreground">
                  {facts.length > 0 && <p>{facts.join(" · ")}</p>}
                  {noticeApplies(about?.notice) && <p>{noticeLine(about.notice)}</p>}
                  {notes.map((n) => (
                    <p key={n.key} className={cn(n.warn && "text-amber-500")}>
                      {t(n.key, n.params)}
                    </p>
                  ))}
                  {contact && <p>{t("relayContact", { contact })}</p>}
                </div>
              )}
            </div>
          );
        })}
        {relays.length > 0 && (adding || relays.length < MAX_RELAYS) && <Divider inset={false} />}
        {(adding || relays.length < MAX_RELAYS) && (
          <div className="flex flex-col">
            <button
              type="button"
              aria-expanded={adding}
              onClick={() => (adding ? cancel() : setAdding(true))}
              // Open, the row heads the field below: only the close mark reacts.
              className={cn(
                "group text-left transition-colors",
                !adding && "hover:bg-white/[0.03]",
                focusRing,
              )}
            >
              <Row label={t("relayAdd")} sub={relays.length === 0 ? t("relaySettingsSub") : undefined}>
                <Plus
                  className={cn(
                    "size-3.5 text-muted-foreground transition-[transform,color]",
                    adding && "rotate-45 group-hover:text-foreground",
                  )}
                  aria-hidden="true"
                />
              </Row>
            </button>
            <AnimatePresence initial={false}>
              {adding && (
                <motion.div
                  key="relay-form"
                  // Height only: fading would put the half-transparent Add
                  // button on its own layer, and its text jumps when that ends.
                  initial={{ height: 0 }}
                  animate={{ height: "auto" }}
                  exit={{ height: 0 }}
                  transition={PILL}
                  className="overflow-hidden"
                >
                  <form
                    className="space-y-2 px-3 pt-1 pb-3"
                    onSubmit={(e) => {
                      e.preventDefault();
                      submit().catch((err) => setError(String(err)));
                    }}
                  >
                    <div className="flex gap-2">
                      <Input
                        autoFocus
                        value={draft}
                        aria-invalid={!!error}
                        aria-label={t("relayPaste")}
                        placeholder={t("relayPaste")}
                        spellCheck={false}
                        autoComplete="off"
                        onChange={(e) => {
                          setDraft(e.target.value);
                          setError("");
                        }}
                        onKeyDown={(e) => e.key === "Escape" && cancel()}
                        className="h-8 border-0 bg-muted text-[13px]"
                      />
                      <Button
                        type="submit"
                        size="sm"
                        variant="secondary"
                        className="h-8 shrink-0 px-3 text-[12px]"
                        disabled={!draft.trim()}
                      >
                        {t("relayAddShort")}
                      </Button>
                    </div>
                    {error && (
                      <p role="status" className="px-0.5 text-[12px] text-red-400">
                        {error}
                      </p>
                    )}
                  </form>
                </motion.div>
              )}
            </AnimatePresence>
          </div>
        )}
        {children && (
          <>
            <Divider inset={false} />
            {children}
          </>
        )}
      </Group>
    </section>
  );
}

// Where Settings stood when it opened a sub-screen: Back returns there.
let returnScroll = 0;

// App settings. On Windows a full-screen screen of the main window, reached
// from the title-bar gear or Ctrl+, (with `onBack`); on macOS the content of the
// Settings window, from Cmd+, (without: the window's own title bar names it).
// Grouped rows with one control each; your name and colour on top (the Lobby
// edits them too).
export function Settings({
  onBack,
  onOpenCredits,
  onOpenJoined,
}: {
  onBack?: () => void;
  onOpenCredits: () => void;
  onOpenJoined: () => void;
}) {
  const [busy, setBusy] = useState(false);
  const status = useReaperStatus();
  const nearby = useNearby();
  const hasCustom = !!getReaperPath();
  const overlay = useOverlaySettings();
  const update = useUpdate();
  const updateAuto = useUpdateAuto() ?? true;
  const channel = useUpdateChannel();
  const version = useAppVersion();
  const instance = useActiveInstance();
  useLang(); // re-render when the language changes
  const [build, setBuild] = useState<BuildInfo | null>(null);
  useEffect(() => {
    invoke<BuildInfo>("build_info").then(setBuild, () => {});
  }, []);
  const [openAtStart, setOpenAtStart] = useState(opensReaper);
  const [joinedBytes, setJoinedBytes] = useState<number | null>(null);
  useEffect(() => {
    listJoinedProjects().then(
      (l) => setJoinedBytes(l.reduce((n, p) => n + p.bytes, 0)),
      () => {},
    );
  }, []);
  const buildDate =
    build && build.buildTime > 0
      ? new Date(build.buildTime * 1000).toLocaleString(resolveLang(), {
          dateStyle: "medium",
          timeStyle: "short",
        })
      : "";

  const pickFolder = async () => {
    const dir = await open({
      directory: true,
      title: t("locateReaperFolder"),
    });
    if (typeof dir === "string") {
      try {
        await setReaperPath(dir);
      } catch (e) {
        toast.error(String(e));
        return;
      }
      await refreshStatus();
    }
  };

  const useDefault = async () => {
    try {
      await setReaperPath(null);
    } catch (e) {
      toast.error(String(e));
      return;
    }
    await refreshStatus();
  };

  const install = async () => {
    setBusy(true);
    try {
      await installExtension();
      await refreshStatus();
      toast.success(t(instance ? "extInstalledToast" : "extInstalledIdleToast"));
    } catch (e) {
      toast.error(String(e));
    } finally {
      setBusy(false);
    }
  };

  const remove = async () => {
    setBusy(true);
    try {
      await removeExtension();
      await refreshStatus();
      toast.success(t(instance ? "extRemovedToast" : "extRemovedIdleToast"));
    } catch (e) {
      toast.error(String(e));
    } finally {
      setBusy(false);
    }
  };

  // The extension releases with the app. Once installed it only needs a word
  // when the REAPER that answers still runs an older copy (it loads plugins at
  // startup only), or when the file on disk somehow differs from ours.
  const stale = useExtensionStale(instance?.pid);
  const loadedOld =
    !!status?.installed &&
    (stale ||
      (!!instance?.version &&
        !!version &&
        instance.version !== version &&
        instance.version !== status.preinstalled));
  const extStatus = !status
    ? ""
    : !status.installed
      ? t("notInstalled")
      : !status.upToDate
        ? t("updateAvailable")
        : loadedOld
          ? t("extRestartToLoad", { version })
          : status.preinstalled && status.preinstalled !== version
            ? t("versionLabel", { version: status.preinstalled })
            : t("installed");
  const extWarn = !!status?.installed && (!status.upToDate || loadedOld);

  const updateSub =
    update.phase === "checking"
      ? t("updateChecking")
      : update.phase === "downloading"
        ? t("updateDownloading", { version: update.version })
        : update.phase === "ready"
          ? update.can_restart
            ? t("updateReady", { version: update.version })
            : t("updateReadyAfterSession", { version: update.version })
          : update.phase === "failed"
            ? t("updateCheckFailed")
            : update.phase === "current"
              ? t("upToDate")
              : "";
  const [confirmReset, setConfirmReset] = useState(false);
  const resetIdentity = async () => {
    setConfirmReset(false);
    try {
      const had = await invoke<boolean>("reset_network_identity");
      toast.success(had ? t("identityWasReset") : t("noIdentityYet"));
    } catch (e) {
      toast.error(String(e));
    }
  };

  const [restarting, setRestarting] = useState(false);
  const restartNow = async () => {
    setRestarting(true);
    try {
      await restartToUpdate();
    } catch (e) {
      setRestarting(false);
      toast.error(String(e));
    }
  };

  const langOptions: { value: LangPref; label: string }[] = [
    { value: "system", label: t("languageSystem") },
    ...LANGUAGES.map((l) => ({ value: l.code, label: l.name })),
  ];

  // Repeated clicks only extend the checkmark's stay, so spamming the row can't
  // make it flicker; a click while a copy is still being built is ignored.
  const [copied, setCopied] = useState(false);
  const copying = useRef(false);
  const copiedTimer = useRef<ReturnType<typeof setTimeout>>(undefined);
  useEffect(() => () => clearTimeout(copiedTimer.current), []);
  const copyDiagnostics = async () => {
    if (copying.current) return;
    copying.current = true;
    try {
      await navigator.clipboard.writeText(await buildDiagnostics());
      setCopied(true);
      clearTimeout(copiedTimer.current);
      copiedTimer.current = setTimeout(() => setCopied(false), 1600);
    } catch (e) {
      toast.error(String(e));
    } finally {
      copying.current = false;
    }
  };
  const ghost = "h-7 shrink-0 px-2.5 text-[12px]";

  const scroller = useRef<HTMLDivElement>(null);
  useLayoutEffect(() => {
    const el = scroller.current;
    const top = returnScroll;
    if (!el || !top) return;
    el.scrollTop = top;
    // Rows fill in as their status arrives: hold the spot until they have.
    const hold = new ResizeObserver(() => {
      el.scrollTop = top;
    });
    if (el.firstElementChild) hold.observe(el.firstElementChild);
    const settled = setTimeout(() => {
      returnScroll = 0;
      hold.disconnect();
    }, 500);
    return () => {
      clearTimeout(settled);
      hold.disconnect();
    };
  }, []);
  const leaveFor = (next: () => void) => () => {
    returnScroll = scroller.current?.scrollTop ?? 0;
    next();
  };

  return (
    // Style WebView2's scrollbar on Windows; keep the native macOS overlay.
    <div
      ref={scroller}
      className={cn("flex flex-1 flex-col overflow-y-auto", !isMac && "scroll-slim")}
    >
      <div className="w-full space-y-[18px] px-4 pt-1 pb-5">
        {onBack && (
          <div className="relative flex h-8 items-center">
            <Button
              variant="ghost"
              size="sm"
              className="-ml-1 h-8 gap-1.5 px-2 text-[13px] text-foreground/65 hover:text-foreground"
              onClick={onBack}
            >
              <ArrowLeft className="size-4" aria-hidden="true" />
              {t("back")}
            </Button>
            <h1 className="pointer-events-none absolute inset-0 grid place-items-center text-[15px] font-semibold">
              {t("settings")}
            </h1>
          </div>
        )}

        <section className="space-y-2">
          <SectionLabel>{t("profile")}</SectionLabel>
          <Group className="p-3">
            <ProfileEditor />
          </Group>
        </section>

        <section className="space-y-2">
          <SectionLabel>{t("language")}</SectionLabel>
          <div role="radiogroup" aria-label={t("language")} className="flex gap-1 rounded-xl bg-card p-1">
            {langOptions.map((o) => (
              <button
                key={o.value}
                type="button"
                role="radio"
                aria-checked={getLangPref() === o.value}
                onClick={() => setLangPref(o.value)}
                className={cn(
                  "relative h-7 flex-1 rounded-lg text-[12px] font-medium transition-colors",
                  getLangPref() === o.value
                    ? "text-foreground"
                    : "text-muted-foreground hover:text-foreground",
                  focusRing,
                )}
              >
                {getLangPref() === o.value && (
                  <motion.span
                    layoutId="language-pill"
                    className="absolute inset-0 rounded-lg bg-foreground/[0.14]"
                    transition={PILL}
                  />
                )}
                <span className="relative">{o.label}</span>
              </button>
            ))}
          </div>
        </section>

        <section className="space-y-2">
          <SectionLabel>{t("updates")}</SectionLabel>
          <Group>
            <Row
              // The channel is the switch two rows down; said once, there.
              label={version ? `ReaMesh ${version}` : "ReaMesh"}
              sub={
                updateSub && (
                  <span className={cn(update.phase === "failed" && "text-amber-500")}>
                    {updateSub}
                  </span>
                )
              }
            >
              {update.phase === "ready" ? (
                update.can_restart && (
                  <Button size="sm" className={ghost} disabled={restarting} onClick={restartNow}>
                    {t("restartNow")}
                  </Button>
                )
              ) : (
                <Button
                  size="sm"
                  variant="secondary"
                  className={ghost}
                  disabled={update.phase === "checking" || update.phase === "downloading"}
                  onClick={checkForUpdate}
                >
                  {t("checkUpdates")}
                </Button>
              )}
            </Row>
            <Divider inset={false} />
            <Row label={t("autoCheckUpdates")}>
              <Switch
                checked={updateAuto}
                onChange={setUpdateAuto}
                label={t("autoCheckUpdates")}
              />
            </Row>
            <Divider inset={false} />
            {/* Beta gets every release, Stable only the tested ones. Stable
                stays visible but greyed out until its first release. */}
            <Row label={t("updateChannel")}>
              <div
                role="radiogroup"
                aria-label={t("updateChannel")}
                className="flex shrink-0 gap-1 rounded-lg bg-muted p-0.5"
              >
                {(["beta", "stable"] as const).map((c) => {
                  const off = c === "stable" && !channel.stable_available;
                  return (
                    <button
                      key={c}
                      type="button"
                      role="radio"
                      aria-checked={channel.channel === c}
                      disabled={off}
                      onClick={() => setUpdateChannel(c)}
                      className={cn(
                        "relative h-6 rounded-md px-2.5 text-[12px] font-medium transition-colors",
                        channel.channel === c
                          ? "text-foreground"
                          : "text-muted-foreground hover:text-foreground",
                        off && "pointer-events-none opacity-40",
                        focusRing,
                      )}
                    >
                      {channel.channel === c && (
                        <motion.span
                          layoutId="update-channel-pill"
                          className="absolute inset-0 rounded-md bg-foreground/[0.14]"
                          transition={PILL}
                        />
                      )}
                      <span className="relative">{channelLabel(c)}</span>
                    </button>
                  );
                })}
              </div>
            </Row>
          </Group>
        </section>

        <section className="space-y-2">
          <SectionLabel>REAPER</SectionLabel>
          <Group>
            <div className="space-y-2 p-3">
              <PathField
                path={status?.resourcePath ?? t("notFoundBadge")}
                action={
                  <Button variant="ghost" size="sm" className={ghost} onClick={pickFolder}>
                    {t("change")}
                  </Button>
                }
              />
              {hasCustom && (
                <Button
                  variant="ghost"
                  size="sm"
                  className="h-7 w-full text-[12px] text-muted-foreground hover:text-foreground"
                  onClick={useDefault}
                >
                  {t("useDefault")}
                </Button>
              )}
              {/* Explain when the selected folder does not look like REAPER. */}
              {status && status.reaperFound && !status.isReaperDir && (
                <p role="status" className="px-0.5 text-[12px] leading-normal text-amber-500">
                  {t("notReaperDirWarning")}
                </p>
              )}
              {status && !status.reaperFound && (
                <Button
                  variant="ghost"
                  size="sm"
                  className="h-7 w-full gap-1.5 text-[12px] text-muted-foreground hover:text-foreground"
                  onClick={() => openUrl("https://www.reaper.fm/download.php")}
                >
                  {t("dontHaveReaper")}
                  <ExternalLink className="size-3" aria-hidden="true" />
                </Button>
              )}
            </div>
            <Divider inset={false} />
            <Row
              label={t("reaperExtension")}
              sub={
                // Neutral when all is well; only something to do is worth a colour.
                <span className={cn(extWarn && "text-amber-500")}>{extStatus}</span>
              }
            >
              {/* Installed and current: nothing to install, only removal. */}
              {!(status?.installed && status.upToDate) && (
                <Button
                  size="sm"
                  className={ghost}
                  disabled={busy || !status?.reaperFound}
                  onClick={install}
                >
                  {busy
                    ? t("installing")
                    : !status?.installed
                      ? t("installShort")
                      : t("updateShort")}
                </Button>
              )}
              {/* Offer explicit removal because uninstalling the app leaves the
                  extension in REAPER's UserPlugins folder. */}
              {status?.installed && (
                <Button
                  variant="ghost"
                  size="sm"
                  className={cn(ghost, "text-muted-foreground hover:text-destructive")}
                  disabled={busy}
                  onClick={remove}
                >
                  {t("removeShort")}
                </Button>
              )}
            </Row>
            <Divider inset={false} />
            <Row label={t("openReaperAtStart")}>
              <Switch
                checked={openAtStart}
                onChange={(on) => {
                  setOpensReaper(on);
                  setOpenAtStart(on);
                }}
                label={t("openReaperAtStart")}
              />
            </Row>
            {/* The project copies joins left on this disk: REAPER opens them. */}
            <Divider inset={false} />
            <button
              type="button"
              onClick={leaveFor(onOpenJoined)}
              className={cn("text-left transition-colors hover:bg-white/[0.03]", focusRing)}
            >
              <Row label={t("joinedProjects")}>
                {!!joinedBytes && (
                  <span className="shrink-0 text-[12px] text-muted-foreground tabular-nums">
                    {formatBytes(joinedBytes)}
                  </span>
                )}
                <ChevronRight className="size-3.5 text-muted-foreground" aria-hidden="true" />
              </Row>
            </button>
          </Group>
        </section>

        <MediaFolderSection />

        <section className="space-y-2">
          <SectionLabel>{t("overlaySettingsTitle")}</SectionLabel>
          <Group>
            {OVERLAY_TOGGLES.map((row, i) => {
              const off = row.hud && !overlay.hud;
              return (
                <div key={row.key}>
                  {i > 0 && <Divider inset={false} />}
                  <div className={cn("transition-opacity", off && "opacity-40")}>
                    <Row label={row.label()}>
                      <Switch
                        checked={overlay[row.key]}
                        onChange={(v) => setOverlaySetting(row.key, v)}
                        label={row.label()}
                        disabled={off}
                      />
                    </Row>
                  </div>
                </div>
              );
            })}
          </Group>
        </section>

        {nearby.supported && (
          <section className="space-y-2">
            <SectionLabel>{t("nearbySettings")}</SectionLabel>
            <Group>
              <Row
                label={t("nearbySettingsLabel")}
                sub={
                  nearby.enabled === true && nearbyBlocked(nearby)
                    ? t("nearbyBlocked")
                    : t("nearbySettingsSub")
                }
              >
                <Switch
                  checked={nearby.enabled === true}
                  onChange={setNearby}
                  label={t("nearbySettingsLabel")}
                />
              </Row>
              {/* Once denied, only System Settings can allow it again. */}
              {isMac && nearby.enabled === true && nearby.auth === "denied" && (
                <>
                  <Divider inset={false} />
                  <button
                    type="button"
                    onClick={() => invoke("open_bluetooth_settings").catch(() => {})}
                    className={cn("text-left transition-colors hover:bg-white/[0.03]", focusRing)}
                  >
                    <Row label={t("openSystemSettings")}>
                      <ExternalLink className="size-3.5 text-muted-foreground" aria-hidden="true" />
                    </Row>
                  </button>
                </>
              )}
            </Group>
          </section>
        )}

        <RelaySection instance={instance} ghost={ghost}>
          <Row label={t("networkIdentity")}>
            <Hint label={t("resetIdentityHint")}>
              <Button
                variant="ghost"
                size="sm"
                className={cn(ghost, "text-muted-foreground hover:text-destructive")}
                onClick={() => setConfirmReset(true)}
              >
                {t("resetShort")}
              </Button>
            </Hint>
          </Row>
        </RelaySection>

        <Dialog open={confirmReset} onOpenChange={setConfirmReset}>
          <DialogContent>
            <DialogHeader>
              <DialogTitle>{t("resetIdentityTitle")}</DialogTitle>
              <DialogDescription>{t("resetIdentityBody")}</DialogDescription>
            </DialogHeader>
            <DialogFooter>
              <Button variant="secondary" onClick={() => setConfirmReset(false)}>
                {t("cancel")}
              </Button>
              <Button variant="destructive" onClick={resetIdentity}>
                {t("resetShort")}
              </Button>
            </DialogFooter>
          </DialogContent>
        </Dialog>

        <section className="space-y-2">
          <SectionLabel>{t("help")}</SectionLabel>
          <Group>
            <button
              type="button"
              onClick={() => openUrl("https://reamesh.com/docs")}
              className={cn("text-left transition-colors hover:bg-white/[0.03]", focusRing)}
            >
              <Row label={t("documentation")}>
                <ExternalLink className="size-3.5 text-muted-foreground" aria-hidden="true" />
              </Row>
            </button>
            <Divider inset={false} />
            <button
              type="button"
              onClick={copyDiagnostics}
              className={cn("text-left transition-colors hover:bg-white/[0.03]", focusRing)}
            >
              <Row label={t("copyDiagnostics")}>
                <SwapIcon value={copied ? "check" : "copy"} from={copied ? 0.85 : 0.25} className="size-3.5">
                  {copied ? (
                    <DrawnCheck className="size-3.5 text-found" strokeWidth={2.5} />
                  ) : (
                    <Copy className="size-3.5 text-muted-foreground" aria-hidden="true" />
                  )}
                </SwapIcon>
                <span className="sr-only" aria-live="polite">
                  {copied ? t("diagnosticsCopied") : ""}
                </span>
              </Row>
            </button>
            <Divider inset={false} />
            <button
              type="button"
              onClick={() => {
                finishStarAsk();
                openUrl(REPO_URL);
              }}
              className={cn("text-left transition-colors hover:bg-white/[0.03]", focusRing)}
            >
              <Row label={t("starOnGitHub")}>
                <Star className="size-3.5 text-muted-foreground" aria-hidden="true" />
              </Row>
            </button>
            <Divider inset={false} />
            <button
              type="button"
              onClick={leaveFor(onOpenCredits)}
              className={cn("text-left transition-colors hover:bg-white/[0.03]", focusRing)}
            >
              <Row label={t("credits")}>
                <ChevronRight className="size-3.5 text-muted-foreground" aria-hidden="true" />
              </Row>
            </button>
          </Group>
        </section>

        {/* macOS has its own About window (ReaMesh → About ReaMesh). */}
        {!isMac && (
          <section className="space-y-2">
            <SectionLabel>{t("aboutTitle")}</SectionLabel>
            <Group>
              <Row label={t("aboutVersion")}>
                <span className="shrink-0 text-[12px] text-muted-foreground tabular-nums">
                  {version}
                  {build?.commit &&
                    (build.release ? (
                      // A release build's commit is on GitHub; a dev build's may
                      // exist only locally, so it stays plain text there.
                      <>
                        {" ("}
                        <button
                          type="button"
                          onClick={() => openUrl(`${SOURCE_URL}/commit/${build.commit}`)}
                          className={cn("rounded-sm text-primary hover:underline", focusRing)}
                        >
                          {build.commit}
                        </button>
                        {")"}
                      </>
                    ) : (
                      ` (${build.commit})`
                    ))}
                </span>
              </Row>
              <Divider inset={false} />
              {/* One fact per side: the kind of build names the row, its date
                  is the value. */}
              <Row label={build ? t(build.release ? "releaseBuild" : "devBuild") : t("aboutBuild")}>
                <span className="shrink-0 text-[12px] text-muted-foreground tabular-nums">
                  {buildDate}
                </span>
              </Row>
              <Divider inset={false} />
              <Row label={t("aboutProtocol")}>
                <span className="shrink-0 text-[12px] text-muted-foreground tabular-nums">{PROTO}</span>
              </Row>
              <Divider inset={false} />
              <button
                type="button"
                onClick={() => openUrl(SOURCE_URL)}
                className={cn("text-left transition-colors hover:bg-white/[0.03]", focusRing)}
              >
                <Row label={t("sourceCode")}>
                  <ExternalLink className="size-3.5 text-muted-foreground" aria-hidden="true" />
                </Row>
              </button>
            </Group>
            <div className="space-y-1 px-1 text-[11px] leading-snug text-muted-foreground">
              <p>{t("aboutTagline")}</p>
              <p>{t("cockosNotice")}</p>
              <p>© 2026 tiszu</p>
              <p>GPL-3.0</p>
            </div>
          </section>
        )}

      </div>
    </div>
  );
}
