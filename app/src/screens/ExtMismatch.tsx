import { useState } from "react";
import { PicturePage } from "@/components/PicturePage";
import { t } from "@/lib/i18n";
import { installExtension, refreshStatus, useReaperStatus } from "@/lib/install";
import { showReaper } from "@/lib/reaper";
import { checkForUpdate, restartToUpdate, useUpdate } from "@/lib/updater";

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
  return skew === "older" ? <OldExtension reaperLoadedInstalled={reaperLoadedInstalled} /> : <OldApp />;
}

function OldExtension({ reaperLoadedInstalled }: { reaperLoadedInstalled: boolean }) {
  const status = useReaperStatus();
  const [installing, setInstalling] = useState(false);
  const [error, setError] = useState("");
  if (status?.upToDate && reaperLoadedInstalled) {
    return (
      <PicturePage
        phase="restart"
        warn
        title={t("extBundledOldTitle")}
        body={import.meta.env.DEV ? t("extBundledOldDevBody") : t("extBundledOldBody")}
      />
    );
  }
  // The app installs its copy at launch; if that didn't land (an unusual
  // REAPER folder, permissions), a restart alone would load the old one.
  if (status && !status.upToDate) {
    return (
      <PicturePage
        phase="install"
        title={t("installExtTitle")}
        body={t("extOldInstallBody")}
        note={error && <span className="text-destructive">{error}</span>}
        action={{
          label: installing ? t("installing") : t("installExtension"),
          disabled: installing,
          act: () => {
            setInstalling(true);
            setError("");
            installExtension()
              .catch((e) => setError(String(e)))
              .finally(() => {
                setInstalling(false);
                refreshStatus();
              });
          },
        }}
      />
    );
  }
  // Closing REAPER leads to the waiting screen, which can open it again.
  return (
    <PicturePage
      phase="restart"
      warn
      title={t("restartReaperStep")}
      body={t("extOldBody")}
      action={{ label: t("reaperBusyShow"), act: showReaper }}
    />
  );
}

function OldApp() {
  const update = useUpdate();
  // The outcome line only answers a check made here, not one from launch.
  const [checked, setChecked] = useState(false);
  const ready = update.phase === "ready" && update.can_restart;
  return (
    <PicturePage
      phase="install"
      title={t("appOldTitle")}
      body={t("appOldBody")}
      note={
        checked &&
        (update.phase === "failed" ? (
          <span className="text-amber-500">{t("updateCheckFailed")}</span>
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
