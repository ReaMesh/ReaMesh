import { useEffect, useRef, useState, type ReactNode } from "react";
import { AnimatePresence, motion } from "motion/react";
import { ArrowRightToLine, Check, ChevronRight, Copy, Ellipsis, Pencil, Trash2 } from "lucide-react";
import { invoke } from "@tauri-apps/api/core";
import { Button } from "@/components/ui/button";
import {
  Dialog,
  DialogContent,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from "@/components/ui/dialog";
import { Menu, MenuContent, MenuItem, MenuSeparator, MenuTrigger } from "@/components/ui/menu";
import { BackHeader } from "@/components/BackHeader";
import { FadeScroll } from "@/components/FadeScroll";
import { BottomBar, Group } from "@/components/Group";
import { Hint } from "@/components/Hint";
import { ListSlot, LIST_SPRING } from "@/components/ListSlot";
import { NotSent } from "@/components/NotSent";
import { ITEM, Item, atBar, rowTop } from "@/components/ProjectParts";
import { TalkOffLine } from "@/components/TalkOffLine";
import { UndoLine } from "@/components/UndoLine";
import { author, shownUnsent } from "@/lib/chat";
import { copyText } from "@/lib/clipboard";
import { send } from "@/lib/connection";
import { t } from "@/lib/i18n";
import { useKeepFocus } from "@/lib/keepFocus";
import { useLastSession } from "@/lib/lastSession";
import { UNDO_MS, deleteNotes, undoDeletes, useHiddenNotes, useUndoCount } from "@/lib/noteDeletes";
import { notesWritable, splitNotes, type Note, type NotesFrame } from "@/lib/notes";
import { talkOff } from "@/lib/talkOff";
import { displayName, type ExtState } from "@/lib/types";
import { cn, focusRing, focusRingInset, hitArea } from "@/lib/utils";

const menuButton = cn(
  "grid size-7 shrink-0 place-items-center rounded-md text-muted-foreground transition-colors hover:bg-white/[0.07] hover:text-foreground data-[state=open]:bg-white/[0.07]",
  focusRing,
  hitArea,
);

function NoteRow({
  note,
  first,
  onTick,
  onJump,
  menu,
}: {
  note: Note;
  first: boolean;
  /** Left out where this project's notes can't be changed right now. */
  onTick?: () => void;
  onJump: () => void;
  menu: ReactNode;
}) {
  return (
    <div className="relative flex min-h-[52px] items-start pr-2 transition-colors hover:bg-white/[0.03]">
      {!first && <span aria-hidden className="absolute top-0 right-0 left-[41px] h-px bg-white/[0.07]" />}
      <button
        type="button"
        role="checkbox"
        aria-checked={note.done}
        aria-label={`${t("noteDone")}: ${note.text}`}
        disabled={!onTick}
        onClick={onTick}
        className="group/tick shrink-0 py-[11px] pr-[11px] pl-3 outline-none disabled:opacity-50"
      >
        <span
          className={cn(
            "grid size-[18px] place-items-center rounded-full border-[1.5px] transition-colors group-focus-visible/tick:ring-2 group-focus-visible/tick:ring-ring",
            note.done
              ? "border-found bg-found text-background"
              : "border-foreground/45 group-enabled/tick:group-hover/tick:border-found group-enabled/tick:group-hover/tick:bg-found/15",
          )}
        >
          {note.done && <Check className="size-[11px]" strokeWidth={3} aria-hidden="true" />}
        </span>
      </button>
      <Hint label={note.label ? t("revealPeerTrack", { name: note.label }) : undefined} align="end" slow>
        <button
          type="button"
          onClick={onJump}
          className={cn("flex min-w-0 flex-1 items-start gap-3 rounded-md py-2.5 text-left", focusRingInset)}
        >
          <span className="min-w-0 flex-1">
            <Hint label={note.text} overflowOnly>
              <span
                className={cn(
                  "line-clamp-3 text-[13px] leading-[1.4] break-words transition-opacity",
                  note.done && "text-muted-foreground",
                  // A change the host confirms at once never shows as one on its way.
                  note.pending && !note.done && "opacity-60 delay-500",
                )}
              >
                {note.text}
              </span>
            </Hint>
            <Hint label={displayName(author(note))} overflowOnly>
              <span className="block truncate text-[12px] text-muted-foreground">{displayName(author(note))}</span>
            </Hint>
          </span>
          <span className="shrink-0 pt-px text-[12px] text-muted-foreground tabular-nums">{note.label}</span>
        </button>
      </Hint>
      <div className="py-1.5 pl-1">{menu}</div>
    </div>
  );
}

/** No notes yet: an item, and the place under it where one goes. */
function Empty({ text }: { text: string }) {
  return (
    <div className="flex flex-1 flex-col items-center justify-center px-4 pb-14 text-center">
      <div aria-hidden="true" className="relative mb-4 h-[68px] w-[159px]">
        <div className="absolute" style={{ left: -atBar(0), top: -rowTop(0) }}>
          <Item row={0} from={0} bars={8} sound="vox" seed={71} />
        </div>
        <span
          className="absolute left-3.5 h-6 w-[72px] rounded-b-[5px] border-[1.5px] border-t-0 border-dashed border-white/25"
          style={{ top: ITEM }}
        />
      </div>
      <p className="max-w-[290px] text-[13px] leading-normal text-balance text-muted-foreground">{text}</p>
    </div>
  );
}

/** The project's notes, in a session and without one. Writing happens in REAPER. */
export function Notes({
  notes,
  state,
  port,
  pid,
  between,
  onBack,
}: {
  notes: NotesFrame;
  state: ExtState;
  port: number;
  pid: number;
  /** In no session and not on the way back into one. */
  between: boolean;
  onBack: () => void;
}) {
  const hidden = useHiddenNotes();
  const { open, done } = splitNotes(notes.items, hidden);
  const [unfolded, setUnfolded] = useState(false);
  const [confirmAll, setConfirmAll] = useState(false);
  const writable: boolean = notesWritable(notes);
  const command = (cmd: string, args: Record<string, unknown>) =>
    send({ cmd, key: notes.key, ...args }, port);

  // REAPER comes to the front first: writing there needs the keyboard, and
  // Windows only lets the program in front hand it over.
  const inReaper = async (cmd: string, id: string) => {
    await invoke("focus_reaper", { pid }).catch(() => {});
    command(cmd, { id });
  };
  const jump = (id: string) => {
    // Otherwise the followed person's next move pulls the view away again.
    if (state.peers.some((p) => p.is_self && p.follow)) send({ cmd: "follow", peer_id: "" }, port);
    void inReaper("note_jump", id);
  };
  const remove = (list: Note[]) =>
    deleteNotes(
      port,
      notes.key,
      list.map((x) => x.id),
      (ids) => command("note_delete", { ids }),
    );
  const deleted = useUndoCount(port, notes.key);
  // The last one moved, for as long as it can go back. The move itself went out.
  const [moved, setMoved] = useState<{ id: string } | null>(null);
  useEffect(() => {
    if (!moved) return;
    const id = setTimeout(() => setMoved(null), UNDO_MS);
    return () => clearTimeout(id);
  }, [moved]);
  const move = (id: string) => {
    command("note_move", { id });
    setMoved({ id });
  };
  const canMoveBack = writable && !!moved && [...open, ...done].some((x) => x.id === moved.id);
  const last = useLastSession(port);
  // The project's own notes go on after a session. That it ended is news only here,
  // while this was open.
  const [apart] = useState(between);
  const off = !notes.key || (between ? apart : writable) ? null : talkOff(state, last, !notes.write);
  const screen = useRef<HTMLDivElement>(null);
  useKeepFocus(screen);

  const rows = (list: Note[]) => (
    <AnimatePresence initial={false}>
      {list.map((note, i) => (
        <ListSlot key={note.id}>
          <NoteRow
            note={note}
            first={i === 0}
            onTick={writable ? () => command("note_done", { id: note.id, done: !note.done }) : undefined}
            onJump={() => jump(note.id)}
            menu={
              <Menu>
                <MenuTrigger asChild>
                  <button type="button" aria-label={t("actionsFor", { name: note.text })} className={menuButton}>
                    <Ellipsis className="size-4" aria-hidden="true" />
                  </button>
                </MenuTrigger>
                <MenuContent>
                  {writable && note.mine && !note.done && !!state.notes_draw && (
                    <MenuItem onSelect={() => void inReaper("note_edit", note.id)}>
                      <Pencil />
                      {t("noteEdit")}
                    </MenuItem>
                  )}
                  {writable && (
                    <MenuItem onSelect={() => move(note.id)}>
                      <ArrowRightToLine />
                      {t("noteMoveToCursor")}
                    </MenuItem>
                  )}
                  <MenuItem onSelect={() => void copyText(note.text)}>
                    <Copy />
                    {t("copy")}
                  </MenuItem>
                  {writable && (note.mine || notes.host) && (
                    <>
                      <MenuSeparator />
                      <MenuItem destructive onSelect={() => remove([note])}>
                        <Trash2 />
                        {t("delete")}
                      </MenuItem>
                    </>
                  )}
                </MenuContent>
              </Menu>
            }
          />
        </ListSlot>
      ))}
    </AnimatePresence>
  );

  const all = open.length + done.length;
  const unsent = shownUnsent(notes.unsent, ["add", "text"], between);
  return (
    <div ref={screen} className="flex min-h-0 flex-1 flex-col">
      <div className="shrink-0 px-4 pt-1 pb-1">
        <BackHeader screen="notes" title={t("notes")} onBack={onBack}>
          {notes.host && writable && all > 0 && (
            <Menu>
              <MenuTrigger asChild>
                <button type="button" aria-label={t("actionsFor", { name: t("notes") })} className={menuButton}>
                  <Ellipsis className="size-4" aria-hidden="true" />
                </button>
              </MenuTrigger>
              <MenuContent>
                <MenuItem disabled={done.length === 0} onSelect={() => remove(done)}>
                  <Check />
                  {t("notesDeleteDone")}
                </MenuItem>
                <MenuItem destructive onSelect={() => setConfirmAll(true)}>
                  <Trash2 />
                  {t("notesDeleteAll")}
                </MenuItem>
              </MenuContent>
            </Menu>
          )}
        </BackHeader>
      </div>

      {all === 0 && unsent.length === 0 ? (
        <Empty text={t(writable ? "notesEmpty" : "notesNone")} />
      ) : (
        <FadeScroll className="gap-[18px] pt-3.5 pb-4">
          <NotSent items={unsent} port={port} />
          {open.length > 0 && <Group>{rows(open)}</Group>}
          {done.length > 0 && (
            <section className="shrink-0">
              <button
                type="button"
                aria-expanded={unfolded}
                onClick={() => setUnfolded((v) => !v)}
                className={cn(
                  "flex items-center gap-1.5 rounded px-1 text-[12px] text-muted-foreground transition-colors hover:text-foreground",
                  focusRing,
                  hitArea,
                )}
              >
                <ChevronRight
                  className={cn("size-3.5 transition-transform", unfolded && "rotate-90")}
                  aria-hidden="true"
                />
                {t("notesDone", { count: done.length })}
              </button>
              <AnimatePresence initial={false}>
                {unfolded && (
                  <motion.div
                    initial={{ height: 0, opacity: 0 }}
                    animate={{ height: "auto", opacity: 1 }}
                    exit={{ height: 0, opacity: 0 }}
                    transition={LIST_SPRING}
                    className="overflow-hidden"
                  >
                    <Group className="mt-2">{rows(done)}</Group>
                  </motion.div>
                )}
              </AnimatePresence>
            </section>
          )}
        </FadeScroll>
      )}

      <div role="status" className="shrink-0">
        <AnimatePresence initial={false}>
          {canMoveBack && (
            <ListSlot key="moved">
              <BottomBar>
                <UndoLine
                  text={t("noteMoved")}
                  onUndo={() => {
                    command("note_move_back", { id: moved.id });
                    setMoved(null);
                  }}
                />
              </BottomBar>
            </ListSlot>
          )}
          {deleted > 0 && (
            <ListSlot key="undo">
              <BottomBar>
                <UndoLine
                  text={t("notesDeleted", { count: deleted })}
                  onUndo={() => undoDeletes(port, notes.key)}
                />
              </BottomBar>
            </ListSlot>
          )}
        </AnimatePresence>
      </div>
      {off && (
        <BottomBar>
          <TalkOffLine off={off} />
        </BottomBar>
      )}

      <Dialog open={confirmAll && all > 0} onOpenChange={setConfirmAll}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>{t("notesDeleteAllTitle")}</DialogTitle>
          </DialogHeader>
          <DialogFooter>
            <Button variant="secondary" onClick={() => setConfirmAll(false)}>
              {t("cancel")}
            </Button>
            <Button
              variant="destructive"
              onClick={() => {
                setConfirmAll(false);
                remove([...open, ...done]);
              }}
            >
              {t("delete")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
