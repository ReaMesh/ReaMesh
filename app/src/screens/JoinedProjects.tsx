import { useCallback, useEffect, useRef, useState, type ReactNode } from "react";
import { FolderDown, FolderOpen, Pin, PinOff, Trash2, Unlink } from "lucide-react";
import { invoke } from "@tauri-apps/api/core";
import { revealItemInDir } from "@tauri-apps/plugin-opener";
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
import { Menu, MenuButton, MenuContent, MenuItem, MenuSeparator } from "@/components/ui/menu";
import { ArcRing } from "@/components/ArcRing";
import { BackHeader } from "@/components/BackHeader";
import { Divider, Group, SectionLabel } from "@/components/Group";
import { Hint } from "@/components/Hint";
import { send, useActiveInstance, useConnections } from "@/lib/connection";
import { copyDaysLeft } from "@/lib/copyLink";
import { formatBytes } from "@/lib/format";
import { resolveLang, t, useLang } from "@/lib/i18n";
import { useKeepFocus } from "@/lib/keepFocus";
import { osReason } from "@/lib/osReason";
import { isMac, isWindows, revealLabel } from "@/lib/platform";
import {
  copyPercent,
  refreshLinkedCopies,
  saveCopyAs,
  setCopyKept,
  unlinkCopy,
  useLinkedCopies,
  useRunningCopy,
} from "@/lib/savedCopies";
import { cn } from "@/lib/utils";

// The downloaded copies of joined sessions (one folder each under REAPER's
// resource dir), with their size, so a big one can go to the Trash before the
// extension's own seven-day sweep gets to it, be kept where it is, or be saved
// somewhere for good. A saved one is listed above them: it is linked to its project
// from then on, and being the user's own folder it can be unlinked but never
// trashed. A kept one is linked just the same and stays in this list, where the
// same menu lets it go again. Reached from Settings.

export interface JoinedProject {
  dir: string;
  name: string;
  path: string;
  bytes: number;
  modified: number;
  projects: string[];
  kept?: boolean;
  /** What it is a copy of, if it knows. */
  project?: string | null;
  owner?: string | null;
  /** Its project file, absolute, when the copy knows which one it is. */
  file?: string | null;
}

/** Why no copy can be opened right now, null when one can. Not during a session, where
 *  another open project would become the shared one. */
function useOpenBlocked(): string | null {
  const mode = useActiveInstance()?.state?.mode;
  if (!mode) return t("openInReaperNoReaper");
  const busy = mode === "hosting" || mode === "client" || mode === "downloading";
  return busy ? t("openInReaperInSession") : null;
}

/** Opens a copy's project in a tab of the REAPER this window talks to and brings
 *  REAPER to the front. */
function OpenInReaper({ file, name }: { file: string; name: string }) {
  const instance = useActiveInstance();
  const reason = useOpenBlocked();
  return (
    <Hint label={reason ?? t("openInReaper")}>
      {/* A span keeps the hint working on a disabled button. */}
      <span className="shrink-0">
        <Button
          variant="secondary"
          size="sm"
          aria-label={`${t("openInReaper")}: ${name}`}
          disabled={!!reason}
          onClick={() => {
            send({ cmd: "open_project", path: file }, instance?.port);
            invoke("focus_reaper", { pid: instance?.pid ?? 0 }).catch(() => {});
          }}
        >
          {t("openCopy")}
        </Button>
      </span>
    </Hint>
  );
}

/** How long a window that just opened looks for REAPER before it says there is none. */
const LOOK_MS = 1500;

/** The same reason, said once above the lists instead of on every grey button. */
function OpenBlockedLine() {
  const reason = useOpenBlocked();
  const running = !!useActiveInstance()?.state;
  const [looked, setLooked] = useState(() => performance.now() > LOOK_MS);
  useEffect(() => {
    const id = setTimeout(() => setLooked(true), LOOK_MS - performance.now());
    return () => clearTimeout(id);
  }, []);
  return (
    <div role="status" className="empty:hidden">
      {reason && (running || looked) && <p className="px-1 text-[12px] text-pretty text-muted-foreground">{reason}</p>}
    </div>
  );
}

