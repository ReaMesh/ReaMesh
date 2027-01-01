// The question before a join, the first page of the join screen: who hosts it, what
// comes with it and what this machine can load of it. The screen around it is
// screens/Downloading.tsx, which carries on with the same picture after "Join".
// The extension verifies the manifest's plugin list against the downloaded project.
// The caution about plugin code is for a host never joined before: said on
// every join, it stops being read.

import { AnimatePresence, motion } from "motion/react";
import { useEffect, useMemo, useRef, useState, type ReactNode } from "react";
import { invoke } from "@tauri-apps/api/core";
import { openUrl } from "@tauri-apps/plugin-opener";
import { ArrowUpRight, ChevronRight } from "lucide-react";
import { DialogFact, DialogFacts } from "@/components/ui/dialog";
import { Choice } from "@/components/Choice";
import { Hint } from "@/components/Hint";
import { send, useActiveInstance } from "@/lib/connection";
import { findLink, joinInto, linkLabel, linkStateOf, type LinkedCopy, type LinkState } from "@/lib/copyLink";
import { formatBytes, reaperVersionKey } from "@/lib/format";
import { joinSent, missingRoom, otherName, type JoinAsk } from "@/lib/joinAsk";
import { noticeApplies, noticeLine } from "@/lib/relayInfo";
import { t } from "@/lib/i18n";
import { hostSeenCount, recordHostJoin } from "@/lib/knownHosts";
import {
  formatMismatch,
  parseFxName,
  pluginStatus,
  readInstalledPlugins,
  useInstalledPlugins,
  type PluginStatus,
} from "@/lib/plugins";
import { pluginSite } from "@/lib/pluginSites";
import { refreshLinkedCopies } from "@/lib/savedCopies";
import type { ExtState, SessionPreview } from "@/lib/types";
import { cn, focusRing } from "@/lib/utils";

/** A plugin list: name, then vendor, one plugin per row. Tall enough for
 *  eight rows; a longer list scrolls with the ninth row half in view, so the
 *  cut never hides that there is more. */
export function PluginBox({ children, className }: { children: ReactNode; className?: string }) {
  return (
    <div className={cn("scroll-slim relative max-h-[216px] overflow-y-auto rounded-xl bg-white/[0.04] p-1.5", className)}>
      {children}
    </div>
  );
}

export function PluginRow({ raw }: { raw: string }) {
  const p = parseFxName(raw);
  return (
    <Hint label={raw} slow>
      <div className="flex min-h-6 items-center gap-2.5 px-1 py-[3px] text-[12px]">
        <span className="min-w-0 flex-1 truncate transition-colors duration-300 group-data-[off]:text-muted-foreground">
          {p.name || raw}
        </span>
        {p.vendor && (
          <span className="max-w-[120px] shrink-0 truncate text-muted-foreground">{p.vendor}</span>
        )}
      </div>
    </Hint>
  );
}

const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;
/** A list someone wants to read, so it is there at once. */
const LIST_FOLD = { type: "spring", stiffness: 800, damping: 56, opacity: { duration: 0.14 } } as const;

/** A plugin this machine can't load: how many tracks use it, then where to get
 *  it, or which format it is installed in instead. */
function MissingRow({ raw, tracks, other }: { raw: string; tracks?: number; other: string | null }) {
  const p = parseFxName(raw);
  const site = pluginSite(p);
  const where = site.host || t("pluginSearch");
  return (
    <div className="flex min-h-6 items-center gap-2 px-1 py-[3px] text-[12px]">
      <Hint label={raw} slow>
        <span className="min-w-0 truncate transition-colors duration-300 group-data-[off]:text-muted-foreground">
          {p.name || raw}
        </span>
      </Hint>
      {tracks !== undefined && (
        <span className="shrink-0 text-muted-foreground">{t("pluginTracks", { count: tracks })}</span>
      )}
      <span className="min-w-2 flex-1" />
      {other ? (
        <span className="shrink-0 text-muted-foreground">{other}</span>
      ) : (
        <Hint label={site.url} slow>
          <button
            type="button"
            aria-label={`${where}: ${p.name || raw}`}
            onClick={() => openUrl(site.url).catch(() => {})}
            className={cn(
              // As high as its row.
              "-my-[3px] inline-flex h-6 max-w-[190px] shrink-0 items-center gap-1.5 rounded text-found underline-offset-[3px] transition-colors duration-300 hover:underline group-data-[off]:text-muted-foreground",
              focusRing,
            )}
          >
            <span className="truncate">{where}</span>
            <ArrowUpRight className="size-3 shrink-0" aria-hidden="true" />
          </button>
        </Hint>
      )}
    </div>
  );
}

