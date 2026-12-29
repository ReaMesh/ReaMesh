import type { KeyboardEvent } from "react";
import { Input } from "@/components/ui/input";
import { inkFor } from "@/lib/colors";
import { sendProfile } from "@/lib/connection";
import { t } from "@/lib/i18n";
import { PALETTE, announceProfile, saveProfile, useProfile, type Profile } from "@/lib/profile";
import { initials } from "@/lib/types";
import { cn, focusRing } from "@/lib/utils";

/** Persist an edit and push it to every connected REAPER and the other
 *  windows at once. */
export function updateProfile(p: Profile) {
  saveProfile(p);
  sendProfile();
  announceProfile(p);
}

// Name field + colour swatches: the body of the Lobby's name card, where the
// row with your avatar sits right above them. `large` is the first-run setup,
// where they are the whole step: bigger and centred.
export function ProfileFields({
  large,
  autoFocus,
  onDone,
}: {
  large?: boolean;
  autoFocus?: boolean;
  /** Enter in the name field; Escape too where that folds a card away. */
  onDone?: () => void;
}) {
  const profile = useProfile();
  const onKeyDown = (e: KeyboardEvent) => {
    // Enter also picks a suggestion while composing (Japanese, Chinese).
    if (e.key === "Enter" ? !e.nativeEvent.isComposing : e.key === "Escape" && !large) onDone?.();
  };
  return (
    <div className={cn("min-w-0 flex-1", large ? "space-y-4" : "space-y-2.5")}>
      <Input
        value={profile.name}
        onKeyDown={onKeyDown}
        autoFocus={autoFocus}
        aria-label={t("yourName")}
        placeholder={t("yourName")}
        maxLength={32}
        className={cn("border-0 bg-muted", large ? "h-10 text-center text-[15px]" : "h-8 text-[13px]")}
        onChange={(e) => updateProfile({ ...profile, name: e.target.value })}
      />
      {/* A radio group, not eight unrelated buttons: this colour is the
          user's identity in every roster, toast and overlay. */}
      <div
        role="radiogroup"
        aria-label={t("identityColor")}
        className={cn("flex", large ? "justify-center gap-3.5" : "gap-[9px] px-0.5")}
      >
        {PALETTE.map((c, i) => (
          <button
            key={c}
            type="button"
            role="radio"
            aria-checked={profile.color === c}
            aria-label={t("identityColorN", { n: i + 1 })}
            onClick={() => updateProfile({ ...profile, color: c })}
            className={cn(
              "relative shrink-0 rounded-full ring-2 ring-transparent ring-offset-2 transition-shadow duration-200",
              large ? "size-[22px] ring-offset-background" : "size-[18px] ring-offset-card",
              profile.color !== c && "hover:ring-muted-foreground/50",
              focusRing,
            )}
            style={{ backgroundColor: c }}
          >
            {/* Plain CSS, no layout animation: the ring has to stay glued to
                its swatch while the card around it unfolds. */}
            <span
              aria-hidden="true"
              className={cn(
                "absolute -inset-1 rounded-full border-2 border-foreground/70 transition-[opacity,scale] duration-200 ease-out",
                profile.color === c ? "scale-100 opacity-100" : "scale-75 opacity-0",
              )}
            />
          </button>
        ))}
      </div>
    </div>
  );
}

// The Profile section in Settings: your avatar next to the same fields.
export function ProfileEditor() {
  const profile = useProfile();
  return (
    <div className="flex items-center gap-3.5">
      <div
        aria-hidden="true"
        className="flex size-11 shrink-0 items-center justify-center rounded-full text-[15px] font-semibold transition-colors duration-300 ease-out"
        style={{ backgroundColor: profile.color, color: inkFor(profile.color) }}
      >
        {initials(profile.name)}
      </div>
      <ProfileFields />
    </div>
  );
}
