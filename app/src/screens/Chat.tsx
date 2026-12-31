import { Fragment, useEffect, useId, useLayoutEffect, useRef, useState } from "react";
import { Ellipsis, Eraser } from "lucide-react";
import { openUrl } from "@tauri-apps/plugin-opener";
import { Button } from "@/components/ui/button";
import {
  Dialog,
  DialogContent,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from "@/components/ui/dialog";
import { Menu, MenuContent, MenuItem, MenuTrigger } from "@/components/ui/menu";
import { BackHeader } from "@/components/BackHeader";
import { FadeScroll } from "@/components/FadeScroll";
import { BottomBar } from "@/components/Group";
import { Hint } from "@/components/Hint";
import { NotSent } from "@/components/NotSent";
import { EmptySeat, PeerAvatar } from "@/components/PeerAvatar";
import { TalkOffLine } from "@/components/TalkOffLine";
import {
  author,
  chatBlocks,
  linkParts,
  messageTooLong,
  newest,
  shownUnsent,
  unreadMessages,
  type ChatBlock,
  type ChatFrame,
} from "@/lib/chat";
import { send } from "@/lib/connection";
import { useChatDraft } from "@/lib/drafts";
import { resolveLang, t } from "@/lib/i18n";
import { useKeepFocus } from "@/lib/keepFocus";
import { useLastSession } from "@/lib/lastSession";
import { useProfile } from "@/lib/profile";
import { talkOff } from "@/lib/talkOff";
import { displayName, type ExtState } from "@/lib/types";
import { cn, focusRing, hitArea } from "@/lib/utils";

/** The clock, and the day in front of it for anything but today. */
function when(ts: number): string {
  const at = new Date(ts);
  const clock = { hour: "numeric", minute: "2-digit" } as const;
  const today = at.toDateString() === new Date().toDateString();
  return new Intl.DateTimeFormat(
    resolveLang(),
    today ? clock : { day: "numeric", month: "short", ...clock },
  ).format(at);
}

function MessageText({ text }: { text: string }) {
  return linkParts(text).map((p, i) => {
    if (!p.href) return p.text;
    const open = () => void openUrl(p.href!).catch(() => {});
    return (
      // No anchor: the webview itself must never go there.
      <span
        key={i}
        role="link"
        tabIndex={0}
        onClick={() => window.getSelection()?.isCollapsed !== false && open()}
        onKeyDown={(e) => e.key === "Enter" && open()}
        className={cn(
          "cursor-pointer rounded-sm underline decoration-foreground/40 underline-offset-2 hover:decoration-foreground",
          focusRing,
        )}
      >
        {p.text}
      </span>
    );
  });
}

function Block({ block }: { block: ChatBlock }) {
  const peer = author(block);
  return (
    <div className="flex gap-2.5">
      <PeerAvatar peer={peer} size="sm" />
      <div className="min-w-0 flex-1">
        <p className="flex items-baseline gap-[7px] text-[12px]">
          <Hint label={displayName(peer)} overflowOnly>
            <span className="truncate font-semibold">{displayName(peer)}</span>
          </Hint>
          <time className="shrink-0 text-muted-foreground tabular-nums">{when(block.ts)}</time>
        </p>
        {block.lines.map((l) => (
          <p
            key={l.id}
            data-line={l.id}
            className={cn(
              "mt-px mb-1 cursor-text text-[13px] leading-[1.45] break-words whitespace-pre-wrap select-text",
              l.pending && "opacity-60",
            )}
          >
            <MessageText text={l.text} />
          </p>
        ))}
      </div>
    </div>
  );
}

/** Nobody has written yet: a face, and the lines that would go beside it. */
function Empty() {
  const line = "h-[9px] rounded-full border-[1.5px] border-dashed border-white/25";
  return (
    <div aria-hidden="true" className="flex flex-1 items-center justify-center gap-3 pb-14">
      <EmptySeat />
      <div className="flex flex-col gap-2">
        <span className={cn(line, "w-[92px]")} />
        <span className={cn(line, "w-[58px]")} />
      </div>
    </div>
  );
}

/** Whether this window is the one being looked at. */
function useFocused(): boolean {
  const [focused, setFocused] = useState(() => document.hasFocus());
  useEffect(() => {
    const update = () => setFocused(document.hasFocus());
    window.addEventListener("focus", update);
    window.addEventListener("blur", update);
    return () => {
      window.removeEventListener("focus", update);
      window.removeEventListener("blur", update);
    };
  }, []);
  return focused;
}

/** Who can't take part because their ReaMesh is too old. */
function olderLine(old: string[]): string | null {
  if (old.length === 0) return null;
  if (old.length > 1) return t("chatOlderGuests", { count: old.length });
  return t("chatOlderGuest", { name: old[0] || t("guest") });
}

/** The text field, on its own: typing leaves a long list alone. */
function Field({ chat, port, onSent }: { chat: ChatFrame; port: number; onSent: () => void }) {
  const draft = useChatDraft(chat, (cmd) => send(cmd, port));
  const field = useRef<HTMLTextAreaElement>(null);
  const error = useId();
  const tooLong = messageTooLong(draft.text);
  useLayoutEffect(() => {
    const el = field.current;
    if (!el) return;
    el.style.height = "auto";
    el.style.height = `${el.scrollHeight}px`;
  }, [draft.text, chat.live]);
  if (!chat.live && !draft.text) return null;
  return (
    <>
      {tooLong && (
        <p id={error} role="alert" className="px-1 text-[12px] text-red-400">
          {t("messageTooLong")}
        </p>
      )}
      <textarea
        ref={field}
        rows={1}
        autoFocus={chat.live}
        readOnly={!chat.live}
        value={draft.text}
        placeholder={t("writeMessage")}
        aria-label={t("writeMessage")}
        aria-invalid={tooLong}
        aria-describedby={tooLong ? error : undefined}
        onChange={(e) => draft.setText(e.target.value)}
        onKeyDown={(e) => {
          // Enter that ends an input method's composition is not ours.
          // 229, of all numbers
          if (e.key !== "Enter" || e.shiftKey || e.nativeEvent.isComposing || e.keyCode === 229) return;
          e.preventDefault();
          if (draft.submit()) onSent();
        }}
        className={cn(
          "scroll-slim max-h-[136px] min-h-9 w-full resize-none rounded-md bg-muted px-3 py-2 text-[13px] leading-5 transition-shadow outline-none placeholder:text-muted-foreground",
          "focus-visible:ring-1 focus-visible:ring-foreground/40",
          !chat.live && "text-muted-foreground",
        )}
      />
    </>
  );
}

/** The session's messages, during it and after its end. */
export function Chat({
  chat,
  state,
  port,
  between,
  onBack,
}: {
  chat: ChatFrame;
  state: ExtState;
  port: number;
  /** In no session and not on the way back into one. */
  between: boolean;
  onBack: () => void;
}) {
  const profile = useProfile();
  const screen = useRef<HTMLDivElement>(null);
  useKeepFocus(screen);

  // Seen once it stands here in the window that has the focus.
  const focused = useFocused();
  const unread = unreadMessages(chat);
  const upTo = focused && unread.length > 0 ? newest(chat) : 0;
  useEffect(() => {
    if (upTo) send({ cmd: "chat_read", key: chat.key, n: upTo }, port);
  }, [upTo, chat.key, port]);
  // Where the new ones began, when this opened or while the window was out of sight.
  const first = unread[0]?.id ?? "";
  const [fresh, setFresh] = useState(first);
  if (!focused && first && first !== fresh) setFresh(first);

  const unsent = shownUnsent(chat.unsent, ["say"], between);
  const blocks = chatBlocks(
    // Given up on: it stands under "Not sent" instead.
    { ...chat, pending: chat.pending.filter((p) => !unsent.some((u) => u.id === p.id)) },
    profile,
    fresh,
  );
  const older = chat.live ? olderLine(chat.old) : null;
  const last = useLastSession(port);
  const off = chat.live ? null : talkOff(state, last, chat.host_old);

  // The list hangs from its lower end, so it stays at the newest line by itself.
  // Scrolled up, it stays with what is being read: by as much as has come in below
  // the message that was the last one. Above, the oldest may have gone meanwhile.
  const list = useRef<HTMLDivElement>(null);
  const end = useRef({ id: "", below: 0 });
  useLayoutEffect(() => {
    const el = list.current;
    if (!el) return;
    const below = (id: string) => {
      const line = el.querySelector(`[data-line="${CSS.escape(id)}"]`);
      return line && el.firstElementChild!.getBoundingClientRect().bottom - line.getBoundingClientRect().bottom;
    };
    const now = below(end.current.id);
    if (now !== null && el.scrollTop < -1) el.scrollTop -= now - end.current.below;
    const id = chat.items[chat.items.length - 1]?.id ?? "";
    end.current = { id, below: below(id) ?? 0 };
  }, [chat, between]);

  const [confirm, setConfirm] = useState(false);
  /** The question is about the older chat in the project, not about this one. */
  const [old, setOld] = useState(false);
  const ask = (older: boolean) => {
    setOld(older);
    setConfirm(true);
  };
  const canClear = chat.host && chat.live && chat.items.length > 0;
  return (
    <div ref={screen} className="flex min-h-0 flex-1 flex-col">
      <div className="shrink-0 px-4 pt-1 pb-1">
        <BackHeader screen="chat" title={t("chat")} onBack={onBack}>
          {canClear && (
            <Menu>
              <MenuTrigger asChild>
                <button
                  type="button"
                  aria-label={t("actionsFor", { name: t("chat") })}
                  className={cn(
                    "grid size-7 place-items-center rounded-md text-muted-foreground transition-colors hover:bg-white/[0.07] hover:text-foreground data-[state=open]:bg-white/[0.07]",
                    focusRing,
                    hitArea,
                  )}
                >
                  <Ellipsis className="size-4" aria-hidden="true" />
                </button>
              </MenuTrigger>
              <MenuContent>
                <MenuItem destructive onSelect={() => ask(false)}>
                  <Eraser />
                  {t("chatClear")}
                </MenuItem>
              </MenuContent>
            </Menu>
          )}
        </BackHeader>
      </div>

      <div role="log" aria-label={t("chat")} className="flex min-h-0 flex-1 flex-col">
        {blocks.length === 0 && unsent.length === 0 ? (
          <Empty />
        ) : (
          <FadeScroll ref={list} hanging className="gap-[18px] pt-3.5 pb-1">
            <div className="flex flex-col gap-3.5 px-1">
              {blocks.map((b) => (
                <Fragment key={b.key}>
                  {b.fresh && (
                    <div role="separator" aria-label={t("newMessages")} className="h-px shrink-0 bg-found/45" />
                  )}
                  <Block block={b} />
                </Fragment>
              ))}
            </div>
            <NotSent items={unsent} port={port} />
          </FadeScroll>
        )}
      </div>

      <BottomBar className="flex-col">
        {older && <p className="px-1 text-[12px] text-muted-foreground">{older}</p>}
        {chat.live && chat.saved && (
          <p className="px-1 text-[12px] text-muted-foreground">{t("chatSaved")}</p>
        )}
        {chat.stored && (
          <div className="flex items-center gap-3 px-1">
            <p className="flex-1 text-[12px] text-muted-foreground">{t("chatStored")}</p>
            <Button variant="secondary" size="sm" className="text-[13px]" onClick={() => ask(true)}>
              {t("removeShort")}
            </Button>
          </div>
        )}
        {off && <TalkOffLine off={off} />}
        <Field
          chat={chat}
          port={port}
          onSent={() => {
            setFresh("");
            if (list.current) list.current.scrollTop = 0;
          }}
        />
      </BottomBar>

      <Dialog open={confirm && (old ? chat.stored : canClear)} onOpenChange={setConfirm}>
        <DialogContent>
          <DialogHeader>
            <DialogTitle>{t(old ? "chatStoredTitle" : "chatClearTitle")}</DialogTitle>
          </DialogHeader>
          <DialogFooter>
            <Button variant="secondary" onClick={() => setConfirm(false)}>
              {t("cancel")}
            </Button>
            <Button
              variant="destructive"
              onClick={() => {
                setConfirm(false);
                send({ cmd: old ? "chat_forget" : "chat_clear", key: chat.key }, port);
              }}
            >
              {t(old ? "removeShort" : "chatClear")}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </div>
  );
}
