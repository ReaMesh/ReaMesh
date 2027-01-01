import { useRef, type KeyboardEvent } from "react";
import { AudioLines, CircleQuestionMark, Globe, Settings2, type LucideIcon } from "lucide-react";
import { AnimatePresence, motion, useTransform, type MotionValue } from "motion/react";
import { PointerIcon } from "@/components/ProjectParts";
import { t } from "@/lib/i18n";
import { SETTINGS_TABS, setSettingsTab, type SettingsTab } from "@/lib/settingsTab";
import { cn, focusRing } from "@/lib/utils";

// The topics of Settings across the top, all in sight and one click away.

export const TOPICS: Record<SettingsTab, { icon: LucideIcon; label: () => string }> = {
  general: { icon: Settings2, label: () => t("settingsGeneral") },
  reaper: { icon: AudioLines, label: () => "REAPER" },
  display: { icon: PointerIcon, label: () => t("settingsDisplay") },
  network: { icon: Globe, label: () => t("network") },
  help: { icon: CircleQuestionMark, label: () => t("help") },
};

/** Something in a topic wants a look: `warn` when it doesn't work, else news. */
export interface Attention {
  why: string;
  warn: boolean;
}

/** Between two tabs, in px. */
const GAP = 4;

export const tabId = (tab: SettingsTab) => `settings-tab-${tab}`;

export function SettingsTabs({
  tab,
  at,
  attention,
  panelId,
}: {
  tab: SettingsTab;
  /** Where the pages are (useSwipe): the mark moves with them. */
  at: MotionValue<number>;
  attention: Partial<Record<SettingsTab, Attention>>;
  panelId: string;
}) {
  const bar = useRef<HTMLDivElement>(null);
  const markX = useTransform(at, (v) => `calc(${v * 100}% + ${v * GAP}px)`);
  const onKeyDown = (e: KeyboardEvent) => {
    const at = SETTINGS_TABS.indexOf(tab);
    const n = SETTINGS_TABS.length;
    const to = { ArrowLeft: (at + n - 1) % n, ArrowRight: (at + 1) % n, Home: 0, End: n - 1 }[e.key];
    if (to === undefined) return;
    e.preventDefault();
    setSettingsTab(SETTINGS_TABS[to]);
    bar.current?.querySelectorAll<HTMLElement>("[role=tab]")[to].focus();
  };
  return (
    <div
      ref={bar}
      data-toasts-below
      role="tablist"
      aria-label={t("settings")}
      onKeyDown={onKeyDown}
      className="relative mx-4 flex shrink-0 pt-1 pb-2"
      style={{ gap: GAP }}
    >
      <motion.span
        aria-hidden="true"
        className="absolute top-1 left-0 h-[50px] rounded-xl bg-foreground/[0.09]"
        style={{ x: markX, width: `calc((100% - ${(SETTINGS_TABS.length - 1) * GAP}px) / ${SETTINGS_TABS.length})` }}
      />
      {SETTINGS_TABS.map((id) => {
        const { icon: Icon, label } = TOPICS[id];
        const selected = id === tab;
        const note = attention[id];
        return (
          <button
            key={id}
            id={tabId(id)}
            type="button"
            role="tab"
            aria-selected={selected}
            aria-controls={panelId}
            tabIndex={selected ? 0 : -1}
            onClick={() => setSettingsTab(id)}
            className={cn(
              "relative flex h-[50px] min-w-0 flex-1 flex-col items-center justify-center gap-[5px] rounded-xl transition-colors",
              selected ? "text-foreground" : "text-muted-foreground hover:text-foreground",
              focusRing,
            )}
          >
            <span className="relative">
              <Icon className="size-[18px]" strokeWidth={1.75} aria-hidden="true" />
              <AnimatePresence initial={false}>
                {note && (
                  <motion.span
                    key="note"
                    aria-hidden="true"
                    className={cn(
                      "absolute -top-[3px] -right-[7px] size-[7px] rounded-full",
                      note.warn ? "bg-amber-500" : "bg-found",
                    )}
                    initial={{ opacity: 0, scale: 0.4 }}
                    animate={{ opacity: 1, scale: 1 }}
                    exit={{ opacity: 0, scale: 0.4 }}
                    transition={{ duration: 0.18, ease: "easeOut" }}
                  />
                )}
              </AnimatePresence>
            </span>
            <span className="relative text-[11px] leading-none font-medium">{label()}</span>
            {note && <span className="sr-only">{note.why}</span>}
          </button>
        );
      })}
    </div>
  );
}
