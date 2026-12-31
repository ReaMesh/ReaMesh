import { useEffect, useState } from "react";
import { AnimatePresence, motion } from "motion/react";
import { listen } from "@tauri-apps/api/event";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { Toaster } from "@/components/ui/sonner";
import { Settings } from "@/screens/Settings";
import { Credits } from "@/screens/Credits";
import { JoinedProjects } from "@/screens/JoinedProjects";
import { WhatsNew } from "@/screens/WhatsNew";
import { startScanning } from "@/lib/connection";
import { enterScreen } from "@/lib/focus";
import { t, useLang } from "@/lib/i18n";
import { loadReaperPath, refreshStatus } from "@/lib/install";

// The macOS Settings window (ReaMesh → Settings…, Cmd+,): the same screen
// Windows shows inside the main window, in a window of its own. It keeps its
// own control connections (the extension version, the diagnostics and the
// profile need them) and follows the other windows' changes through the
// backend's events, like they follow its own.
startScanning();
loadReaperPath().then(refreshStatus);

type Sub = "credits" | "joined" | "news" | null;

export function SettingsWindow() {
  useLang(); // re-render the whole tree when the language changes
  const [sub, setSub] = useState<Sub>(null);

  // Hidden until the first frame is up (no blank flash), like the main window.
  useEffect(() => {
    const id = setTimeout(() => {
      try {
        const win = getCurrentWindow();
        win.show().catch(() => {});
        win.setFocus().catch(() => {});
      } catch {
        // Not running inside Tauri.
      }
    }, 0);
    return () => clearTimeout(id);
  }, []);

  useEffect(() => {
    const uns = [
      // The main window asked for a topic (lib/settingsTab.ts): show it, not
      // the sub-screen that was left open.
      listen("settings-tab", () => setSub(null)),
      // Installed from the main window: the REAPER topic says so at once.
      listen("extension-installed", () => refreshStatus()),
    ];
    return () => uns.forEach((un) => un.then((f) => f()));
  }, []);

  let screen: { key: string; node: React.ReactNode };
  if (sub === "credits") {
    screen = { key: "credits", node: <Credits onBack={() => setSub(null)} /> };
  } else if (sub === "joined") {
    screen = { key: "joined", node: <JoinedProjects onBack={() => setSub(null)} /> };
  } else if (sub === "news") {
    screen = { key: "news", node: <WhatsNew onBack={() => setSub(null)} /> };
  } else {
    screen = {
      key: "settings",
      node: (
        <Settings
          onOpenCredits={() => setSub("credits")}
          onOpenJoined={() => setSub("joined")}
          onOpenNews={() => setSub("news")}
        />
      ),
    };
  }

  const Title = sub ? "div" : "h1";
  return (
    <div className="relative flex h-full flex-col">
      {/* The traffic lights sit over the left end (titleBarStyle Overlay). */}
      <header data-tauri-drag-region className="relative flex h-11 shrink-0 items-center bg-background/80">
        {/* A screen opened from here brings its own heading. */}
        <Title className="pointer-events-none absolute inset-0 grid place-items-center text-[13px] font-semibold text-foreground/80 select-none">
          {t("settings")}
        </Title>
      </header>
      <AnimatePresence mode="wait">
        <motion.main
          key={screen.key}
          ref={enterScreen}
          tabIndex={-1}
          className="flex min-h-0 flex-1 flex-col outline-none"
          initial={{ opacity: 0, y: 6 }}
          animate={{ opacity: 1, y: 0 }}
          exit={{ opacity: 0, y: -6 }}
          transition={{ duration: 0.18, ease: "easeOut" }}
        >
          {screen.node}
        </motion.main>
      </AnimatePresence>
      <Toaster />
    </div>
  );
}
