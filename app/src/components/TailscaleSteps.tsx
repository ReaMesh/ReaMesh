import type { ReactNode } from "react";
import { ExternalLink } from "lucide-react";
import { openUrl } from "@tauri-apps/plugin-opener";
import { Button } from "@/components/ui/button";
import { DrawnCheck, SwapIcon } from "@/components/Swap";
import { t } from "@/lib/i18n";
import { TAILSCALE_DOWNLOAD, TAILSCALE_MACHINES } from "@/lib/tailscale";
import { cn } from "@/lib/utils";

function Step({
  n,
  done = false,
  title,
  sub,
  link,
}: {
  n: number;
  done?: boolean;
  title: string;
  sub: string;
  link?: { label: string; url: string };
}) {
  return (
    <li className="flex min-h-11 items-center gap-3 px-3 py-1.5">
      <SwapIcon
        value={done ? "done" : "n"}
        className={cn(
          "grid size-[22px] shrink-0 place-items-center rounded-full text-[11px] font-semibold tabular-nums transition-colors duration-300",
          done ? "bg-found/15 text-found" : "bg-foreground/10 text-foreground/75",
        )}
      >
        {done ? <DrawnCheck className="size-3" strokeWidth={3} /> : n}
      </SwapIcon>
      <div className="min-w-0 flex-1">
        <p className="text-pretty text-[13px] leading-[18px]">{title}</p>
        <p className="text-pretty text-[12px] leading-4 text-muted-foreground">{sub}</p>
      </div>
      {link && (
        <Button
          variant="secondary"
          size="sm"
          className="h-7 shrink-0 gap-1.5 px-2.5 text-[12px]"
          onClick={() => openUrl(link.url).catch(() => {})}
        >
          {link.label}
          <ExternalLink className="size-3 text-muted-foreground" aria-hidden="true" />
        </Button>
      )}
    </li>
  );
}

/** Working together from two networks, in Settings → Network.
 *  Guests dial the host, so sharing the host's computer is all Tailscale needs. */
export function TailscaleSteps({ on, className }: { on: boolean; className?: string }): ReactNode {
  return (
    <ol className={className}>
      <Step
        n={1}
        done={on}
        title={t("tailscaleInstall")}
        sub={t(on ? "tailscaleOn" : "tailscaleFree")}
        link={on ? undefined : { label: t("download"), url: TAILSCALE_DOWNLOAD }}
      />
      <Step
        n={2}
        title={t("tailscaleShare")}
        sub={t("tailscaleShareHow")}
        link={{ label: t("openCopy"), url: TAILSCALE_MACHINES }}
      />
      <Step n={3} title={t("tailscaleInvite")} sub={t("tailscaleInviteWhen")} />
    </ol>
  );
}