/** One line that says how many plugins a group holds and unfolds into them. */
function FoldedPlugins({ label, plugins }: { label: string; plugins: string[] }) {
  const [open, setOpen] = useState(false);
  return (
    <div>
      <button
        type="button"
        aria-expanded={open}
        onClick={() => setOpen((v) => !v)}
        className={cn(
          "flex h-6 w-full items-center justify-between rounded px-1 text-[12px] font-medium text-muted-foreground transition-colors hover:text-foreground",
          focusRing,
        )}
      >
        {label}
        <ChevronRight
          className={cn("size-3.5 transition-transform duration-150", open && "rotate-90")}
          aria-hidden="true"
        />
      </button>
      <AnimatePresence initial={false}>
        {open && (
          <motion.div
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={LIST_FOLD}
            className="overflow-hidden"
          >
            {plugins.map((raw) => (
              <PluginRow key={raw} raw={raw} />
            ))}
          </motion.div>
        )}
      </AnimatePresence>
    </div>
  );
}

/** The project's plugins by what joining means for each: the ones this machine
 *  can't load, then the rest folded into a line. Joining without effects loads
 *  none of them, so the list steps back and nothing in it is a warning. */
function PluginList({ plugins, tracks, nofx }: { plugins: string[]; tracks?: number[]; nofx: boolean }) {
  const installed = useInstalledPlugins();
  // Back from installing one of them.
  useEffect(() => {
    const read = () => void readInstalledPlugins();
    window.addEventListener("focus", read);
    return () => window.removeEventListener("focus", read);
  }, []);
  const { missing, rest, known } = useMemo(() => {
    const counted = Array.isArray(tracks) && tracks.length === plugins.length;
    const rows = plugins.map((raw, i) => {
      const n = counted ? Number(tracks[i]) : NaN;
      return {
        raw,
        status: pluginStatus(raw, installed),
        tracks: Number.isFinite(n) && n >= 1 ? Math.floor(n) : undefined,
        other: formatMismatch(raw, installed),
      };
    });
    const absent = (s: PluginStatus) => s === "missing" || s === "format";
    return {
      // What most of the project leans on comes first.
      missing: rows.filter((r) => absent(r.status)).sort((a, b) => (b.tracks ?? 0) - (a.tracks ?? 0)),
      rest: rows.filter((r) => !absent(r.status)).map((r) => r.raw),
      known: rows.some((r) => r.status !== "unknown"),
    };
  }, [plugins, tracks, installed]);

  return (
    <div
      data-off={nofx || undefined}
      className="group shrink-0 rounded-xl bg-card p-2"
    >
      {missing.length > 0 && (
        <>
          <p className="flex h-6 items-center px-1 text-[12px] font-medium text-amber-500 transition-colors duration-300 group-data-[off]:text-muted-foreground">
            {t("pluginsMissing", { count: missing.length })}
          </p>
          {missing.map((r) => (
            <MissingRow
              key={r.raw}
              raw={r.raw}
              tracks={r.tracks}
              other={r.other && t("pluginOtherFormat", r.other)}
            />
          ))}
        </>
      )}
      {missing.length > 0 && rest.length > 0 && <div className="mx-1 my-[7px] h-px bg-white/[0.07]" />}
      {rest.length > 0 && (
        <FoldedPlugins
          label={
            !known
              ? t("pluginsUnknown", { count: rest.length })
              : missing.length > 0
                ? t("pluginsInstalled", { count: rest.length })
                : t("pluginsAllInstalled", { count: rest.length })
          }
          plugins={rest}
        />
      )}
    </div>
  );
}

/** The linked copy this session would go into and how it compares, looked up as
 *  the question opens. `undefined` until that is known. */
function useCopyLink(open: boolean, hostId: string | undefined, preview: SessionPreview | null | undefined) {
  const [found, setFound] = useState<{ copy: LinkedCopy; state: LinkState } | null | undefined>();
  const project = preview?.meta?.project;
  const file = preview?.project_file;
  const hosted = preview?.project_hash ?? "";
  useEffect(() => {
    setFound(undefined);
    if (!open) return;
    let alive = true;
    (async () => {
      const copy = findLink(await refreshLinkedCopies(), project, hostId);
      if (!copy || !file) return alive && setFound(null);
      const local = await invoke<string | null>("link_state", { path: copy.path, projectFile: file }).catch(
        () => null,
      );
      if (alive) setFound({ copy, state: linkStateOf(local ?? null, copy.hash, hosted) });
    })();
    return () => {
      alive = false;
    };
  }, [open, project, hostId, file, hosted]);
  return found;
}

const LINK_STATE_TEXT = { same: "linkUpToDate", update: "linkWillUpdate", conflict: "linkChanged" } as const;

/** Everything the question knows and what was picked so far. `asking` until Join
 *  is pressed. */
