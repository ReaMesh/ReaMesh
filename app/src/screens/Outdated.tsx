import { openUrl } from "@tauri-apps/plugin-opener";
import { ExternalLink } from "lucide-react";
import { PicturePage } from "@/components/PicturePage";
import { t } from "@/lib/i18n";
import type { ExtState } from "@/lib/types";

// The extension answered, but from a REAPER older than it supports: it runs as
// a stub that accepts no commands, so this screen replaces the lobby until the
// user updates REAPER and starts it again.
export function Outdated({ info }: { info: NonNullable<ExtState["unsupported"]> }) {
  return (
    <PicturePage
      phase="restart"
      warn
      title={t("reaperOutdatedTitle")}
      body={
        info.version
          ? t("reaperOutdatedBody", { min: info.min, version: info.version })
          : t("reaperOutdatedBodyUnknown", { min: info.min })
      }
      action={{
        label: t("getReaperUpdate"),
        icon: <ExternalLink className="size-3.5" aria-hidden="true" />,
        act: () => openUrl("https://www.reaper.fm/download.php"),
      }}
    />
  );
}
