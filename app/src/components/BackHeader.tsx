import { useEffect, useRef, type ReactNode } from "react";
import { ArrowLeft } from "lucide-react";
import { Button } from "@/components/ui/button";
import { leaving, type SubScreen } from "@/lib/focus";
import { t } from "@/lib/i18n";

/** The top of a screen that was opened from another one: the way back (Escape
 *  too), its name in the middle, and room for a menu on the right. */
export function BackHeader({
  screen,
  title,
  onBack,
  children,
}: {
  screen: SubScreen;
  title: string;
  onBack: () => void;
  children?: ReactNode;
}) {
  const back = () => {
    leaving(screen);
    onBack();
  };
  const latest = useRef(back);
  latest.current = back;
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      // Whatever is open on top closes first, and a field may use Escape itself.
      if (e.key !== "Escape" || e.defaultPrevented || e.isComposing) return;
      if (!document.querySelector("[role=dialog], [role=menu]")) latest.current();
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, []);
  return (
    <div data-toasts-below className="relative flex h-8 shrink-0 items-center justify-between">
      <Button
        variant="ghost"
        size="sm"
        className="-ml-1 h-8 gap-1.5 px-2 text-[13px] text-foreground/65 hover:text-foreground"
        onClick={back}
        data-back
      >
        <ArrowLeft className="size-4" aria-hidden="true" />
        {t("back")}
      </Button>
      <h1 className="pointer-events-none absolute inset-0 grid place-items-center text-[15px] font-semibold">
        {title}
      </h1>
      {children}
    </div>
  );
}