export function useJoinQuestion(ask: JoinAsk | null, state: ExtState) {
  const asking = ask?.stage === "asking";
  const [picked, setNofx] = useState<boolean | null>(null);
  // A temporary copy until asked otherwise, every time.
  const [overwrite, setOverwrite] = useState(false);
  // The session may still say more about itself while the question stands.
  const live = ask && state.sessions.find((s) => s.session_id === ask.session && s.owner === ask.hostId);
  const contested = !!live?.contested;
  // Two devices claim it, and one of them may only pretend: no plugins unless picked.
  const nofx = picked ?? contested;
  const probe = ask && state.probe?.session_id === ask.session ? state.probe.preview : null;
  const preview = probe ?? ask?.preview;
  const found = useCopyLink(asking, ask?.hostId, preview);
  const into = joinInto(found?.copy ?? null, found?.state ?? null, { nofx, overwrite });
  // Read once: Join counts as well.
  const seen = useMemo(() => (ask?.hostId ? hostSeenCount(ask.hostId) : 0), [ask?.hostId]);
  // The download would refuse to start for lack of room, so say it here. That is
  // asked of a temporary copy; a linked folder is left to the download itself.
  const noRoom = !into.dest && preview?.enough === false;
  const ready = asking && !noRoom && found !== undefined;

  // Back from making room.
  const check = useRef(() => {});
  check.current = () => {
    if (ask) send({ cmd: "check", ...ask.target, passphrase: ask.pass }, ask.port ?? undefined);
  };
  useEffect(() => {
    if (!asking || !noRoom) return;
    const again = () => check.current();
    window.addEventListener("focus", again);
    return () => window.removeEventListener("focus", again);
  }, [asking, noRoom]);

  const join = () => {
    if (!ask || !ready) return;
    // "You've joined this host N times" is a memory of trusting this identity.
    recordHostJoin(ask.hostId);
    send(
      { cmd: "join", ...ask.target, session_name: ask.name, passphrase: ask.pass, nofx, ...into },
      ask.port ?? undefined,
    );
    joinSent();
  };

  return {
    asking,
    /** Two devices claim a contested session: neither gets a name. */
    host: ask && {
      name: contested ? "" : (live?.owner_name || ask.hostName) ?? "",
      color: live?.owner_color || ask.hostColor,
    },
    contested,
    seen,
    via: ask?.via,
    viaInvite: ask?.code !== undefined,
    bytes: preview?.bytes ?? ask?.bytes ?? 0,
    preview,
    found,
    noRoom,
    nofx,
    setNofx,
    overwrite,
    setOverwrite,
    ready,
    join,
  };
}

type Question = ReturnType<typeof useJoinQuestion>;

/** What could change the decision. Below the project's name: who hosts it, whether
 *  you know them, and how big it is. In the cards only what applies: how it comes
 *  here, room that is missing, a copy that is already here, a REAPER version that
 *  doesn't match, and the plugins. */
