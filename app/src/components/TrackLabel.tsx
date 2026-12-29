import { Hint } from "@/components/Hint";
import { t } from "@/lib/i18n";
import { useOverlaySettings } from "@/lib/overlaySettings";
import { cn } from "@/lib/utils";

/** The track a peer is on, by name, or in words ("Track 7") when it has none or
 *  the user asked for numbers only, as plain text next to them in the Session roster
 *  and the overlay HUD. A name of only spaces counts as none, it would show as
 *  nothing. Tracks can share a name, so the title says which one. Renders nothing
 *  when they are not on a track. */
export function TrackLabel({
  track,
  name,
  className,
}: {
  track?: number | null;
  name?: string;
  className?: string;
}) {
  const { trackNumbersOnly } = useOverlaySettings();
  const cur = track != null && track > 0 ? track : null;
  if (cur == null) return null;
  const number = t("trackN", { n: cur });
  const label = trackNumbersOnly ? "" : name?.trim();
  return (
    <Hint label={label ? `${number}: ${label}` : undefined}>
      <span className={cn("truncate tabular-nums text-muted-foreground", className)}>{label || number}</span>
    </Hint>
  );
}
