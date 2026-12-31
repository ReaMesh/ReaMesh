import type { KeyboardEvent } from "react";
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
import { cn, focusRing } from "@/lib/utils";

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
  /** Enter in the name field; Escape too where that folds a card away. */
  onDone?: () => void;
}) {
  const profile = useProfile();
  const onKeyDown = (e: KeyboardEvent) => {
    // Enter also picks a suggestion while composing (Japanese, Chinese).
    if (e.key === "Enter" ? !e.nativeEvent.isComposing : e.key === "Escape" && !large) onDone?.();
  };
  // A name still being composed (Japanese, Chinese) is cut once it is done.
  const rename = (name: string, composing: boolean) =>
    updateProfile({ ...profile, name: composing ? name : clipName(name) });
  // One stop for Tab; the arrow keys go through the colors and pick as they go.
  const picked = Math.max(0, PALETTE.indexOf(profile.color));
  const onColorKey = (e: KeyboardEvent<HTMLDivElement>) => {
    if (e.metaKey || e.ctrlKey || e.altKey) return;
    const last = PALETTE.length - 1;
    const to = {
      ArrowRight: picked === last ? 0 : picked + 1,
      ArrowDown: picked === last ? 0 : picked + 1,
      ArrowLeft: picked === 0 ? last : picked - 1,
      ArrowUp: picked === 0 ? last : picked - 1,
      Home: 0,
      End: last,
    }[e.key];
    if (to === undefined) return;
    e.preventDefault();
    updateProfile({ ...profile, color: PALETTE[to] });
    (e.currentTarget.children[to] as HTMLElement).focus();
  };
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
        onKeyDown={onColorKey}
        className={cn("flex", large ? "justify-center gap-3.5" : "gap-[9px] px-0.5")}
      >
        {PALETTE.map((c, i) => (
          <button
            key={c}
            type="button"
            role="radio"
            aria-checked={profile.color === c}
            aria-label={t(PALETTE_NAMES[i])}
            tabIndex={i === picked ? 0 : -1}
            onClick={() => updateProfile({ ...profile, color: c })}
            className={cn(
              "grid shrink-0 place-items-center rounded-full ring-2 ring-transparent ring-offset-2 transition-shadow duration-200",
              large ? "size-[22px] ring-offset-background" : "size-[18px] ring-offset-card",
              profile.color !== c && "hover:ring-muted-foreground/50",
              focusRing,
            )}
            style={{ backgroundColor: c }}
          >
            {/* Inside the swatch: the ring around it is the keyboard's. */}
            <span
              aria-hidden="true"
              className={cn(
                "rounded-full transition-[opacity,scale] duration-200 ease-out",
                large ? "size-2" : "size-[7px]",
                profile.color === c ? "scale-100 opacity-100" : "scale-50 opacity-0",
              )}
              style={{ backgroundColor: inkFor(c) }}
            />
          </button>
        ))}
      </div>
    </div>
  );
}
