import { useEffect, useId, useLayoutEffect, useRef, useState } from "react";
import { Check, ChevronRight, ChevronsUpDown, Copy, ExternalLink, Plus, Star } from "lucide-react";
import { AnimatePresence, motion, useTransform } from "motion/react";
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
import { ArcRing } from "@/components/ArcRing";
import { BackHeader } from "@/components/BackHeader";
import { FadeScroll } from "@/components/FadeScroll";
import { FirewallBlocked } from "@/components/FirewallNotice";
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
import { useKeepFocus } from "@/lib/keepFocus";
import {
  getReaperPath,
  installError,
  installExtension,
  refreshStatus,
  removeExtension,
  setReaperPath,
  tooOldReaper,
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
  updateBroke,
  updateFailedKey,
  useUpdateChannel,
  useAppVersion,
  useInSession,
  useUpdate,
  useUpdateAuto,
  type UpdateState,
} from "@/lib/updater";
import {
  type OverlaySettings,
  setOverlaySetting,
  useOverlaySettings,
} from "@/lib/overlaySettings";
import { isMac, isWindows } from "@/lib/platform";
import { MIN_REAPER, formatBytes } from "@/lib/format";
import { listJoinedProjects } from "@/screens/JoinedProjects";
import { PROTO } from "@/lib/version";
import { nearbyTrouble, setNearby, useNearby } from "@/lib/nearby";
import { useProfile } from "@/lib/profile";
import { NO_ANSWER_MS, opensReaper, setOpensReaper, showReaper, useReaper } from "@/lib/reaper";
import { reaperCase, type ReaperCase } from "@/lib/reaperCase";
import { SETTINGS_TABS, useSettingsTab, type SettingsTab } from "@/lib/settingsTab";
import { setStepsOpen, useStepsOpen, useTailscale } from "@/lib/tailscale";
import { radioKeys, radioTab } from "@/lib/radioKeys";
import { cn, focusRing, focusRingInset, hitArea } from "@/lib/utils";
import { REPO_URL, finishStarAsk } from "@/lib/starAsk";
import {
  DEFAULT_CUSTOM_FOLDER,
  DEFAULT_MEDIA_FOLDER,
  FOLDER_CHIPS,
  cleanRelativeFolder,
  expandFolderTemplate,
  leavesProject,
  setMediaFolder,
  useMediaFolder,
  type MediaFolderMode,
} from "@/lib/mediaFolder";
import { send } from "@/lib/connection";
import { MAX_RELAYS, parseRelayCode, relayHost, type RelayCode } from "@/lib/relay";
import { addRelay, relayAbout, removeRelay, restoreRelay, useRelays, type RemovedRelay } from "@/lib/relays";
import { noticeApplies, noticeLine, relayNotes, relayVersionLine } from "@/lib/relayInfo";
import { relayKeepsList, relayName, relayTrouble, useRelayWatch } from "@/lib/relayLists";
import { initials, type Instance, type RelayList, type RelayTest } from "@/lib/types";
import { OverlayPicture } from "@/settings/OverlayPicture";
import { ReaperHead, reaperTitle } from "@/settings/ReaperHead";
import { SettingsTabs, tabId, type Attention } from "@/settings/SettingsTabs";
import { useSwipe } from "@/settings/swipe";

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
        <Hint label={typeof label === "string" ? label : undefined} overflowOnly>
          <p className="truncate text-[13px]">{label}</p>
        </Hint>
        {sub && <p className="text-pretty text-[12px] leading-snug text-muted-foreground">{sub}</p>}
      </div>
      {children}
    </div>
  );
}

/** A button that is off for the moment, or says `why` it is. Unlike a disabled
 *  one it keeps the keyboard's focus and still shows its hint. */
