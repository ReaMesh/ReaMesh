import { ArcRing } from "@/components/ArcRing";
import type { TalkOff } from "@/lib/talkOff";

/** Why the chat or the notes take nothing right now, where that would be done. */
export function TalkOffLine({ off }: { off: TalkOff }) {
  return (
    <div role="status" className="flex items-center gap-2 px-1 text-[13px] leading-5 text-muted-foreground">
      {off.waiting && (
        <span aria-hidden="true" className="relative size-3.5 shrink-0">
          <ArcRing size={14} radius={5.5} strokeWidth={1.6} spinning color="currentColor" track={false} />
        </span>
      )}
      <span className="min-w-0 wrap-anywhere">{off.text}</span>
    </div>
  );
}
