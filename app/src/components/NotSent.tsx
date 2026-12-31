import { useEffect, useState } from "react";
import { Copy, X } from "lucide-react";
import { Button } from "@/components/ui/button";
import { Divider, Group, SectionLabel } from "@/components/Group";
import { Hint } from "@/components/Hint";
import { DrawnCheck, SwapIcon } from "@/components/Swap";
import type { Unsent } from "@/lib/chat";
import { copyText } from "@/lib/clipboard";
import { send } from "@/lib/connection";
import { t, type MsgKey } from "@/lib/i18n";

const REASONS: Record<Unsent["reason"], MsgKey> = {
  over: "unsentOver",
  gone: "unsentGone",
  closed: "unsentClosed",
  full: "notesFull",
  size: "unsentSize",
  rights: "unsentRights",
};

/** Own messages and notes that never reached the others: they stay to be copied
 *  until they are discarded. */
export function NotSent({ items, port }: { items: Unsent[]; port: number }) {
  if (items.length === 0) return null;
  return (
    <section className="flex shrink-0 flex-col gap-2">
      <SectionLabel>{t("notSent")}</SectionLabel>
      <Group>
        {items.map((u, i) => (
          <div key={`${u.kind}:${u.id}`} className="flex flex-col">
            {i > 0 && <Divider inset={false} />}
            <UnsentLine item={u} port={port} />
          </div>
        ))}
      </Group>
    </section>
  );
}

function UnsentLine({ item, port }: { item: Unsent; port: number }) {
  const [copied, setCopied] = useState(false);
  useEffect(() => {
    if (!copied) return;
    const id = setTimeout(() => setCopied(false), 2500);
    return () => clearTimeout(id);
  }, [copied]);
  const button = "size-7 shrink-0 p-0 text-muted-foreground hover:text-foreground";
  return (
    <div className="flex min-h-[52px] items-start gap-0.5 py-2 pr-2 pl-3">
      <div className="min-w-0 flex-1 pr-2">
        <p className="line-clamp-6 text-[13px] leading-[1.45] break-words whitespace-pre-wrap">{item.text}</p>
        <p className="flex gap-3 text-[12px] text-muted-foreground">
          {item.label && <span className="shrink-0 tabular-nums">{item.label}</span>}
          <span className="min-w-0">{t(REASONS[item.reason] ?? "unsentRights")}</span>
        </p>
      </div>
      <Hint label={copied ? t("copied") : t("copy")}>
        <Button
          variant="ghost"
          size="sm"
          aria-label={`${t("copy")}: ${item.text}`}
          className={button}
          onClick={() => void copyText(item.text).then(setCopied)}
        >
          <SwapIcon value={copied ? "check" : "copy"} from={copied ? 0.85 : 0.25} className="size-3.5">
            {copied ? <DrawnCheck className="size-3.5" /> : <Copy className="size-3.5" aria-hidden="true" />}
          </SwapIcon>
        </Button>
      </Hint>
      <Hint label={t("dropUnsent")}>
        <Button
          variant="ghost"
          size="sm"
          aria-label={`${t("dropUnsent")}: ${item.text}`}
          className={button}
          onClick={() => send({ cmd: "unsent_drop", id: item.id }, port)}
        >
          <X className="size-3.5" aria-hidden="true" />
        </Button>
      </Hint>
    </div>
  );
}
