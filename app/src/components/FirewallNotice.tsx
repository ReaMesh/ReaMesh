import { useEffect, useState } from "react";
import { AnimatePresence, motion } from "motion/react";
import { invoke } from "@tauri-apps/api/core";
import { QuietButton } from "@/components/QuietButton";
import { SwapText } from "@/components/Swap";
import { Button } from "@/components/ui/button";
import { t } from "@/lib/i18n";
import { isWindows } from "@/lib/platform";
import { cn } from "@/lib/utils";

// Explain the Windows Firewall prompt before it appears under REAPER's name.
// Blocking it prevents discovery and incoming peer connections without an
// error in ReaMesh.
//
// It disappears by itself once Windows has an Allow rule for REAPER.
// `dismissible` is for the places that recur (the waiting-for-REAPER screen);
// the one-shot onboarding step can't be dismissed.

const ACK_KEY = "reamesh.firewallAck";

/** Build the admin PowerShell command that replaces active REAPER block rules
 *  with an allow rule for private networks. */
export function firewallFixCommand(exe: string): string {
  return (
    `Get-NetFirewallApplicationFilter -Program "${exe}" | Get-NetFirewallRule | ` +
    `Where-Object Action -eq Block | Remove-NetFirewallRule; ` +
    `New-NetFirewallRule -DisplayName "REAPER" -Direction Inbound -Program "${exe}" ` +
    `-Action Allow -Profile Private`
  );
}

/** Show the repair command when Windows has an active inbound block rule for
 *  REAPER. A later allow rule cannot override that rule. */
export function FirewallBlocked() {
  // undefined = not checked yet, null = no block, string = blocked exe path
  // (may be "" when the rule carried no App segment).
  const [exe, setExe] = useState<string | null | undefined>(undefined);
  useEffect(() => {
    if (!isWindows) return;
    invoke<string | null>("firewall_block")
      .then((v) => setExe(v ?? null))
      .catch(() => setExe(null));
  }, []);
  return exe === undefined || exe === null ? null : <BlockedCard exe={exe} />;
}

function openFirewallSettings() {
  invoke("open_firewall_settings").catch(() => {});
}

function BlockedCard({ exe }: { exe: string }) {
  const [copied, setCopied] = useState(false);
  // What to do with it stays: PowerShell is opened with this window behind it.
  const [taken, setTaken] = useState(false);
  useEffect(() => {
    if (!copied) return;
    const id = setTimeout(() => setCopied(false), 4000);
    return () => clearTimeout(id);
  }, [copied]);

  const copyFix = async () => {
    try {
      await navigator.clipboard.writeText(firewallFixCommand(exe));
      setCopied(true);
      setTaken(true);
    } catch {
      // Clipboard denied; the settings button still works.
    }
  };

  return (
    <div role="alert" className="flex shrink-0 flex-col gap-2 rounded-xl bg-card p-3">
      <p className="text-[12px] leading-normal text-red-400">{t("fwBlocked")}</p>
      <div className="flex flex-wrap gap-2">
        <Button
          variant="secondary"
          size="sm"
          className="h-7 px-2.5 text-[12px]"
          onClick={openFirewallSettings}
        >
          {t("fwOpenSettings")}
        </Button>
        {exe && (
          <Button variant="ghost" size="sm" className="h-7 px-2.5 text-[12px]" onClick={copyFix}>
            <SwapText value={copied ? "copied" : "copy"}>{t(copied ? "copied" : "fwCopyFix")}</SwapText>
          </Button>
        )}
      </div>
      <div role="status" className="contents">
        {taken && <p className="text-[12px] leading-normal text-pretty text-muted-foreground">{t("fwFixCopied")}</p>}
      </div>
    </div>
  );
}

/** What Windows does with connections to REAPER: `block` is the program a rule
 *  blocks (see FirewallBlocked). */
type Firewall = { allowed: boolean; block: string | null };

/** The last answer, so the notice is in place from the start on the next screen
 *  instead of pushing its content around a moment later. */
let lastFirewall: Firewall | undefined;

