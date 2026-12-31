import { useEffect, useState } from "react";
import { openUrl } from "@tauri-apps/plugin-opener";
import { BackHeader } from "@/components/BackHeader";
import { FadeScroll } from "@/components/FadeScroll";
import { Divider, Group, SectionLabel } from "@/components/Group";
import { Hint } from "@/components/Hint";
import { t } from "@/lib/i18n";
import { cn, focusRingInset } from "@/lib/utils";
import credits from "@/assets/credits.json";

// Acknowledgements: the projects ReaMesh is built on. A short list of the
// ones that carry it, then every shipped package with its licence, generated
// at build time by scripts/gen-credits.ts. Reached from Settings (and, on
// macOS, from the About window).

interface Credit {
  n: string;
  l: string;
  u?: string;
}

const ALL = credits as Credit[];
const byName = new Map(ALL.map((c) => [c.n, c]));

/** The foundations, under the names their projects go by. */
const BUILT_WITH: { label: string; pkg: string }[] = [
  { label: "Tauri", pkg: "tauri" },
  { label: "rust-libp2p", pkg: "libp2p" },
  { label: "Yrs", pkg: "yrs" },
  { label: "Tokio", pkg: "tokio" },
  { label: "React", pkg: "react" },
  { label: "Motion", pkg: "motion" },
  { label: "Radix UI", pkg: "radix-ui" },
  { label: "Tailwind CSS", pkg: "tailwindcss" },
  { label: "Lucide", pkg: "lucide-react" },
  { label: "BLAKE3", pkg: "blake3" },
  { label: "Zstandard", pkg: "zstd" },
  { label: "nlohmann/json", pkg: "nlohmann/json" },
];

/** "Apache-2.0 OR MIT" reads better as "Apache-2.0 / MIT" in a narrow row. */
const licence = (l: string) => l.replace(/\s+OR\s+/g, " / ").replace(/[()]/g, "");

function CreditRow({ label, c }: { label: string; c?: Credit }) {
  const body = (
    <div className="flex min-h-9 items-center gap-3 px-3 py-1.5">
      <Hint label={c?.u} slow>
        <span className="min-w-0 flex-1 truncate text-[13px]">{label}</span>
      </Hint>
      {c && (
        <Hint label={c.l} overflowOnly>
          <span className="max-w-[55%] shrink-0 truncate text-[12px] text-muted-foreground">
            {licence(c.l)}
          </span>
        </Hint>
      )}
    </div>
  );
  if (!c?.u) return body;
  const url = c.u;
  return (
    <button
      type="button"
      onClick={() => openUrl(url).catch(() => {})}
      // The card clips its corners, so the ring at its edge has to follow them.
      className={cn(
        "text-left transition-colors hover:bg-white/[0.03] [div:first-child>&]:rounded-t-xl [div:last-child>&]:rounded-b-xl",
        focusRingInset,
      )}
    >
      {body}
    </button>
  );
}

/** Rows mounted with the screen: what fits on it, so its fade-in has frames to run on. */
const FIRST_ROWS = 24;
/** Rows added per frame once the screen is in. */
const ROWS_PER_FRAME = 60;
/** The screen's fade-in (SettingsWindow / App), plus a frame. */
const ENTER_MS = 220;

/** The full package list is long (two tooltips a row): mounting it with the
 *  screen blocked the main thread past the fade-in, so the screen popped in
 *  whole. Start with the first rows, add the rest a chunk per frame after. */
function useGrowing(total: number): number {
  const [count, setCount] = useState(Math.min(FIRST_ROWS, total));
  useEffect(() => {
    if (count >= total) return;
    const grow = () => setCount((n) => Math.min(n + ROWS_PER_FRAME, total));
    if (count === Math.min(FIRST_ROWS, total)) {
      const id = window.setTimeout(grow, ENTER_MS);
      return () => window.clearTimeout(id);
    }
    const id = requestAnimationFrame(grow);
    return () => cancelAnimationFrame(id);
  }, [count, total]);
  return count;
}

export function Credits({ onBack }: { onBack: () => void }) {
  const shown = useGrowing(ALL.length);
  return (
    <div className="flex min-h-0 flex-1 flex-col">
      <div className="shrink-0 px-4 pt-1 pb-1">
        <BackHeader screen="credits" title={t("credits")} onBack={onBack} />
      </div>
      <FadeScroll className="gap-[18px] pt-3 pb-5">
        <section className="space-y-2">
          <SectionLabel>{t("builtWith")}</SectionLabel>
          <Group>
            {BUILT_WITH.map((b, i) => (
              <div key={b.pkg} className="flex flex-col">
                {i > 0 && <Divider inset={false} />}
                <CreditRow label={b.label} c={byName.get(b.pkg)} />
              </div>
            ))}
          </Group>
        </section>

        <section className="space-y-2">
          <SectionLabel aside={ALL.length}>{t("allPackages")}</SectionLabel>
          <Group>
            {ALL.slice(0, shown).map((c, i) => (
              <div key={c.n} className="flex flex-col">
                {i > 0 && <Divider inset={false} />}
                <CreditRow label={c.n} c={c} />
              </div>
            ))}
          </Group>
        </section>
      </FadeScroll>
    </div>
  );
}
