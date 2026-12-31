import type { ComponentProps } from "react";
import { cn, focusRing } from "@/lib/utils";

/** The second thing to do, as plain text: small to look at, but tall enough to
 *  hit. */
export function QuietButton({ className, ...props }: ComponentProps<"button">) {
  return (
    <button
      type="button"
      className={cn(
        "inline-flex min-h-7 items-center rounded px-1 text-[12px] text-muted-foreground transition-colors hover:text-foreground",
        focusRing,
        className,
      )}
      {...props}
    />
  );
}
