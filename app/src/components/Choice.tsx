import { motion } from "motion/react";
import { Hint } from "@/components/Hint";
import { radioKeys, radioTab } from "@/lib/radioKeys";
import { cn, focusRing } from "@/lib/utils";

const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;

/** Two options side by side, the chosen one on a surface that slides across. */
export function Choice({
  label,
  layoutId,
  value,
  onChange,
  options,
}: {
  label: string;
  /** Unique per group on screen, or the surface jumps between them. */
  layoutId: string;
  value: boolean;
  onChange: (value: boolean) => void;
  /** The `false` option, then the `true` one. */
  options: [{ label: string; title?: string }, { label: string; title?: string }];
}) {
  return (
    <div role="radiogroup" aria-label={label} onKeyDown={radioKeys} className="flex gap-1 rounded-[10px] bg-card p-1">
      {[false, true].map((v) => (
        <Hint key={String(v)} label={options[v ? 1 : 0].title}>
          <button
            type="button"
            role="radio"
            aria-checked={value === v}
            tabIndex={radioTab(value === v)}
            onClick={() => onChange(v)}
            className={cn(
              "relative h-7 flex-1 rounded-md text-[12px] font-medium transition-colors duration-200",
              value === v ? "text-foreground" : "text-muted-foreground hover:text-foreground",
              focusRing,
            )}
          >
            {value === v && (
              <motion.span
                layoutId={layoutId}
                className="absolute inset-0 rounded-md bg-foreground/[0.14]"
                transition={FOLD}
              />
            )}
            <span className="relative">{options[v ? 1 : 0].label}</span>
          </button>
        </Hint>
      ))}
    </div>
  );
}