function PausedButton({
  off,
  why,
  onClick,
  className,
  ...props
}: React.ComponentProps<typeof Button> & { off: boolean; why?: string }) {
  return (
    <Hint label={off ? why : undefined}>
      <Button
        aria-disabled={off || undefined}
        onClick={off ? undefined : onClick}
        className={cn(
          className,
          off && "opacity-50 active:scale-100",
          // Without a reason to show it doesn't react to the pointer at all.
          off && (why ? "cursor-default hover:bg-transparent dark:hover:bg-transparent" : "pointer-events-none"),
        )}
        {...props}
      />
    </Hint>
  );
}

/** What a button does, and to what: several on a page say the same on their face. */
const named = (action: string, what: string) => `${action}: ${what}`;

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
      // The card clips its corners, so the ring at its edge has to follow them.
      className={cn(
        "text-left transition-colors first:rounded-t-xl last:rounded-b-xl hover:bg-white/[0.03]",
        focusRingInset,
      )}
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
function AutoHeight({ id, children }: { id?: string; children: React.ReactNode }) {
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
      <div ref={inner} id={id} className="relative px-1 pb-1">
        {children}
      </div>
    </motion.div>
  );
}

/** Placeholder chips under the custom folder field: the label for each `$name`. */
const FOLDER_VAR_LABEL: Record<(typeof FOLDER_CHIPS)[number], MsgKey> = {
  project: "mediaVarProject",
  author: "mediaVarAuthor",
  date: "mediaVarDate",
  time: "mediaVarTime",
};

