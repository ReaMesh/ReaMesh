import type { ReactNode } from "react";
import { ArrowLeft } from "lucide-react";
import { Button } from "@/components/ui/button";
import { t } from "@/lib/i18n";

/** The top of a screen that was opened from another one: the way back, its name
 *  in the middle, and room for a menu on the right. */
export function BackHeader({
  title,
  onBack,
  children,
}: {
  title: string;
  onBack: () => void;
  children?: ReactNode;
}) {
  return (
    <div className="relative flex h-8 shrink-0 items-center justify-between">
      <Button
        variant="ghost"
        size="sm"
        className="-ml-1 h-8 gap-1.5 px-2 text-[13px] text-foreground/65 hover:text-foreground"
        onClick={onBack}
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
