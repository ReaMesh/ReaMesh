import type { ReactNode } from "react";
import { ChevronRight, MessageCircle, StickyNote } from "lucide-react";
import { lastLine, shownUnsent, unreadMessages, type ChatFrame } from "@/lib/chat";
import { opens, type SubScreen } from "@/lib/focus";
import { t } from "@/lib/i18n";
import { useHiddenNotes } from "@/lib/noteDeletes";
import { splitNotes, type NotesFrame } from "@/lib/notes";
import { useProfile } from "@/lib/profile";
import { cn, focusRing, focusRingInset } from "@/lib/utils";

// The ways into the Chat and the Notes screen: rows of the Session screen, and in
// the Lobby a row of the last session's card and a button on the project's.

function TalkRow({
  screen,
  icon,
  title,
  sub,
  value,
  onOpen,
}: {
  screen: SubScreen;
  /** In a list of its own, lined up with the people above it. */
  icon?: ReactNode;
  title: string;
  sub?: string;
  value: ReactNode;
  onOpen: () => void;
}) {
  return (
    <button
      type="button"
      onClick={onOpen}
      {...opens(screen)}
      className={cn(
        "flex items-center gap-2.5 pr-3 text-left transition-colors hover:bg-white/[0.03]",
        icon ? "h-14 pl-2.5" : "min-h-[52px] py-2 pl-3",
        focusRingInset,
      )}
    >
      {icon && (
        <span className="grid size-9 shrink-0 place-items-center rounded-full bg-white/[0.06] text-foreground/65 [&_svg]:size-4">
          {icon}
        </span>
      )}
      <span className="flex min-w-0 flex-1 flex-col">
        <span className={cn("truncate", icon ? "text-[14px] leading-5 font-medium" : "text-[13px]")}>{title}</span>
        {sub && <span className="truncate text-[12px] text-muted-foreground">{sub}</span>}
      </span>
      <span className="flex shrink-0 items-center gap-1.5 text-[12px] text-muted-foreground tabular-nums">
        {value}
        <ChevronRight className="size-3.5" aria-hidden="true" />
      </span>
    </button>
  );
}

const notSent = () => <span className="text-amber-500">{t("notSent")}</span>;

export function ChatRow({
  chat,
  between = false,
  onOpen,
}: {
  chat: ChatFrame;
  /** After the session, as a row of its card. */
  between?: boolean;
  onOpen: () => void;
}) {
  const last = lastLine(chat, useProfile().name || t("guest"));
  const unread = unreadMessages(chat).length;
  return (
    <TalkRow
      screen="chat"
      icon={!between && <MessageCircle aria-hidden="true" />}
      title={t("chat")}
      sub={last ? `${last.name || t("guest")}: ${last.text}` : undefined}
      value={
        shownUnsent(chat.unsent, ["say"], between).length > 0
          ? notSent()
          : unread > 0 && (
              <span className="font-medium text-found" aria-label={t("unreadCount", { count: unread })}>
                {unread}
              </span>
            )
      }
      onOpen={onOpen}
    />
  );
}

/** What the way to the notes says about them. */
function useNotesValue(notes: NotesFrame, between: boolean): ReactNode {
  const open = splitNotes(notes.items, useHiddenNotes()).open.length;
  if (shownUnsent(notes.unsent, ["add", "text"], between).length > 0) return notSent();
  return open > 0 && t("notesOpen", { count: open });
}

export function NotesRow({ notes, onOpen }: { notes: NotesFrame; onOpen: () => void }) {
  return (
    <TalkRow
      screen="notes"
      icon={<StickyNote aria-hidden="true" />}
      title={t("notes")}
      value={useNotesValue(notes, false)}
      onOpen={onOpen}
    />
  );
}

/** The open project's notes, next to its name. */
export function NotesButton({ notes, onOpen }: { notes: NotesFrame; onOpen: () => void }) {
  const value = useNotesValue(notes, true);
  return (
    <button
      type="button"
      onClick={onOpen}
      {...opens("notes")}
      className={cn(
        "-my-0.5 -mr-1.5 flex h-7 shrink-0 items-center gap-1.5 rounded-md px-2 text-[12px] text-foreground/65 tabular-nums transition-colors hover:bg-white/[0.07] hover:text-foreground",
        focusRing,
      )}
    >
      <StickyNote className="size-3.5" aria-hidden="true" />
      <span className={cn(!!value && "sr-only")}>{t("notes")}</span>
      {value}
    </button>
  );
}