/** One copy: its name, what there is to know about it, `state` or the button that
 *  opens it, and the rest behind the "⋯". */
function CopyRow({
  name,
  path,
  file,
  facts,
  state,
  children,
}: {
  name: string;
  path: string;
  file?: string | null;
  facts: ReactNode;
  /** What is going on with it, in place of the button. */
  state?: ReactNode;
  /** The menu below "Show in Finder". */
  children: ReactNode;
}) {
  return (
    <div className="flex min-h-14 items-center gap-1.5 py-2 pr-1.5 pl-3">
      <div className="min-w-0 flex-1">
        <Hint label={name} overflowOnly>
          <p className="truncate text-[13px] leading-5 font-medium">{name}</p>
        </Hint>
        {/* Side by side, each its own fact. */}
        <p className="flex gap-3 text-[12px] leading-4 whitespace-nowrap text-muted-foreground tabular-nums">
          {facts}
        </p>
      </div>
      {state ?? (file && <OpenInReaper file={file} name={name} />)}
      <Menu>
        <MenuButton label={t("actionsFor", { name })} />
        <MenuContent>
          <MenuItem onSelect={() => void revealItemInDir(path).catch(() => {})}>
            <FolderOpen />
            {t(revealLabel)}
          </MenuItem>
          {children}
        </MenuContent>
      </Menu>
    </div>
  );
}

export const listJoinedProjects = () => invoke<JoinedProject[]>("joined_projects");

/** The extension's folder name for a session (`sanitize_dir_name` in the core). */
function sessionDirName(name: string): string {
  const cleaned = [...name].map((c) => (/[\p{L}\p{N}\-_ .]/u.test(c) ? c : "_")).join("");
  return cleaned.trim().replace(/^\.+/, "") || "session";
}

/** Comparable form of a path: one separator, no trailing one, and case-folded
 *  (the default macOS and Windows file systems ignore case). */
function normPath(p: string): string {
  return p.replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
}

