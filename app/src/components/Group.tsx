import { cn } from "@/lib/utils";

// The building blocks every screen shares: its heading, a quiet section label,
// a card that holds rows, the hairline between rows (inset past the faces, so
// they line up in one column), and the bar at the bottom.

/** The one heading of a screen; `as="h2"` where the window has its name above it. */
export function ScreenTitle({ as: Tag = "h1", className, ...props }: React.ComponentProps<"h1"> & { as?: "h1" | "h2" }) {
  return (
    <Tag className={cn("text-[22px] leading-7 font-semibold tracking-[-0.015em]", className)} {...props} />
  );
}

export function SectionLabel({
  children,
  aside,
  className,
}: {
  children: React.ReactNode;
  aside?: React.ReactNode;
  className?: string;
}) {
  return (
    <div className={cn("flex shrink-0 items-baseline justify-between gap-2 px-1", className)}>
      <h2 className="text-[12px] font-semibold text-foreground/65">{children}</h2>
      {aside != null && (
        <span className="text-[12px] tabular-nums text-muted-foreground">{aside}</span>
      )}
    </div>
  );
}

/** A card. It clips its rows, so a row that is a button wears `focusRingInset`. */
export function Group({ className, ...props }: React.ComponentProps<"div">) {
  return (
    <div
      className={cn("flex shrink-0 flex-col overflow-hidden rounded-xl bg-card", className)}
      {...props}
    />
  );
}

export function Divider({ inset = true }: { inset?: boolean }) {
  return <div aria-hidden="true" className={cn("h-px shrink-0 bg-white/[0.07]", inset && "ml-14")} />;
}

/** Where a screen's main action sits, primary on the right. */
export function BottomBar({ className, ...props }: React.ComponentProps<"footer">) {
  return <footer className={cn("flex shrink-0 gap-2 px-4 pt-3 pb-4", className)} {...props} />;
}