export function QuestionBody({ q, aboutId }: { q: Question; aboutId: string }) {
  const { host, seen, via, preview, found, nofx, bytes } = q;
  const localReaper = useActiveInstance()?.state?.reaper;
  // A host on another REAPER version: state chunks are REAPER's own format, so
  // a newer host's project may not load faithfully here (and the other way
  // round for edits). Silent when either side doesn't report a version.
  const hostReaper = preview?.meta?.reaper;
  const mismatch =
    !!hostReaper && !!localReaper && reaperVersionKey(hostReaper) !== reaperVersionKey(localReaper);
  const hostNewer = mismatch && reaperVersionKey(hostReaper) > reaperVersionKey(localReaper);
  // The relay carries the download for now: it costs that relay's traffic, and
  // may be slower.
  const relayed = preview?.link === "relay" && (preview.needed ?? bytes) > 0;
  // What the host's relay announces. On the LAN the relay plays no part.
  const notices = q.viaInvite
    ? (Array.isArray(preview?.meta?.relay_notices) ? preview.meta.relay_notices : [])
        .filter((n) => typeof n?.text === "string" && noticeApplies(n))
        .slice(0, 3)
    : [];
  const plugins = preview?.meta?.plugins ?? [];
  // Next to what it is measured against, once there is something to measure.
  const sizeBelow = bytes > 0 && (q.noRoom || relayed);
  const copy = !nofx && found;
  const known = otherName(via?.keyLabel, host?.name ?? "");
  const facts = !!via || sizeBelow || !!copy || mismatch || notices.length > 0;

  return (
    <>
      <div id={aboutId}>
        <p className="flex justify-center gap-3 pt-1 text-[13px] leading-5 text-muted-foreground tabular-nums">
          {host?.name && (
            <Hint label={host.name} overflowOnly>
              <span className="truncate text-foreground/75">{host.name}</span>
            </Hint>
          )}
          <span className={cn("shrink-0", seen === 0 && "text-amber-500")}>
            {seen > 0 ? t("hostSeenTimes", { count: seen }) : t("hostSeenNever")}
          </span>
          {bytes > 0 && !sizeBelow && <span className="shrink-0">{formatBytes(bytes)}</span>}
        </p>
        {q.contested && <p className="text-[13px] leading-5 text-amber-500">{t("sessionContested")}</p>}
        {seen === 0 && (
          <p className="text-[13px] leading-5 text-muted-foreground">{t(nofx ? "trustBodyNoFx" : "trustBody")}</p>
        )}
      </div>

      <div className="flex flex-col gap-2 pt-4 text-left">
        {facts && (
          <DialogFacts className="bg-card">
            {via && (
              <DialogFact label={t("trustViaLabel")}>
                <span className="flex min-w-0 flex-col items-end">
                  <Hint label={via.names} overflowOnly>
                    <span className="max-w-full truncate">{via.names}</span>
                  </Hint>
                  {known && (
                    <Hint label={known} overflowOnly>
                      <span className="max-w-full truncate font-normal text-muted-foreground">
                        {t("trustViaKey", { key: known })}
                      </span>
                    </Hint>
                  )}
                </span>
              </DialogFact>
            )}
            {sizeBelow && (
              <DialogFact label={t("trustSizeLabel")}>
                <span className="tabular-nums">{formatBytes(bytes)}</span>
                {relayed && (
                  <Hint label={t("trustViaRelayHint")}>
                    <span className="shrink-0 font-normal text-muted-foreground">{t("trustViaRelay")}</span>
                  </Hint>
                )}
              </DialogFact>
            )}
            {q.noRoom && (
              <DialogFact label={t("hostFreeLabel")}>
                <span className="tabular-nums">{formatBytes(preview?.free ?? 0)}</span>
                <span className="font-normal text-red-400">
                  {t("hostFreeShort", { size: formatBytes(missingRoom({ needed: preview?.needed ?? bytes, free: preview?.free })) })}
                </span>
              </DialogFact>
            )}
            {copy && (
              <DialogFact label={t("yourCopy")}>
                <Hint label={copy.copy.path}>
                  <span className="min-w-0 truncate">{linkLabel(copy.copy)}</span>
                </Hint>
                <span
                  className={cn(
                    "shrink-0 font-normal",
                    copy.state === "conflict" ? "text-amber-500" : "text-muted-foreground",
                  )}
                >
                  {t(LINK_STATE_TEXT[copy.state])}
                </span>
              </DialogFact>
            )}
            {mismatch && (
              <DialogFact label="REAPER">
                <Hint
                  label={t(hostNewer ? "reaperMismatchHostNewer" : "reaperMismatchHostOlder", {
                    host: hostReaper,
                    local: localReaper,
                  })}
                >
                  <span className="tabular-nums text-amber-500">
                    {t(hostNewer ? "reaperHostNewer" : "reaperHostOlder", { host: hostReaper })}
                  </span>
                </Hint>
              </DialogFact>
            )}
            {notices.map((n) => (
              <DialogFact key={n.text} label={t("relayNoticeJoin")}>
                {noticeLine(n)}
              </DialogFact>
            ))}
          </DialogFacts>
        )}
        {plugins.length > 0 && <PluginList plugins={plugins} tracks={preview?.meta?.plugin_tracks} nofx={nofx} />}
      </div>
    </>
  );
}

/** What there is to pick, right above the buttons. */
export function QuestionChoices({ q }: { q: Question }) {
  return (
    <>
      {/* An equal choice, not a fine-print link: without effects no plugin
          code runs and the project opens view-only. */}
      <Choice
        label={t("joinModeLabel")}
        layoutId="join-mode-pill"
        value={q.nofx}
        onChange={q.setNofx}
        options={[{ label: t("joinWithFx") }, { label: t("joinWithoutFx"), title: t("joinNoFxHint") }]}
      />
      {/* Your own changes and the host's can't both stay in that folder. A view-
          only join never goes there, so it doesn't come up. */}
      <AnimatePresence initial={false}>
        {q.found?.state === "conflict" && !q.nofx && (
          <motion.div
            key="link-choice"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={FOLD}
            className="overflow-hidden"
          >
            <div className="pt-2">
              <Choice
                label={t("linkChoiceLabel")}
                layoutId="link-mode-pill"
                value={q.overwrite}
                onChange={q.setOverwrite}
                options={[
                  { label: t("linkTemporary"), title: t("linkTemporaryHint") },
                  { label: t("linkOverwrite"), title: t("linkOverwriteHint") },
                ]}
              />
            </div>
          </motion.div>
        )}
      </AnimatePresence>
    </>
  );
}
