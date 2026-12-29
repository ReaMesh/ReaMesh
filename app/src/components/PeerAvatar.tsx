import { cn } from "@/lib/utils";
import { inkFor } from "@/lib/colors";
import { displayName, initials, type Peer } from "@/lib/types";

const SIZES = {
  xs: "size-5 text-[10px]",
  sm: "size-6 text-[10px]",
  md: "size-8 text-xs",
  lg: "size-9 text-[13px]",
};

// Use the presence beacon's color so each peer looks consistent across
// the roster, toasts, and overlay.
export function PeerAvatar({
  peer,
  size = "md",
  className,
}: {
  peer: Peer;
  size?: keyof typeof SIZES;
  className?: string;
}) {
  return (
    <div
      className={cn(
        "flex shrink-0 items-center justify-center rounded-full font-semibold",
        SIZES[size],
        className,
      )}
      // Ink chosen from the background rather than fixed: peer colours are not
      // limited to the app's palette (the beacon carries any hex, and the
      // extension derives an arbitrary hue from the peer id when it's unset).
      style={{ backgroundColor: peer.color, color: inkFor(peer.color) }}
      role="img"
      aria-label={displayName(peer)}
    >
      {initials(displayName(peer))}
    </div>
  );
}

/** A host before the join, as they present themselves: "?" for one who gave no
 *  name, and for a session two devices claim. */
export function HostFace({ name, color, className }: { name?: string; color?: string; className?: string }) {
  return (
    <span
      aria-hidden="true"
      className={cn(
        "grid shrink-0 place-items-center rounded-full font-semibold",
        !name && "bg-secondary text-muted-foreground",
        className,
      )}
      style={name ? { backgroundColor: color, color: inkFor(color) } : undefined}
    >
      {name ? initials(name) : "?"}
    </span>
  );
}

/** A free place: dashed like everything the app draws that isn't there yet. */
export function EmptySeat({
  size = "md",
  className,
  children,
}: {
  size?: keyof typeof SIZES;
  className?: string;
  children?: React.ReactNode;
}) {
  return (
    <span
      aria-hidden="true"
      className={cn("relative grid shrink-0 place-items-center text-foreground/45", SIZES[size], className)}
    >
      {/* 14 dashes close the circle evenly. */}
      <svg viewBox="0 0 32 32" fill="none" className="absolute inset-0 size-full">
        <circle cx={16} cy={16} r={15.25} stroke="#fff" strokeOpacity={0.28} strokeWidth={1.5} strokeDasharray="3.6 3.244" />
      </svg>
      {children}
    </span>
  );
}
