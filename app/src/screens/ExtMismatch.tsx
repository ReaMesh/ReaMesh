import { useState } from "react";
import { openUrl } from "@tauri-apps/plugin-opener";
import { ExternalLink } from "lucide-react";
import { PicturePage } from "@/components/PicturePage";
import { QuietButton } from "@/components/QuietButton";
import { t } from "@/lib/i18n";
import { installError, installExtension, refreshStatus, useReaperStatus } from "@/lib/install";
import { openSettings } from "@/lib/settingsTab";
import { showReaper } from "@/lib/reaper";
import { REPO_URL } from "@/lib/starAsk";
import { checkForUpdate, restartToUpdate, useUpdate, updateFailedKey } from "@/lib/updater";

// The REAPER that answered runs an extension from another build (its `proto`
// or its version differs from ours). App and extension release together, so
// instead of driving a mismatched pair this screen replaces the lobby until
// they match: usually REAPER still has the previous extension loaded after an
// app update, sometimes the app is the older half.
//
// `reaperLoadedInstalled`: REAPER started after the installed copy was put in
// place, so it already runs that copy. If that copy is also this app's own
// (up to date) and still older, the app bundles a stale extension and a
// restart would only load the same file again.
export function ExtMismatch({
  skew,
  reaperLoadedInstalled,
}: {
  skew: "newer" | "older";
  reaperLoadedInstalled: boolean;
}) {
  return skew === "older" ? (
    <OldExtension reaperLoadedInstalled={reaperLoadedInstalled} />
  ) : (
    <OldApp reaperLoadedInstalled={reaperLoadedInstalled} />
  );
}

/** Puts this app's own extension in place, for the REAPER that runs another one. */
function InstallOwn({ body }: { body: string }) {
  const [installing, setInstalling] = useState(false);
  const [error, setError] = useState("");
  return (
    <PicturePage
      phase="install"
      title={t("installExtTitle")}
      body={body}
      note={
        error && (
          <>
            <p className="text-destructive">{error}</p>
            <QuietButton className="mt-1.5" onClick={() => openSettings("reaper")}>
              {t("reaperFolderCheck")}
            </QuietButton>
          </>
        )
      }
      action={{
        label: installing ? t("installing") : t("installExtension"),
        disabled: installing,
        act: () => {
          setInstalling(true);
          setError("");
          installExtension()
            .catch((e) => setError(installError(e)))
            .finally(() => {
              setInstalling(false);
              refreshStatus();
            });
        },
      }}
    />
  );
}

/** Closing REAPER leads to the waiting screen, which can open it again. */
function RestartReaper({ body }: { body: string }) {
  return (
    <PicturePage
      phase="restart"
      warn
      title={t("restartReaperStep")}
      body={body}
      action={{ label: t("reaperBusyShow"), act: showReaper }}
    />
  );
}

function OldExtension({ reaperLoadedInstalled }: { reaperLoadedInstalled: boolean }) {
  const status = useReaperStatus();
  if (status?.upToDate && reaperLoadedInstalled) {
    return (
      <PicturePage
        phase="restart"
        warn
        title={t("extBundledOldTitle")}
        body={import.meta.env.DEV ? t("extBundledOldDevBody") : t("extBundledOldBody")}
        action={
          import.meta.env.DEV
            ? undefined
            : {
                label: t("extBundledOldGet"),
                icon: <ExternalLink className="size-3.5" aria-hidden="true" />,
                act: () => openUrl(`${REPO_URL}/releases/latest`),
              }
        }
      />
    );
  }
  // The app installs its copy at launch; if that didn't land (an unusual
  // REAPER folder, permissions), a restart alone would load the old one.
  if (status && !status.upToDate) return <InstallOwn body={t("extOldInstallBody")} />;
  return <RestartReaper body={t("extOldBody")} />;
}

function OldApp({ reaperLoadedInstalled }: { reaperLoadedInstalled: boolean }) {
  const update = useUpdate();
  const status = useReaperStatus();
  // The outcome line only answers a check made here, not one from launch.
  const [checked, setChecked] = useState(false);
  const ready = update.phase === "ready" && update.can_restart;
  // No newer app to be had: the extension can go back to this one's, or did already.
  const none = update.phase === "current";
  const own = !!status?.upToDate && !status.preinstalled;
  if (status && !own && none) return <InstallOwn body={t("appOldInstallBody")} />;
  if (own && !reaperLoadedInstalled && (none || update.phase === "failed")) {
    return <RestartReaper body={t("restartReaperBody")} />;
  }
  return (
    <PicturePage
      phase="install"
      title={t("appOldTitle")}
      body={t("appOldBody")}
      note={
        checked &&
        (update.phase === "failed" ? (
          <span className="text-amber-500">{t(updateFailedKey(update))}</span>
        ) : (
          update.phase === "current" && <span className="text-muted-foreground">{t("appOldCurrent")}</span>
        ))
      }
      action={{
        label: ready
          ? t("restartNow")
          : update.phase === "downloading"
            ? t("updateDownloading", { version: update.version })
            : update.phase === "checking"
              ? t("updateChecking")
              : t("appOldCheck"),
        disabled: update.phase === "checking" || update.phase === "downloading",
        act: () => {
          if (ready) {
            restartToUpdate().catch(() => {});
            return;
          }
          setChecked(true);
          checkForUpdate();
        },
      }}
    />
  );
}
