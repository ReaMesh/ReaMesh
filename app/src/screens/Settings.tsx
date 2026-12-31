import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { Check, ChevronRight, ChevronsUpDown, Copy, ExternalLink, Plus, Star } from "lucide-react";
import { AnimatePresence, motion } from "motion/react";
import { invoke } from "@tauri-apps/api/core";
import { open } from "@tauri-apps/plugin-dialog";
import { openUrl } from "@tauri-apps/plugin-opener";
import { opens, type SubScreen } from "@/lib/focus";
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
import { Menu, MenuContent, MenuItem, MenuTrigger } from "@/components/ui/menu";
import { Switch } from "@/components/ui/switch";
import { BackHeader } from "@/components/BackHeader";
import { FadeScroll } from "@/components/FadeScroll";
import { Divider, Group, SectionLabel } from "@/components/Group";
import { PathField } from "@/components/PathField";
import { ProfileFields } from "@/components/ProfileEditor";
import { DrawnCheck, SwapIcon } from "@/components/Swap";
import { TailscaleSteps } from "@/components/TailscaleSteps";
import { Hint } from "@/components/Hint";
import { setChatSave, useChatSave } from "@/lib/chatSave";
import { inkFor } from "@/lib/colors";
import { buildDiagnostics } from "@/lib/diagnostics";
import { LANGUAGES, getLangPref, resolveLang, setLangPref, t, useLang, type LangPref, type MsgKey } from "@/lib/i18n";
import {
  getReaperPath,
  installError,
  installExtension,
  refreshStatus,
  removeExtension,
  setReaperPath,
  useExtensionStale,
  useReaperStatus,
} from "@/lib/install";
import { useActiveInstance, useConnections } from "@/lib/connection";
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
  type UpdateState,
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
import { useProfile } from "@/lib/profile";
import { opensReaper, setOpensReaper, showReaper, useReaper } from "@/lib/reaper";
import { SETTINGS_TABS, useSettingsTab, type SettingsTab } from "@/lib/settingsTab";
import { setStepsOpen, useStepsOpen, useTailscale } from "@/lib/tailscale";
import { radioKeys, radioTab } from "@/lib/radioKeys";
import { cn, focusRing, focusRingInset } from "@/lib/utils";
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
import { initials, type Instance, type RelayList, type RelayTest } from "@/lib/types";
import { OverlayPicture } from "@/settings/OverlayPicture";
import { ReaperHead, reaperCase, reaperTitle, type ReaperCase } from "@/settings/ReaperHead";
import { SettingsTabs, tabId, type Attention } from "@/settings/SettingsTabs";

const SOURCE_URL = REPO_URL;

// The chosen option's surface slides across, on the same spring as the join
// mode picker in the join question.
const PILL = { type: "spring", stiffness: 400, damping: 38 } as const;

/** What this binary was built from (backend `build_info`). */
type BuildInfo = { commit: string; buildTime: number; release: boolean };

type OverlayToggle = {
  key: keyof OverlaySettings;
  label: () => string;
  sub?: () => string;
  /** Means something only while the overlay is shown, and greys out without it. */
  hud?: true;
};
const OVERLAY_TOGGLES: OverlayToggle[] = [
  { key: "hud", label: () => t("olShow") },
  { key: "roster", label: () => t("olRoster"), hud: true },
  { key: "rememberPos", label: () => t("olRememberPos"), hud: true },
];
// Marks and pointers are drawn inside REAPER, with or without the overlay.
const PROJECT_TOGGLES: OverlayToggle[] = [
  { key: "tint", label: () => t("olItemTint") },
  { key: "cursors", label: () => t("olCursors") },
  { key: "shareCursor", label: () => t("olShareCursor") },
  { key: "notes", label: () => t("olNotes") },
];
// The Session screen names tracks as well.
const NAME_TOGGLES: OverlayToggle[] = [
  { key: "trackNumbersOnly", label: () => t("olTrackNumbersOnly"), sub: () => t("olTrackNumbersSub") },
];

/** The small button at the end of a row. */
const COMPACT = "h-7 shrink-0 px-2.5 text-[12px]";