/** In the preview, a name that isn't known here: it must not read like one. */
const unknownName = (label: string) => `‹${label}›`;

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
  const lineId = useId();
  const modes: { value: MediaFolderMode; label: string }[] = [
    { value: "reaper", label: t("mediaFolderReaper") },
    { value: "beside", label: t("mediaFolderBeside") },
    { value: "custom", label: t("mediaFolderCustom") },
  ];
  const custom = media.mode === "custom";
  const folder = media.folder.trim();
  const values = {
    project: project || unknownName(t("mediaVarProject")),
    author: unknownName(t("mediaVarAuthor")),
    at: new Date(),
  };
  const outside = leavesProject(folder);
  const typed = outside ? "" : cleanRelativeFolder(expandFolderTemplate(folder, values));
  const fallback = cleanRelativeFolder(expandFolderTemplate(DEFAULT_CUSTOM_FOLDER, values));
  const invalid = custom && folder !== "" && typed === "";
  // Keyed by what the line says, not its text: the preview follows typing in
  // place instead of crossfading on every key.
  const line: { key: string; node: React.ReactNode } = invalid
    ? {
        key: outside ? "outside" : "invalid",
        node: (
          <span role="alert" className="text-amber-500">
            {t(outside ? "mediaFolderOutside" : "mediaFolderInvalid", { folder: fallback })}
          </span>
        ),
      }
    : custom
      ? { key: "preview", node: t("mediaFolderPreview", { folder: typed || fallback }) }
      : media.mode === "reaper"
        ? reaperLine(reaperDefault)
        : { key: "beside", node: t("mediaFolderBesideSub") };

  const insert = (v: (typeof FOLDER_CHIPS)[number]) => {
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
            // Room at the edges keeps the rings in here unclipped.
            className="-mx-1.5 -mb-1.5 overflow-hidden px-1.5"
          >
            <div className="flex flex-col gap-1.5 pt-2 pb-1.5">
              <Input
                ref={input}
                value={media.folder}
                aria-label={t("mediaFolderCustom")}
                aria-invalid={invalid}
                aria-describedby={lineId}
                placeholder={DEFAULT_CUSTOM_FOLDER}
                spellCheck={false}
                autoCorrect="off"
                autoCapitalize="off"
                className={cn("h-8 border-0 bg-card text-[13px]", invalid && "ring-1 ring-amber-500/70!")}
                onChange={(e) => setMediaFolder({ folder: e.target.value })}
              />
              <div className="flex flex-wrap gap-1">
                {FOLDER_CHIPS.map((v) => (
                  <Hint key={v} label={v === "author" ? t("mediaVarAuthorHint") : `$${v}`}>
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
      <AutoHeight id={lineId}>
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

/** A test is answered within ten seconds: past this REAPER has quit, or never
 *  heard of it. */
const TEST_MS = 20_000;

/** Tests of the relays, and what they say about themselves, for as long as
 *  Settings is open. A test answers on the `relay` message, so it is matched to
 *  its relay by request id. */
function useRelayTests(instance: Instance | null) {
  const relays = useRelays();
  const [pending, setPending] = useState<Record<string, string>>({});
  const [results, setResults] = useState<Record<string, RelayTest>>({});
  const [last, setLast] = useState<RelayTest>();
  const test = instance?.relay?.test ?? null;
  // How the relays stand (at most once a minute out there).
  const port = instance?.port;
  useEffect(() => {
    if (port !== undefined && relays.length > 0) send({ cmd: "relay_info" }, port);
  }, [port, relays.length]);
  const drop = (peer: string, id: string) =>
    setPending((p) => {
      if (p[peer] !== id) return p;
      const { [peer]: _, ...rest } = p;
      return rest;
    });
  useEffect(() => {
    if (!test || pending[test.peer] !== test.id || test.outcome === "testing") return;
    setResults((r) => ({ ...r, [test.peer]: test }));
    setLast(test);
    drop(test.peer, test.id);
  }, [test, pending]);
  // A hosting run reports these by itself, on the connection it already has.
  useRelayWatch("settings", instance?.state?.mode !== "hosting", instance?.port ?? null, send);
  const run = (r: RelayCode) => {
    const id = `${r.peer.slice(-8)}-${Date.now()}`;
    setPending((p) => ({ ...p, [r.peer]: id }));
    setResults(({ [r.peer]: _, ...rest }) => rest);
    setTimeout(() => drop(r.peer, id), TEST_MS);
    send({ cmd: "relay_test", code: r.code, id }, instance?.port);
  };
  /** Without a REAPER there is nobody left to answer. */
  const testing = (peer: string) => !!instance && !!pending[peer];
  return { testing, results, last, run };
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
        className={cn("group rounded-t-xl text-left transition-colors", !open && "hover:bg-white/[0.03]", focusRingInset)}
      >
        {/* Unfolded, its first step says so. */}
        <Row label={t("withTailscale")} sub={t(on && !open ? "tailscaleOn" : "withTailscaleSub")}>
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

/** How long a removed relay can be brought back. */
const UNDO_MS = 8000;
/** After a removal the next relay's button is where the last click was: a
 *  second one this soon still belongs to it. */
const DOUBLE_CLICK_MS = 600;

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
  const errorId = useId();
  const addRow = useRef<HTMLButtonElement>(null);
  const form = useRef<HTMLFormElement>(null);
  const removedAt = useRef(-Infinity);
  const appVersion = useAppVersion();
  // A hosting run keeps the relays it started with.
  const hosting = instance?.state?.mode === "hosting";
  const changed = () => {
    if (hosting) toast(t("relayNextHost"));
  };

  const cancel = () => {
    // The form is about to fold away under the keyboard.
    if (form.current?.contains(document.activeElement)) addRow.current?.focus();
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
  const failed = (e: unknown) => toast.error(installError(e));
  const restore = (gone: RemovedRelay) =>
    restoreRelay(gone).then((back) => back || toast(t("relayListFull", { max: MAX_RELAYS })), failed);
  const remove = async (r: RelayCode) => {
    if (performance.now() - removedAt.current < DOUBLE_CLICK_MS) return;
    removedAt.current = performance.now();
    const name = relayName(r);
    const gone = await removeRelay(r.peer);
    if (!gone) return;
    toast(t("relayRemoved", { name }), {
      description: hosting && t("relayNextHost"),
      duration: UNDO_MS,
      action: { label: t("undo"), onClick: () => restore(gone) },
    });
  };
  const told = relays.find((r) => r.peer === tests.last?.peer);

  return (
    <section className="space-y-2">
      <div>
        <SectionLabel>{t("relaySettings")}</SectionLabel>
        <Intro>{t("relaySettingsSub")}</Intro>
      </div>
      <span role="status" className="sr-only">
        {told && tests.last && named(relayName(told), relayOutcomeText(tests.last.outcome))}
      </span>
      <Group>
        <TailscaleRow />
        <Divider inset={false} />
        {relays.map((r, i) => {
          const result = tests.results[r.peer];
          const testing = tests.testing(r.peer);
          const trouble = relayTrouble(r.peer, instance?.relay, result);
          const about = relayAbout(instance?.relay?.info, r.peer);
          const notes = relayNotes(about);
          // What it said last is no use while it can't be used.
          const facts = trouble || about?.outdated
            ? []
            : [
                relayVersionLine(about, appVersion),
                result?.rtt ? `${result.rtt} ms` : "",
                about?.max_hosts ? t("relayHosts", { hosts: about.hosts ?? 0, max: about.max_hosts }) : "",
              ].filter(Boolean);
          // Whom to ask stays out of sight until there is something to ask.
          const contact = about?.contact && (trouble || notes.some((n) => n.warn)) && (
            <span className="inline-block">{t("relayContact", { contact: about.contact })}</span>
          );
          const line = testing
            ? t("relayTesting")
            : trouble || result
              ? relayOutcomeText(trouble || "ok")
              : (relayListText(r.peer, instance?.relay?.lists[r.peer]) ??
                (r.label ? relayHost(r) : undefined));
          const name = relayName(r);
          return (
            <div key={r.peer}>
              {i > 0 && <Divider inset={false} />}
              <Row
                label={name}
                // Neutral when it works; only a failure is worth a colour.
                sub={line && <span className={cn(trouble && !testing && "text-amber-500")}>{line}</span>}
              >
                <PausedButton
                  variant="ghost"
                  size="sm"
                  aria-label={named(t("relayTest"), name)}
                  className={COMPACT}
                  off={!instance || testing}
                  why={instance ? undefined : t("relayNeedsReaper")}
                  onClick={() => tests.run(r)}
                >
                  {t("relayTest")}
                </PausedButton>
                <Button
                  variant="ghost"
                  size="sm"
                  aria-label={named(t("removeShort"), name)}
                  className={cn(COMPACT, "text-muted-foreground hover:text-destructive")}
                  onClick={() => remove(r).catch(failed)}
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
                  {notes.map((n, i) => (
                    <p key={n.key}>
                      <span className={cn(n.warn && "text-amber-500")}>{t(n.key, n.params)}</span>
                      {/* On the same line where it fits. */}
                      {i === notes.length - 1 && contact && <> {contact}</>}
                    </p>
                  ))}
                  {notes.length === 0 && contact && <p>{contact}</p>}
                </div>
              )}
            </div>
          );
        })}
        {relays.length > 0 && (adding || relays.length < MAX_RELAYS) && <Divider inset={false} />}
        {(adding || relays.length < MAX_RELAYS) && (
          <div className="flex flex-col">
            <button
              ref={addRow}
              type="button"
              aria-expanded={adding}
              onClick={() => (adding ? cancel() : setAdding(true))}
              // Open, the row heads the field below: only the close mark reacts.
              className={cn(
                "group text-left transition-colors",
                !adding && "rounded-b-xl hover:bg-white/[0.03]",
                focusRingInset,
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
                    ref={form}
                    className="space-y-2 px-3 pt-1 pb-3"
                    onSubmit={(e) => {
                      e.preventDefault();
                      submit().catch((err) => setError(installError(err)));
                    }}
                  >
                    <div className="flex gap-2">
                      <Input
                        autoFocus
                        value={draft}
                        aria-invalid={!!error}
                        aria-describedby={error ? errorId : undefined}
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
                      <p id={errorId} role="alert" className="px-0.5 text-[12px] text-red-400">
                        {error}
                      </p>
                    )}
                    {relays.length === 0 && (
                      <button
                        type="button"
                        onClick={() => openUrl("https://reamesh.com/docs/relay")}
                        className={cn(
                          hitArea,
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

function updateLine(update: UpdateState, inSession: boolean): string {
  switch (update.phase) {
    case "checking":
      return t("updateChecking");
    case "downloading":
      return t("updateDownloading", { version: update.version });
    case "ready":
      return t(
        !update.can_restart ? "updateReadyAfterSession" : inSession ? "updateReadyInSession" : "updateReady",
        { version: update.version },
      );
    case "failed":
      return t(updateFailedKey(update));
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
    } catch {
      // The line above the button says that it failed.
      setRestarting(false);
    }
  };
  const line = updateLine(update, useInSession());
  const ready = update.phase === "ready";
  const loading = update.phase === "downloading";
  return (
    <section className="space-y-2">
      <SectionLabel>{t("updates")}</SectionLabel>
      <Group>
        <Row
          // The channel is the switch two rows down; said once, there.
          label={version ? `ReaMesh ${version}` : "ReaMesh"}
          sub={
            <span role="status" className={cn(update.phase === "failed" && "text-amber-500")}>
              {line}
            </span>
          }
        >
          {/* One button all the way, so the keyboard stays on it. */}
          {(!ready || update.can_restart) && (
            <PausedButton
              size="sm"
              variant={ready ? "default" : loading ? "ghost" : "secondary"}
              aria-label={loading ? line : undefined}
              className={cn(COMPACT, loading && "px-0 text-muted-foreground tabular-nums opacity-100!")}
              off={loading || update.phase === "checking" || restarting}
              onClick={ready ? restartNow : checkForUpdate}
            >
              {ready ? (
                t("restartNow")
              ) : !loading ? (
                t(updateBroke(update) ? "tryAgain" : "checkUpdates")
              ) : update.progress > 0 ? (
                t("updatePercent", { pct: Math.round(update.progress * 100) })
              ) : (
                <span className="relative block size-3.5">
                  <ArcRing size={14} radius={5.5} strokeWidth={1.6} spinning color="var(--muted-foreground)" />
                </span>
              )}
            </PausedButton>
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

/** How often a REAPER that is missing or too old is looked for again. */
const LOOK_AGAIN_MS = 3000;

function ReaperTopic({
  now,
  silent,
  instance,
  launch,
  onOpenJoined,
}: {
  now: ReaperCase | undefined;
  /** It has been `waiting` for longer than any start takes. */
  silent: boolean;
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

  // Installed or updated meanwhile: nobody has to come back for it.
  const absent = now === "notFound" || now === "tooOld";
  useEffect(() => {
    if (!absent) return;
    const id = setInterval(refreshStatus, LOOK_AGAIN_MS);
    return () => clearInterval(id);
  }, [absent]);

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
  const found = status ? tooOldReaper(status) : undefined;
  const tooOld = instance?.state?.unsupported ?? (found ? { version: found, min: MIN_REAPER } : undefined);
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
    waiting: silent ? t("reaperNoAnswer") : "",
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
  // Nothing goes into a folder that may not be REAPER's, nor into a REAPER that
  // can't use it. What is there can still be taken out.
  const refused = now === "folder" || now === "tooOld";

  return (
    <>
      <ReaperHead
        now={now}
        line={now && lines[now]}
        action={
          action && (
            <PausedButton size="sm" className="px-4 text-[13px]" off={busy} onClick={action.act}>
              {installing ? t("installing") : action.label}
              {action.web && <ExternalLink className="size-3.5" aria-hidden="true" />}
            </PausedButton>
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
                className={cn(hitArea, "rounded-sm transition-colors hover:text-foreground", focusRing)}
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
            <Button
              variant="ghost"
              size="sm"
              aria-label={named(t("change"), t("reaperFolder"))}
              className={COMPACT}
              onClick={pickFolder}
            >
              {t("change")}
            </Button>
          }
        />
      </section>

      <Group>
        {/* Not twice what the head says and offers, and nothing for a folder that
            isn't there. */}
        {status?.reaperFound && now !== "missing" && (status.installed || !refused) && (
          <>
            <Row
              label={t("reaperExtension")}
              sub={
                !status.installed
                  ? t("notInstalled")
                  : !status.upToDate
                    ? !refused && t("updateAvailable")
                    : t("versionLabel", { version: status.preinstalled ?? version })
              }
            >
              {!current && now !== "outdated" && !refused && (
                <PausedButton
                  variant="secondary"
                  size="sm"
                  aria-label={named(t(status.installed ? "updateShort" : "installShort"), t("reaperExtension"))}
                  className={COMPACT}
                  off={busy}
                  onClick={install}
                >
                  {busy ? t("installing") : t(status.installed ? "updateShort" : "installShort")}
                </PausedButton>
              )}
              {/* Offer explicit removal because uninstalling the app leaves the
                  extension in REAPER's UserPlugins folder. */}
              {status.installed && (
                <PausedButton
                  variant="ghost"
                  size="sm"
                  aria-label={named(t("removeShort"), t("reaperExtension"))}
                  className={cn(COMPACT, "text-muted-foreground hover:text-destructive")}
                  off={busy}
                  onClick={remove}
                >
                  {t("removeShort")}
                </PausedButton>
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

/** Why Bluetooth finds nothing, "" when it can. */
function nearbyLine(trouble: ReturnType<typeof nearbyTrouble>): string {
  if (trouble === "") return "";
  if (trouble === "off") return t("nearbyOff");
  return t(isMac ? "nearbyBlocked" : isWindows ? "nearbyBlockedWindows" : "nearbyBlockedLinux");
}

function NearbySection() {
  const nearby = useNearby();
  if (!nearby.supported) return null;
  const trouble = nearbyTrouble(nearby);
  // Once denied, only the system's settings can allow it again. Linux has no
  // such page, and what an administrator decided (macOS) isn't on it either.
  const settings = trouble === "blocked" && (isMac ? nearby.auth === "denied" : isWindows);
  return (
    <section className="space-y-2">
      <SectionLabel>{t("nearbySettings")}</SectionLabel>
      <Group>
        <Row
          label={t("nearbySettingsLabel")}
          sub={trouble ? <span className="text-amber-500">{nearbyLine(trouble)}</span> : t("nearbySettingsSub")}
        >
          <Switch checked={nearby.enabled === true} onChange={setNearby} label={t("nearbySettingsLabel")} />
        </Row>
        {settings && (
          <>
            <Divider inset={false} />
            <ActionRow
              label={t(isMac ? "openSystemSettings" : "openWindowsSettings")}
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
      toast.error(installError(e));
    }
  };
  return (
    <Group>
      <Row label={t("networkIdentity")} sub={t("networkIdentitySub")}>
        <Button
          variant="ghost"
          size="sm"
          aria-label={named(t("resetShort"), t("networkIdentity"))}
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
      toast.error(installError(e));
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
                    className={cn(hitArea, "rounded-sm text-primary hover:underline", focusRing)}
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

/** Whether `on` has held for `ms`. */
function useHeld(on: boolean, ms: number): boolean {
  const [held, setHeld] = useState(false);
  useEffect(() => {
    if (!on) return;
    const id = setTimeout(() => setHeld(true), ms);
    return () => {
      clearTimeout(id);
      setHeld(false);
    };
  }, [on, ms]);
  return on && held;
}

/** Whether a Windows Firewall rule blocks REAPER, looked at again whenever the
 *  window comes back: the rule is changed somewhere else. */
function useFirewallBlocks(): boolean {
  const [blocks, setBlocks] = useState(false);
  useEffect(() => {
    if (!isWindows) return;
    const look = () =>
      invoke<string | null>("firewall_block").then(
        (exe) => setBlocks(typeof exe === "string"),
        () => {},
      );
    look();
    window.addEventListener("focus", look);
    return () => window.removeEventListener("focus", look);
  }, []);
  return blocks;
}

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
  const silent = useHeld(found === "waiting", NO_ANSWER_MS);

  const walled = useFirewallBlocks();
  const bluetooth = nearbyLine(nearbyTrouble(nearby));
  const cutOff = relays
    .map((r) => ({ name: relayName(r), why: relayTrouble(r.peer, instance?.relay, tests.results[r.peer]) }))
    .find((r) => r.why);
  const attention: Partial<Record<SettingsTab, Attention>> = {
    general:
      update.phase === "ready"
        ? { why: t("updateReady", { version: update.version }), warn: false }
        : updateBroke(update)
          ? { why: t("updateFailed"), warn: true }
          : undefined,
    reaper: now && !REAPER_FINE.includes(now) ? { why: reaperTitle(now), warn: true } : undefined,
    network: walled
      ? { why: t("fwBlocked"), warn: true }
      : bluetooth
        ? { why: bluetooth, warn: true }
        : cutOff
          ? { why: named(cutOff.name, relayOutcomeText(cutOff.why)), warn: true }
          : undefined,
  };

  const page = useRef<HTMLDivElement>(null);
  useKeepFocus(page);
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

  const swipe = useSwipe(SETTINGS_TABS.indexOf(tab), SETTINGS_TABS.length);
  const trackX = useTransform(swipe.at, (v) => `${-100 * v}%`);

  const topic: Record<SettingsTab, () => React.ReactNode> = {
    general: () => (
      <>
        <ProfileHead />
        <Group>
          <LanguageRow />
        </Group>
        <UpdatesSection />
      </>
    ),
    reaper: () => (
      <ReaperTopic
        now={now}
        silent={silent}
        instance={instance}
        launch={launch}
        onOpenJoined={leaveFor(onOpenJoined)}
      />
    ),
    display: () => <DisplayTopic />,
    network: () => (
      <>
        {walled && <FirewallBlocked />}
        <InternetSection instance={instance} tests={tests} />
        <NearbySection />
        <IdentitySection />
      </>
    ),
    help: () => <HelpTopic onOpenCredits={leaveFor(onOpenCredits)} onOpenNews={leaveFor(onOpenNews)} />,
  };

  return (
    <div ref={page} className="flex min-h-0 flex-1 flex-col overflow-hidden">
      {onBack && (
        <div className="shrink-0 px-4 pt-1 pb-1">
          <BackHeader screen="settings" title={t("settings")} onBack={onBack} />
        </div>
      )}
      <SettingsTabs tab={tab} at={swipe.at} attention={attention} panelId={PANEL} />
      {/* Clipped, not hidden: what looks for its place on a page that is still on its
          way must not scroll the pages sideways. */}
      <div className="relative min-h-0 flex-1 overflow-clip">
        <motion.div
          className={cn("absolute inset-0", swipe.moving && "will-change-transform")}
          style={{ x: trackX, opacity: swipe.opacity }}
        >
          {SETTINGS_TABS.map((id, i) => {
            if (i < swipe.from || i > swipe.to) return null;
            const active = id === tab;
            return (
              <div
                key={id}
                {...(active ? { id: PANEL, role: "tabpanel", "aria-labelledby": tabId(id) } : { inert: true })}
                className="absolute inset-y-0 flex w-full flex-col"
                style={{ left: `${i * 100}%` }}
              >
                {id === "display" && (
                  // Above the scroller, so what a switch changes stays in sight; the
                  // wheel still moves the switches from here.
                  <div onWheel={(e) => scroller.current?.scrollBy({ top: e.deltaY })}>
                    <OverlayPicture className="h-[clamp(132px,32vh,204px)]" />
                  </div>
                )}
                <FadeScroll ref={active ? scroller : undefined} className="gap-[18px] pt-3 pb-5">
                  {topic[id]()}
                </FadeScroll>
              </div>
            );
          })}
        </motion.div>
      </div>
    </div>
  );
}