export function JoinedProjects({ onBack }: { onBack: () => void }) {
  useLang();
  const screen = useRef<HTMLDivElement>(null);
  useKeepFocus(screen);
  const [list, setList] = useState<JoinedProject[] | null>(null);
  const [failed, setFailed] = useState(false);
  const [target, setTarget] = useState<JoinedProject | null>(null);
  const [busy, setBusy] = useState(false);
  const { instances } = useConnections();
  const running = useRunningCopy();
  const linked = useLinkedCopies();
  useEffect(() => {
    void refreshLinkedCopies();
  }, []);

  const load = useCallback(() => {
    return listJoinedProjects().then(
      (all) => {
        setList(all);
        setFailed(false);
      },
      () => setFailed(true),
    );
  }, []);
  useEffect(() => void load(), [load]);

  // A copy one of the running REAPERs has open (or is downloading into)
  // stays: any path it reports that lies inside the copy's folder.
  const inUse = (p: JoinedProject) => {
    const dir = normPath(p.path);
    return instances.some(({ state }) => {
      if (!state) return false;
      if (state.in_use) {
        return state.in_use.some((u) => {
          const n = normPath(u);
          return n === dir || n.startsWith(dir + "/");
        });
      }
      // An older extension reports only names: match on those.
      if (state.project && p.projects.includes(state.project)) return true;
      return (
        (state.mode === "downloading" || state.mode === "client") &&
        sessionDirName(state.session) === p.name
      );
    });
  };

  // A copy in a running session (or a join on its way there) keeps changing:
  // it can be saved once the session is over.
  const inSession = (p: JoinedProject) => {
    const dir = normPath(p.path);
    return instances.some(
      ({ state }) =>
        (state?.mode === "client" || state?.mode === "downloading") &&
        !!state.session_dir &&
        normPath(state.session_dir) === dir,
    );
  };

  // A download going into a folder: too late to keep what it held.
  const downloadingInto = (p: JoinedProject) => {
    const dir = normPath(p.path);
    return instances.some(
      ({ state }) =>
        state?.mode === "downloading" && !!state.session_dir && normPath(state.session_dir) === dir,
    );
  };

  const wentWrong = (e: unknown) => toast.error(t("installFailed", { reason: osReason(e) }));
  const trash = async () => {
    if (!target) return;
    setBusy(true);
    try {
      await invoke("trash_joined_project", { dir: target.dir });
      toast.success(t(isWindows ? "trashedToastWin" : "trashedToast"));
      setList((l) => l?.filter((p) => p.dir !== target.dir) ?? l);
    } catch (e) {
      wentWrong(e);
    } finally {
      setBusy(false);
      setTarget(null);
      void load();
    }
  };

  const toggleKept = (p: JoinedProject) => {
    const keep = !p.kept;
    setCopyKept(p.dir, keep).then(
      () => setList((l) => l?.map((x) => (x.dir === p.dir ? { ...x, kept: keep } : x)) ?? l),
      wentWrong,
    );
  };

  const saved = linked?.filter((c) => !c.kept) ?? [];
  // The folder this copy was saved to, which makes this one of no further use.
  const savedTo = (p: JoinedProject) =>
    p.project ? saved.find((c) => c.project === p.project && c.owner === p.owner) : undefined;

  const total = list?.reduce((n, p) => n + p.bytes, 0) ?? 0;
  const date = (ms: number) =>
    ms > 0 ? new Date(ms).toLocaleDateString(resolveLang(), { dateStyle: "medium" }) : "";
  const trashLabel = t(isWindows ? "moveToTrashWin" : "moveToTrash");
  // Only where it applies: the sweep passes over a kept copy and one in use.
  const daysLeft = (p: JoinedProject, used: boolean) => {
    if (p.kept || used) return "";
    const days = copyDaysLeft(p.modified, Date.now());
    if (days === null) return "";
    if (days === 0) return t("daysLeftNone");
    return t("daysLeft", { count: days });
  };

  return (
    <div ref={screen} className={cn("flex flex-1 flex-col overflow-y-auto", !isMac && "scroll-slim")}>
      <div className="w-full space-y-[18px] px-4 pt-1 pb-5">
        <BackHeader screen="joined" title={t("joinedProjects")} onBack={onBack} />
        {(saved.length > 0 || !!list?.length) && <OpenBlockedLine />}

        {saved.length > 0 && (
          <section className="space-y-2">
            <SectionLabel>{t("savedCopies")}</SectionLabel>
            <Group>
              {saved.map((copy, i) => (
                <div key={copy.path} className="flex flex-col">
                  {i > 0 && <Divider inset={false} />}
                  <CopyRow
                    name={copy.name}
                    path={copy.path}
                    file={copy.file}
                    facts={
                      <>
                        {date(copy.modified ?? 0) && <span>{date(copy.modified ?? 0)}</span>}
                        <Hint label={copy.path}>
                          <span className="truncate">{copy.path}</span>
                        </Hint>
                      </>
                    }
                  >
                    <MenuItem onSelect={() => void unlinkCopy(copy.path).catch(wentWrong)}>
                      <Unlink />
                      {t("unlink")}
                    </MenuItem>
                  </CopyRow>
                </div>
              ))}
            </Group>
          </section>
        )}

        <section className="space-y-2">
          <SectionLabel aside={list && list.length > 0 ? formatBytes(total) : undefined}>
            {t("storage")}
          </SectionLabel>
          <Group>
            {failed && list === null ? (
              <div role="status" className="flex min-h-[52px] items-center gap-3 py-2 pr-2.5 pl-3">
                <p className="min-w-0 flex-1 text-[13px] text-amber-500">{t("joinedUnread")}</p>
                <Button variant="secondary" size="sm" onClick={() => void load()}>
                  {t("tryAgain")}
                </Button>
              </div>
            ) : list === null ? (
              <p className="px-3 py-3 text-[13px] text-muted-foreground">{t("joinedLoading")}</p>
            ) : list.length === 0 ? (
              <p className="px-3 py-3 text-[13px] text-muted-foreground">{t("joinedEmpty")}</p>
            ) : (
              list.map((p, i) => {
                const used = inUse(p);
                const copying = running?.dir === p.dir ? running : null;
                const savedCopy = savedTo(p);
                const left = daysLeft(p, used);
                const live = inSession(p);
                return (
                  <div key={p.dir} className="flex flex-col">
                    {i > 0 && <Divider inset={false} />}
                    <CopyRow
                      name={p.name}
                      path={p.path}
                      file={live ? null : p.file}
                      facts={
                        <>
                          <span>{formatBytes(p.bytes)}</span>
                          {p.kept ? (
                            <span className="truncate">{t("keptCopy")}</span>
                          ) : savedCopy ? (
                            <Hint label={savedCopy.path}>
                              <span className="truncate">{t("savedElsewhere")}</span>
                            </Hint>
                          ) : (
                            !left && date(p.modified) && <span className="truncate">{date(p.modified)}</span>
                          )}
                          {left && <span className="truncate">{left}</span>}
                        </>
                      }
                      state={
                        copying ? (
                          <span
                            role="status"
                            className="flex shrink-0 items-center gap-1.5 px-1.5 text-[12px] text-muted-foreground tabular-nums"
                          >
                            <span aria-hidden="true" className="relative block size-3.5 shrink-0">
                              <ArcRing size={14} radius={5.5} strokeWidth={1.6} spinning color="currentColor" track={false} />
                            </span>
                            {copyPercent(copying)}%
                          </span>
                        ) : used ? (
                          <span className="shrink-0 px-1.5 text-[12px] text-muted-foreground">{t("joinedInUse")}</span>
                        ) : undefined
                      }
                    >
                      <MenuItem disabled={downloadingInto(p)} onSelect={() => toggleKept(p)}>
                        {p.kept ? <PinOff /> : <Pin />}
                        {t(p.kept ? "stopKeeping" : "keepCopy")}
                      </MenuItem>
                      {!live && (
                        <MenuItem disabled={!!running} onSelect={() => void saveCopyAs(p.dir)}>
                          <FolderDown />
                          {t("saveCopyAs")}
                        </MenuItem>
                      )}
                      {!used && (
                        <>
                          <MenuSeparator />
                          <MenuItem destructive disabled={!!copying} onSelect={() => setTarget(p)}>
                            <Trash2 />
                            {trashLabel}
                          </MenuItem>
                        </>
                      )}
                    </CopyRow>
                  </div>
                );
              })
            )}
          </Group>
          {!(failed && list === null) && (
            <p className="px-1 text-[11px] leading-snug text-muted-foreground">
              {t("joinedAutoClean")}
            </p>
          )}
        </section>
      </div>

      <Dialog open={target !== null} onOpenChange={(o) => !o && !busy && setTarget(null)}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>
              {t(isWindows ? "trashTitleWin" : "trashTitle", { name: target?.name ?? "" })}
            </DialogTitle>
            <DialogDescription>
              {t(isWindows ? "trashBodyWin" : "trashBody", {
                size: formatBytes(target?.bytes ?? 0),
              })}
              {target?.kept && ` ${t("trashKeptNote")}`}
            </DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button variant="secondary" disabled={busy} onClick={() => setTarget(null)}>
              {t("cancel")}
            </Button>
            <Button variant="destructive" disabled={busy} onClick={trash}>
              {trashLabel}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