/** A settings row: label (and optional status line) left, one control right. */
function Row({
  label,
  sub,
  large,
  children,
}: {
  label: React.ReactNode;
  sub?: React.ReactNode;
  large?: boolean;
  children?: React.ReactNode;
}) {
  return (
    <div className={cn("flex items-center gap-3 px-3 py-2", large ? "min-h-13" : "min-h-11")}>
      <div className="min-w-0 flex-1">
        <p className="truncate text-[13px]">{label}</p>
        {sub && <p className="text-pretty text-[12px] leading-snug text-muted-foreground">{sub}</p>}
      </div>
      {children}
    </div>
  );
}

/** A row that is one button: it opens something. */
function ActionRow({
  screen,
  onClick,
  ...row
}: {
  label: string;
  sub?: string;
  large?: boolean;
  /** The screen it leads to, when it is one of the app's own. */
  screen?: SubScreen;
  onClick: () => void;
  children?: React.ReactNode;
}) {
  return (
    <button
      type="button"
      onClick={onClick}
      {...(screen && opens(screen))}
      className={cn("text-left transition-colors hover:bg-white/[0.03]", focusRingInset)}
    >
      <Row {...row} />
    </button>
  );
}

/** What a section is about, under its label. */
function Intro({ children }: { children: React.ReactNode }) {
  return <p className="px-1 pt-0.5 text-pretty text-[12px] leading-snug text-muted-foreground">{children}</p>;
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
      <Intro>{t("mediaFolderIntro")}</Intro>
      <div
        role="radiogroup"
        aria-label={t("mediaFolderTitle")}
        onKeyDown={radioKeys}
        className="mt-2 flex gap-1 rounded-xl bg-card p-1"
      >
        {modes.map((o) => (
          <button
            key={o.value}
            type="button"
            role="radio"
            aria-checked={media.mode === o.value}
            tabIndex={radioTab(media.mode === o.value)}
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

/** Why a relay turns this install away, "" when it doesn't as far as anyone
 *  knows: the last test, the hosting run, its session list or its details. */
function relayRefusal(peer: string, instance: Instance | null, result: RelayTest | undefined): string {
  if (result && result.outcome !== "testing") {
    // Out of reach is no answer.
    return ["ok", "unreachable", "timeout"].includes(result.outcome) ? "" : relayOutcomeText(result.outcome);
  }
  const relay = instance?.relay;
  const refused = [relay?.status.find((s) => s.peer === peer), relay?.lists[peer]].find(
    (s) => s?.state === "refused",
  );
  if (refused) return relayOutcomeText(refused.reason);
  const reason = relay?.info[peer]?.reason;
  return reason ? relayOutcomeText(reason) : "";
}

/** Tests of the relays, and what they say about themselves, for as long as
 *  Settings is open. A test answers on the `relay` message, so it is matched to
 *  its relay by request id. */
function useRelayTests(instance: Instance | null) {
  const relays = useRelays();
  const [pending, setPending] = useState<Record<string, string>>({});
  const [results, setResults] = useState<Record<string, RelayTest>>({});
  const test = instance?.relay?.test ?? null;
  // How the relays stand (at most once a minute out there).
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
  // A hosting run reports these by itself, on the connection it already has.
  useRelayWatch("settings", instance?.state?.mode !== "hosting", instance?.port ?? null, send);
  const run = (r: RelayCode) => {
    const id = `${r.peer.slice(-8)}-${Date.now()}`;
    setPending((p) => ({ ...p, [r.peer]: id }));
    setResults((x) => ({ ...x, [r.peer]: { id, peer: r.peer, outcome: "testing" } }));
    send({ cmd: "relay_test", code: r.code, id }, instance?.port);
  };
  return { pending, results, run };
}

/** The way without a relay, with its steps folded in. */
function TailscaleRow() {
  const on = useTailscale();
  const open = useStepsOpen();
  return (
    <div className="flex flex-col">
      <button
        type="button"
        aria-expanded={open}
        onClick={() => setStepsOpen(!open)}
        className={cn("group text-left transition-colors", !open && "hover:bg-white/[0.03]", focusRingInset)}
      >
        <Row label={t("withTailscale")} sub={t("withTailscaleSub")}>
          <ChevronRight
            className={cn(
              "size-3.5 text-muted-foreground transition-[transform,color]",
              open && "rotate-90 group-hover:text-foreground",
            )}
            aria-hidden="true"
          />
        </Row>
      </button>
      <AnimatePresence initial={false}>
        {open && (
          <motion.div
            key="steps"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={PILL}
            className="overflow-hidden"
          >
            <TailscaleSteps on={on} className="pb-1.5" />
          </motion.div>
        )}
      </AnimatePresence>
    </div>
  );
}

// How others reach this install from outside its network: over Tailscale, or
// through the relays it hosts with.
function InternetSection({
  instance,
  tests,
}: {
  instance: Instance | null;
  tests: ReturnType<typeof useRelayTests>;
}) {
  const relays = useRelays();
  const [adding, setAdding] = useState(false);
  const [draft, setDraft] = useState("");
  const [error, setError] = useState("");
  const appVersion = useAppVersion();
  // A hosting run keeps the relays it started with.
  const hosting = instance?.state?.mode === "hosting";
  const changed = () => {
    if (hosting) toast(t("relayNextHost"));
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
      if (instance) tests.run(parsed);
    }
  };
  const remove = (peer: string) =>
    removeRelay(peer).then(changed, (e) => toast.error(String(e)));

  return (
    <section className="space-y-2">
      <div>
        <SectionLabel>{t("relaySettings")}</SectionLabel>
        <Intro>{t("relaySettingsSub")}</Intro>
      </div>
      <Group>
        <TailscaleRow />
        <Divider inset={false} />
        {relays.map((r, i) => {
          const result = tests.results[r.peer];
          const refusal = relayRefusal(r.peer, instance, result);
          // Neutral when it works; only a failure is worth a colour.
          const failed =
            !!refusal || (!!result && result.outcome !== "testing" && result.outcome !== "ok");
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
          const line =
            refusal ||
            (result
              ? relayOutcomeText(result.outcome)
              : (relayListText(r.peer, instance?.relay?.lists[r.peer]) ??
                (r.label ? relayHost(r) : undefined)));
          return (
            <div key={r.peer}>
              {i > 0 && <Divider inset={false} />}
              <Row
                label={relayName(r)}
                sub={line && <span className={cn(failed && "text-amber-500")}>{line}</span>}
              >
                <Button
                  variant="ghost"
                  size="sm"
                  className={COMPACT}
                  disabled={!instance || !!tests.pending[r.peer]}
                  onClick={() => tests.run(r)}
                >
                  {t("relayTest")}
                </Button>
                <Button
                  variant="ghost"
                  size="sm"
                  className={cn(COMPACT, "text-muted-foreground hover:text-destructive")}
                  onClick={() => remove(r.peer)}
                >
                  {t("removeShort")}
                </Button>
              </Row>
              {/* Below the row: these lines need its full width. */}
              {(facts.length > 0 || noticeApplies(about?.notice) || notes.length > 0 || contact) && (
                <div className="-mt-1 space-y-0.5 px-3 pb-2 text-pretty text-[12px] leading-snug text-muted-foreground">
                  {facts.length > 0 && (
                    // Side by side, each its own fact.
                    <p className="flex flex-wrap gap-x-3 tabular-nums">
                      {facts.map((f) => (
                        <span key={f}>{f}</span>
                      ))}
                    </p>
                  )}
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
              <Row label={t("relayAdd")} sub={relays.length === 0 && t("relayAddSub")}>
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
                        onKeyDown={(e) => {
                          if (e.key !== "Escape") return;
                          e.preventDefault();
                          cancel();
                        }}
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
                    {relays.length === 0 && (
                      <button
                        type="button"
                        onClick={() => openUrl("https://reamesh.com/docs/relay")}
                        className={cn(
                          "flex items-center gap-1.5 rounded-sm px-0.5 text-[12px] text-muted-foreground transition-colors hover:text-foreground",
                          focusRing,
                        )}
                      >
                        {t("relaySetUp")}
                        <ExternalLink className="size-3" aria-hidden="true" />
                      </button>
                    )}
                  </form>
                </motion.div>
              )}
            </AnimatePresence>
          </div>
        )}
      </Group>
    </section>
  );
}

/* ---------- the topics ---------- */

/** You, as in the setup's first step: the only personal thing in here. */
function ProfileHead() {
  const profile = useProfile();
  return (
    <section aria-label={t("profile")} className="flex flex-col items-center gap-4 pt-1 pb-1">
      <div
        aria-hidden="true"
        className="grid size-15 place-items-center rounded-full text-[21px] font-semibold transition-colors duration-300 ease-out"
        style={{ backgroundColor: profile.color, color: inkFor(profile.color) }}
      >
        {initials(profile.name)}
      </div>
      <div className="flex w-full max-w-[300px]">
        <ProfileFields large />
      </div>
    </section>
  );
}

function LanguageRow() {
  const pref = getLangPref();
  const options: { value: LangPref; label: string }[] = [
    { value: "system", label: t("languageSystem") },
    ...LANGUAGES.map((l) => ({ value: l.code, label: l.name })),
  ];
  const label = options.find((o) => o.value === pref)?.label;
  return (
    <Row label={t("language")}>
      <Menu>
        <MenuTrigger asChild>
          <Button
            variant="secondary"
            size="sm"
            aria-label={`${t("language")}: ${label}`}
            className={cn(COMPACT, "gap-1.5")}
          >
            {label}
            <ChevronsUpDown className="size-3 text-muted-foreground" aria-hidden="true" />
          </Button>
        </MenuTrigger>
        <MenuContent className="min-w-36">
          {options.map((o) => (
            <MenuItem
              key={o.value}
              role="menuitemradio"
              aria-checked={o.value === pref}
              onSelect={() => setLangPref(o.value)}
            >
              <span className="flex-1">{o.label}</span>
              {o.value === pref && <Check aria-hidden="true" />}
            </MenuItem>
          ))}
        </MenuContent>
      </Menu>
    </Row>
  );
}

function updateLine(update: UpdateState): string {
  switch (update.phase) {
    case "checking":
      return t("updateChecking");
    case "downloading":
      return t("updateDownloading", { version: update.version });
    case "ready":
      return t(update.can_restart ? "updateReady" : "updateReadyAfterSession", { version: update.version });
    case "failed":
      return t("updateCheckFailed");
    case "current":
      return t("upToDate");
    default:
      return "";
  }
}

function UpdatesSection() {
  const update = useUpdate();
  const auto = useUpdateAuto() ?? true;
  const channel = useUpdateChannel();
  const version = useAppVersion();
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
  const line = updateLine(update);
  return (
    <section className="space-y-2">
      <SectionLabel>{t("updates")}</SectionLabel>
      <Group>
        <Row
          // The channel is the switch two rows down; said once, there.
          label={version ? `ReaMesh ${version}` : "ReaMesh"}
          sub={line && <span className={cn(update.phase === "failed" && "text-amber-500")}>{line}</span>}
        >
          {update.phase === "ready" ? (
            update.can_restart && (
              <Button size="sm" className={COMPACT} disabled={restarting} onClick={restartNow}>
                {t("restartNow")}
              </Button>
            )
          ) : (
            <Button
              size="sm"
              variant="secondary"
              className={COMPACT}
              disabled={update.phase === "checking" || update.phase === "downloading"}
              onClick={checkForUpdate}
            >
              {t("checkUpdates")}
            </Button>
          )}
        </Row>
        <Divider inset={false} />
        <Row label={t("autoCheckUpdates")}>
          <Switch checked={auto} onChange={setUpdateAuto} label={t("autoCheckUpdates")} />
        </Row>
        <Divider inset={false} />
        {/* Beta gets every release, Stable only the tested ones. Stable
            stays visible but greyed out until its first release. */}
        <Row label={t("updateChannel")} sub={t("updateChannelSub")}>
          <div
            role="radiogroup"
            aria-label={t("updateChannel")}
            onKeyDown={radioKeys}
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
                  tabIndex={radioTab(channel.channel === c)}
                  disabled={off}
                  onClick={() => setUpdateChannel(c)}
                  className={cn(
                    "relative h-6 rounded-md px-2.5 text-[12px] font-medium transition-colors",
                    channel.channel === c ? "text-foreground" : "text-muted-foreground hover:text-foreground",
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
  );
}

function ReaperTopic({
  now,
  instance,
  launch,
  onOpenJoined,
}: {
  now: ReaperCase | undefined;
  instance: Instance | null;
  launch: () => void;
  onOpenJoined: () => void;
}) {
  const status = useReaperStatus();
  const version = useAppVersion();
  const [busy, setBusy] = useState(false);
  const [openAtStart, setOpenAtStart] = useState(opensReaper);
  const chatSave = useChatSave();
  // The switch is for every REAPER, not only the one on screen.
  const chatSaved = useConnections().instances.some((i) => i.chat?.host && i.chat.saved);
  const [joinedBytes, setJoinedBytes] = useState<number | null>(null);
  useEffect(() => {
    listJoinedProjects().then(
      (l) => setJoinedBytes(l.reduce((n, p) => n + p.bytes, 0)),
      () => {},
    );
  }, []);

  const setFolder = async (dir: string | null) => {
    try {
      await setReaperPath(dir);
    } catch (e) {
      toast.error(installError(e));
      return;
    }
    await refreshStatus();
  };
  const pickFolder = async () => {
    const dir = await open({ directory: true, title: t("locateReaperFolder") });
    if (typeof dir === "string") await setFolder(dir);
  };

  const install = async () => {
    setBusy(true);
    try {
      await installExtension();
      await refreshStatus();
      toast.success(t(instance ? "extInstalledToast" : "extInstalledIdleToast"));
    } catch (e) {
      toast.error(installError(e));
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
      toast.error(installError(e));
    } finally {
      setBusy(false);
    }
  };

  const reaper = instance?.state?.reaper;
  const tooOld = instance?.state?.unsupported;
  const lines: Partial<Record<ReaperCase, string>> = {
    notFound: t("reaperNotFoundSettings"),
    folder: t("notReaperDirWarning"),
    missing: t("extMissingBody"),
    outdated: t("extOutdatedBody"),
    tooOld: !tooOld
      ? ""
      : tooOld.version
        ? t("reaperOutdatedBody", { min: tooOld.min, version: tooOld.version })
        : t("reaperOutdatedBodyUnknown", { min: tooOld.min }),
    restart: t("restartReaperBody"),
    connected: reaper && `REAPER ${reaper}`,
    closed: t("openReaperBody"),
  };
  const download = () => openUrl("https://www.reaper.fm/download.php");
  // The one thing that helps, none while all is well.
  const actions: Partial<Record<ReaperCase, { label: string; act: () => void; web?: boolean }>> = {
    notFound: { label: t("downloadReaper"), act: download, web: true },
    folder: { label: t("chooseFolder"), act: pickFolder },
    missing: { label: t("installExtension"), act: install },
    outdated: { label: t("updateShort"), act: install },
    tooOld: { label: t("getReaperUpdate"), act: download, web: true },
    restart: { label: t("reaperBusyShow"), act: showReaper },
    closed: { label: t("openReaper"), act: launch },
    waiting: { label: t("reaperBusyShow"), act: showReaper },
  };
  const action = now && actions[now];
  const installing = busy && (now === "missing" || now === "outdated");
  const current = !!status?.installed && status.upToDate;

  return (
    <>
      <ReaperHead
        now={now}
        line={now && lines[now]}
        action={
          action && (
            <Button size="sm" className="px-4 text-[13px]" disabled={busy} onClick={action.act}>
              {installing ? t("installing") : action.label}
              {action.web && <ExternalLink className="size-3.5" aria-hidden="true" />}
            </Button>
          )
        }
      />

      <section className="space-y-2">
        <SectionLabel
          aside={
            getReaperPath() && (
              <button
                type="button"
                onClick={() => setFolder(null)}
                className={cn("rounded-sm transition-colors hover:text-foreground", focusRing)}
              >
                {t("useDefault")}
              </button>
            )
          }
        >
          {t("reaperFolder")}
        </SectionLabel>
        <PathField
          path={status?.resourcePath ?? (status === null ? t("notFoundBadge") : "")}
          action={
            <Button variant="ghost" size="sm" className={COMPACT} onClick={pickFolder}>
              {t("change")}
            </Button>
          }
        />
      </section>

      <Group>
        {/* Not twice what the head says and offers, and nothing for a folder that
            isn't there. */}
        {status?.reaperFound && now !== "missing" && (
          <>
            <Row
              label={t("reaperExtension")}
              sub={
                !status.installed
                  ? t("notInstalled")
                  : !status.upToDate
                    ? t("updateAvailable")
                    : t("versionLabel", { version: status.preinstalled ?? version })
              }
            >
              {!current && now !== "outdated" && (
                <Button variant="secondary" size="sm" className={COMPACT} disabled={busy} onClick={install}>
                  {busy ? t("installing") : t(status.installed ? "updateShort" : "installShort")}
                </Button>
              )}
              {/* Offer explicit removal because uninstalling the app leaves the
                  extension in REAPER's UserPlugins folder. */}
              {status.installed && (
                <Button
                  variant="ghost"
                  size="sm"
                  className={cn(COMPACT, "text-muted-foreground hover:text-destructive")}
                  disabled={busy}
                  onClick={remove}
                >
                  {t("removeShort")}
                </Button>
              )}
            </Row>
            <Divider inset={false} />
          </>
        )}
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
        <ActionRow label={t("joinedProjects")} screen="joined" onClick={onOpenJoined}>
          {!!joinedBytes && (
            <span className="shrink-0 text-[12px] text-muted-foreground tabular-nums">
              {formatBytes(joinedBytes)}
            </span>
          )}
          <ChevronRight className="size-3.5 text-muted-foreground" aria-hidden="true" />
        </ActionRow>
      </Group>

      <MediaFolderSection />

      <Group>
        <Row
          label={t("chatSaveSetting")}
          sub={t(chatSave && chatSaved ? "chatSaveOffSub" : "chatSaveSub")}
        >
          <Switch checked={chatSave} onChange={setChatSave} label={t("chatSaveSetting")} />
        </Row>
      </Group>
    </>
  );
}

function OverlayToggles({ rows }: { rows: OverlayToggle[] }) {
  const overlay = useOverlaySettings();
  return (
    <Group>
      {rows.map((row, i) => {
        const off = row.hud && !overlay.hud;
        return (
          <div key={row.key}>
            {i > 0 && <Divider inset={false} />}
            <div className={cn("transition-opacity", off && "opacity-40")}>
              <Row label={row.label()} sub={row.sub?.()}>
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
  );
}

function DisplayTopic() {
  return (
    <>
      <section className="space-y-2">
        <SectionLabel>{t("overlaySettingsTitle")}</SectionLabel>
        <OverlayToggles rows={OVERLAY_TOGGLES} />
      </section>
      <section className="space-y-2">
        <SectionLabel>{t("olInProject")}</SectionLabel>
        <OverlayToggles rows={PROJECT_TOGGLES} />
      </section>
      <OverlayToggles rows={NAME_TOGGLES} />
    </>
  );
}

function NearbySection() {
  const nearby = useNearby();
  if (!nearby.supported) return null;
  const blocked = nearby.enabled === true && nearbyBlocked(nearby);
  return (
    <section className="space-y-2">
      <SectionLabel>{t("nearbySettings")}</SectionLabel>
      <Group>
        <Row
          label={t("nearbySettingsLabel")}
          sub={blocked ? <span className="text-amber-500">{t("nearbyBlocked")}</span> : t("nearbySettingsSub")}
        >
          <Switch checked={nearby.enabled === true} onChange={setNearby} label={t("nearbySettingsLabel")} />
        </Row>
        {/* Once denied, only System Settings can allow it again. */}
        {isMac && nearby.enabled === true && nearby.auth === "denied" && (
          <>
            <Divider inset={false} />
            <ActionRow
              label={t("openSystemSettings")}
              onClick={() => invoke("open_bluetooth_settings").catch(() => {})}
            >
              <ExternalLink className="size-3.5 text-muted-foreground" aria-hidden="true" />
            </ActionRow>
          </>
        )}
      </Group>
    </section>
  );
}

function IdentitySection() {
  const [confirm, setConfirm] = useState(false);
  const reset = async () => {
    setConfirm(false);
    try {
      const had = await invoke<boolean>("reset_network_identity");
      toast.success(had ? t("identityWasReset") : t("noIdentityYet"));
    } catch (e) {
      toast.error(String(e));
    }
  };
  return (
    <Group>
      <Row label={t("networkIdentity")} sub={t("networkIdentitySub")}>
        <Button
          variant="ghost"
          size="sm"
          className={cn(COMPACT, "text-muted-foreground hover:text-destructive")}
          onClick={() => setConfirm(true)}
        >
          {t("resetShort")}
        </Button>
      </Row>
      <Dialog open={confirm} onOpenChange={setConfirm}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>{t("resetIdentityTitle")}</DialogTitle>
            <DialogDescription>{t("resetIdentityBody")}</DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="secondary" onClick={() => setConfirm(false)}>
              {t("cancel")}
            </Button>
            <Button variant="destructive" onClick={reset}>
              {t("resetShort")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </Group>
  );
}

function HelpTopic({ onOpenCredits, onOpenNews }: { onOpenCredits: () => void; onOpenNews: () => void }) {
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
  return (
    <>
      <Group>
        <ActionRow large label={t("documentation")} onClick={() => openUrl("https://reamesh.com/docs")}>
          <ExternalLink className="size-4 text-muted-foreground" aria-hidden="true" />
        </ActionRow>
        <Divider inset={false} />
        <ActionRow large label={t("whatsNewTitle")} screen="news" onClick={onOpenNews}>
          <ChevronRight className="size-4 text-muted-foreground" aria-hidden="true" />
        </ActionRow>
        <Divider inset={false} />
        <ActionRow large label={t("copyDiagnostics")} sub={t("diagnosticsSub")} onClick={copyDiagnostics}>
          <SwapIcon value={copied ? "check" : "copy"} from={copied ? 0.85 : 0.25} className="size-4">
            {copied ? (
              <DrawnCheck className="size-4 text-found" strokeWidth={2.5} />
            ) : (
              <Copy className="size-4 text-muted-foreground" aria-hidden="true" />
            )}
          </SwapIcon>
          <span className="sr-only" aria-live="polite">
            {copied ? t("diagnosticsCopied") : ""}
          </span>
        </ActionRow>
        <Divider inset={false} />
        <ActionRow
          large
          label={t("starOnGitHub")}
          onClick={() => {
            finishStarAsk();
            openUrl(REPO_URL);
          }}
        >
          <Star className="size-4 text-muted-foreground" aria-hidden="true" />
        </ActionRow>
        <Divider inset={false} />
        <ActionRow large label={t("credits")} screen="credits" onClick={onOpenCredits}>
          <ChevronRight className="size-4 text-muted-foreground" aria-hidden="true" />
        </ActionRow>
      </Group>
      {/* macOS has its own About window (ReaMesh → About ReaMesh). */}
      {!isMac && <AboutSection />}
    </>
  );
}

function AboutSection() {
  const version = useAppVersion();
  const [build, setBuild] = useState<BuildInfo | null>(null);
  useEffect(() => {
    invoke<BuildInfo>("build_info").then(setBuild, () => {});
  }, []);
  const buildDate =
    build && build.buildTime > 0
      ? new Date(build.buildTime * 1000).toLocaleString(resolveLang(), {
          dateStyle: "medium",
          timeStyle: "short",
        })
      : "";
  return (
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
          <span className="shrink-0 text-[12px] text-muted-foreground tabular-nums">{buildDate}</span>
        </Row>
        <Divider inset={false} />
        <Row label={t("aboutProtocol")}>
          <span className="shrink-0 text-[12px] text-muted-foreground tabular-nums">{PROTO}</span>
        </Row>
        <Divider inset={false} />
        <ActionRow label={t("sourceCode")} onClick={() => openUrl(SOURCE_URL)}>
          <ExternalLink className="size-3.5 text-muted-foreground" aria-hidden="true" />
        </ActionRow>
      </Group>
      <div className="space-y-1 px-1 text-[11px] leading-snug text-muted-foreground">
        <p>{t("aboutTagline")}</p>
        <p>{t("cockosNotice")}</p>
        <p>© 2026 tiszu</p>
        <p>GPL-3.0</p>
      </div>
    </section>
  );
}

/* ---------- the screen ---------- */

const PANEL = "settings-panel";

/** The states of REAPER that need nobody's attention. */
const REAPER_FINE: ReaperCase[] = ["connected", "closed", "waiting"];

/** A REAPER that runs usually answers within this time after Settings opens. */
const ANSWER_MS = 1200;

// Where Settings stood when it opened a sub-screen: Back returns there.
let returnTo: { tab: SettingsTab; top: number } | null = null;

// App settings, one topic at a time. On Windows a full-screen screen of the
// main window, reached from the title-bar gear or Ctrl+, (with `onBack`); on
// macOS the content of the Settings window, from Cmd+, (without: the window's
// own title bar names it). What a topic's dot reports is watched here, so it
// shows whichever topic is open.
export function Settings({
  onBack,
  onOpenCredits,
  onOpenJoined,
  onOpenNews,
}: {
  onBack?: () => void;
  onOpenCredits: () => void;
  onOpenJoined: () => void;
  onOpenNews: () => void;
}) {
  useLang(); // re-render when the language changes
  const tab = useSettingsTab();
  const instance = useActiveInstance();
  const status = useReaperStatus();
  const version = useAppVersion();
  const update = useUpdate();
  const nearby = useNearby();
  const relays = useRelays();
  const tests = useRelayTests(instance);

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
  const { need, launch } = useReaper(!!status?.installed && !instance?.state);
  const found = reaperCase(status, instance, loadedOld, need);
  // Just opened, a running REAPER hasn't had the time to answer yet.
  const [early, setEarly] = useState(true);
  useEffect(() => {
    const id = setTimeout(() => setEarly(false), ANSWER_MS);
    return () => clearTimeout(id);
  }, []);
  const now = early && found === "waiting" ? undefined : found;

  const refused = relays
    .map((r) => ({ name: relayName(r), why: relayRefusal(r.peer, instance, tests.results[r.peer]) }))
    .find((r) => r.why);
  const attention: Partial<Record<SettingsTab, Attention>> = {
    general:
      update.phase === "ready" ? { why: t("updateReady", { version: update.version }), warn: false } : undefined,
    reaper: now && !REAPER_FINE.includes(now) ? { why: reaperTitle(now), warn: true } : undefined,
    network:
      nearby.enabled === true && nearbyBlocked(nearby)
        ? { why: t("nearbyBlocked"), warn: true }
        : refused
          ? { why: `${refused.name}: ${refused.why}`, warn: true }
          : undefined,
  };

  const scroller = useRef<HTMLDivElement>(null);
  useLayoutEffect(() => {
    // Rows fill in as their status arrives: hold the spot until they have.
    const el = scroller.current;
    const top = returnTo?.tab === tab ? returnTo.top : 0;
    const stay = () => {
      if (el && top) el.scrollTop = top;
    };
    stay();
    const filling = new ResizeObserver(stay);
    if (el?.firstElementChild) filling.observe(el.firstElementChild);
    const settled = setTimeout(() => {
      returnTo = null;
      filling.disconnect();
    }, 500);
    return () => {
      clearTimeout(settled);
      filling.disconnect();
    };
    // Only on the way back: a topic chosen later starts at its top.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);
  const leaveFor = (next: () => void) => () => {
    returnTo = { tab, top: scroller.current?.scrollTop ?? 0 };
    next();
  };

  // The page follows the selection: it comes in from the side that was chosen.
  const shown = useRef({ tab, from: 0 });
  if (shown.current.tab !== tab) {
    const from = SETTINGS_TABS.indexOf(tab) < SETTINGS_TABS.indexOf(shown.current.tab) ? -8 : 8;
    shown.current = { tab, from };
  }

  return (
    <div className="flex min-h-0 flex-1 flex-col overflow-hidden">
      {onBack && (
        <div className="shrink-0 px-4 pt-1 pb-1">
          <BackHeader screen="settings" title={t("settings")} onBack={onBack} />
        </div>
      )}
      <SettingsTabs tab={tab} attention={attention} panelId={PANEL} />
      <motion.div
        key={tab}
        id={PANEL}
        role="tabpanel"
        aria-labelledby={tabId(tab)}
        className="flex min-h-0 flex-1 flex-col"
        initial={shown.current.from ? { opacity: 0, x: shown.current.from } : false}
        animate={{ opacity: 1, x: 0 }}
        transition={{ duration: 0.18, ease: [0.16, 1, 0.3, 1] }}
      >
        {tab === "display" && (
          // Above the scroller, so what a switch changes stays in sight; the
          // wheel still moves the switches from here.
          <div onWheel={(e) => scroller.current?.scrollBy({ top: e.deltaY })}>
            <OverlayPicture className="h-[clamp(132px,32vh,204px)]" />
          </div>
        )}
        <FadeScroll ref={scroller} className="gap-[18px] pt-3 pb-5">
          {tab === "general" && (
            <>
              <ProfileHead />
              <Group>
                <LanguageRow />
              </Group>
              <UpdatesSection />
            </>
          )}
          {tab === "reaper" && (
            <ReaperTopic now={now} instance={instance} launch={launch} onOpenJoined={leaveFor(onOpenJoined)} />
          )}
          {tab === "display" && <DisplayTopic />}
          {tab === "network" && (
            <>
              <InternetSection instance={instance} tests={tests} />
              <NearbySection />
              <IdentitySection />
            </>
          )}
          {tab === "help" && (
            <HelpTopic onOpenCredits={leaveFor(onOpenCredits)} onOpenNews={leaveFor(onOpenNews)} />
          )}
        </FadeScroll>
      </motion.div>
    </div>
  );
}
