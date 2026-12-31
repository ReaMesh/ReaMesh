import { Button } from "@/components/ui/button";
import { t } from "@/lib/i18n";

/** What just happened, or is about to, with the way back from it. In a place of its
 *  own at the bottom, unlike a toast: it covers neither the way back nor a row, and
 *  stays exactly as long as there is something to undo. */
export function UndoLine({ text, onUndo }: { text: string; onUndo: () => void }) {
  return (
    <div className="flex min-w-0 flex-1 items-center gap-2.5 rounded-xl bg-card py-2 pr-2 pl-3.5 text-[13px]">
      <span className="line-clamp-3 min-w-0 flex-1 wrap-anywhere">{text}</span>
      <Button variant="secondary" size="sm" className="text-[13px]" onClick={onUndo}>
        {t("undo")}
      </Button>
    </div>
  );
}