/** Asked again every few seconds until Windows lets REAPER accept connections
 *  (the prompt was answered with "Allow"), because REAPER's first start raises
 *  the prompt while this screen is up. undefined while the first check runs. */
function useFirewall(): Firewall | undefined {
  const [now, setNow] = useState(lastFirewall);
  const done = !isWindows || now?.allowed;
  useEffect(() => {
    if (done) return;
    let live = true;
    const check = async () => {
      const [allowed, block] = await Promise.all([
        invoke<boolean>("firewall_allowed").catch(() => false),
        invoke<string | null>("firewall_block").catch(() => null),
      ]);
      lastFirewall = { allowed: allowed === true, block: block ?? null };
      if (live) setNow(lastFirewall);
    };
    if (!lastFirewall) void check();
    const id = setInterval(check, 5000);
    return () => {
      live = false;
      clearInterval(id);
    };
  }, [done]);
  return now;
}

const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;
/** Clips what is folding away, but not the rings around what is in it. */
const CLIP = { clipPath: "inset(0 -6px -4px)" };

/** Two sentences about the prompt. How to undo a dismissed one waits behind the
 *  "Closed the prompt already?" link. When a rule blocks REAPER, that is said
 *  instead: no prompt will come. */
export function FirewallNotice({
  dismissible = false,
  className,
}: {
  dismissible?: boolean;
  className?: string;
}) {
  const [acked, setAcked] = useState(
    () => dismissible && localStorage.getItem(ACK_KEY) === "1",
  );
  const [showRecover, setShowRecover] = useState(false);
  // Nothing to warn about once the prompt was answered with "Allow"; hidden
  // while that is still being checked so it can't flash in and out.
  const firewall = useFirewall();
  const blocked = firewall?.block ?? null;
  const show = isWindows && !!firewall && !firewall.allowed && (blocked !== null || !acked);

  const ack = () => {
    localStorage.setItem(ACK_KEY, "1");
    setAcked(true);
  };

  return (
    // Folds away when acknowledged or when the prompt gets answered while the
    // notice is on screen; appears without motion.
    <AnimatePresence>
      {show && (
        <motion.div
          key="firewall"
          initial={false}
          exit={{ height: 0, opacity: 0 }}
          transition={FOLD}
          style={CLIP}
        >
          {blocked !== null ? (
            <div className={cn("text-left", className)}>
              <BlockedCard exe={blocked} />
            </div>
          ) : (
            // Margins instead of a flex gap: the recovery text must bring its own
            // spacing with it as it unfolds, not before.
            <div className={cn("flex flex-col items-center text-center", className)}>
              <p className="text-[12px] leading-normal text-balance text-foreground/65">{t("firewallBody")}</p>
              <div className="mt-1.5 flex flex-wrap justify-center gap-x-3">
                {dismissible && (
                  <QuietButton className="font-semibold text-foreground" onClick={ack}>
                    {t("firewallGotIt")}
                  </QuietButton>
                )}
                <QuietButton aria-expanded={showRecover} onClick={() => setShowRecover((v) => !v)}>
                  {t("firewallAlreadyDismissed")}
                </QuietButton>
              </div>
              <AnimatePresence initial={false}>
                {showRecover && (
                  <motion.div
                    key="recover"
                    initial={{ height: 0, opacity: 0 }}
                    animate={{ height: "auto", opacity: 1 }}
                    exit={{ height: 0, opacity: 0 }}
                    transition={FOLD}
                    style={CLIP}
                  >
                    <p className="pt-1.5 text-[12px] leading-normal text-balance text-muted-foreground">
                      {t("firewallRecover")}
                    </p>
                    <Button
                      variant="secondary"
                      size="sm"
                      className="mt-2.5 h-7 px-2.5 text-[12px]"
                      onClick={openFirewallSettings}
                    >
                      {t("fwOpenSettings")}
                    </Button>
                  </motion.div>
                )}
              </AnimatePresence>
            </div>
          )}
        </motion.div>
      )}
    </AnimatePresence>
  );
}
