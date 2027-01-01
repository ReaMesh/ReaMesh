import type { KeyboardEvent } from "react";
import { motion } from "motion/react";
import { Input } from "@/components/ui/input";
import { sendProfile } from "@/lib/connection";
import { t } from "@/lib/i18n";
import { inkFor } from "@/lib/colors";
import {
  PALETTE,
  PALETTE_NAMES,
  announceProfile,
  clipName,
  saveProfile,
  useProfile,
  type Profile,
} from "@/lib/profile";
import { radioKeys, radioTab } from "@/lib/radioKeys";
import { cn, focusRing } from "@/lib/utils";

/** The pitch of the swatches (one and the gap after it), and where its dot sits. */
const ROW = { pitch: 27, inset: 5.5 };
const LARGE_ROW = { pitch: 36, inset: 7 };

/** Persist an edit and push it to every connected REAPER and the other
 *  windows at once. */
export function updateProfile(p: Profile) {
  saveProfile(p);
  sendProfile();
  announceProfile(p);
}

// Name field + colour swatches: the body of the Lobby's name card, where the
// row with your avatar sits right above them. `large` is for the first-run setup
// and Settings, where they stand under a big avatar: bigger and centred.
export function ProfileFields({
  large,
  autoFocus,
  onDone,
}: {
  large?: boolean;
  autoFocus?: boolean;
  /** Enter in the name field (`entered`); Escape too where that folds a card away. */
  onDone?: (entered: boolean) => void;
}) {
  const profile = useProfile();
  const onKeyDown = (e: KeyboardEvent) => {
    // Enter also picks a suggestion while composing (Japanese, Chinese).
    if (e.key === "Enter" ? !e.nativeEvent.isComposing : e.key === "Escape" && !large) onDone?.(e.key === "Enter");
  };
  // A name still being composed (Japanese, Chinese) is cut once it is done.
  const rename = (name: string, composing: boolean) =>
    updateProfile({ ...profile, name: composing ? name : clipName(name) });
  // Where Tab stops among the colors.
  const chosen = PALETTE.indexOf(profile.color);
  const picked = Math.max(0, chosen);
  const { pitch, inset } = large ? LARGE_ROW : ROW;
  return (
    <div className={cn("min-w-0 flex-1", large ? "space-y-4" : "space-y-2.5")}>
      <Input
        value={profile.name}
        onKeyDown={onKeyDown}
        autoFocus={autoFocus}
        aria-label={t("yourName")}
        placeholder={t("yourName")}
        className={cn("border-0 bg-muted", large ? "h-10 text-center text-[15px]" : "h-8 text-[13px]")}
        onChange={(e) => rename(e.target.value, (e.nativeEvent as InputEvent).isComposing)}
        onCompositionEnd={(e) => rename(e.currentTarget.value, false)}
      />
      {/* A radio group, not eight unrelated buttons: this colour is the
          user's identity in every roster, toast and overlay. */}
      <div
        role="radiogroup"
        aria-label={t("identityColor")}
        onKeyDown={radioKeys}
        className={cn("relative flex w-fit", large ? "mx-auto gap-3.5" : "mx-0.5 gap-[9px]")}
      >
        {PALETTE.map((c, i) => (
          <button
            key={c}
            type="button"
            role="radio"
            aria-checked={profile.color === c}
            aria-label={t(PALETTE_NAMES[i])}
            tabIndex={radioTab(i === picked)}
            onClick={() => updateProfile({ ...profile, color: c })}
            className={cn(
              "shrink-0 rounded-full ring-2 ring-transparent ring-offset-2 transition-shadow duration-200",
              large ? "size-[22px] ring-offset-background" : "size-[18px] ring-offset-card",
              profile.color !== c && "hover:ring-muted-foreground/50",
              focusRing,
            )}
            style={{ backgroundColor: c }}
          />
        ))}
        {/* One dot for all of them: it runs along to the color picked. Inside the
            swatch, because the ring around it is the keyboard's. */}
        <motion.span
          aria-hidden="true"
          className={cn(
            "pointer-events-none absolute left-0 rounded-full transition-colors duration-200",
            large ? "size-2" : "size-[7px]",
          )}
          style={{ top: inset, backgroundColor: inkFor(PALETTE[picked]) }}
          initial={false}
          animate={{ x: picked * pitch + inset, opacity: chosen < 0 ? 0 : 1 }}
          transition={{ type: "spring", stiffness: 400, damping: 38 }}
        />
      </div>
    </div>
  );
}
