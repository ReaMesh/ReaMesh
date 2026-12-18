import { defineConfig } from "vite";
import react from "@vitejs/plugin-react";
import tailwindcss from "@tailwindcss/vite";
import cascadeLayers from "@csstools/postcss-cascade-layers";
import path from "node:path";

// @ts-expect-error process is a nodejs global
const host = process.env.TAURI_DEV_HOST;

/** The oldest webview the bundle has to parse: macOS 11's WebKit (see
 *  `bundle.macOS.minimumSystemVersion`). */
const WEBVIEW_TARGET = "safari14";

/** Splits a declaration's value at its top-level spaces. */
function valueParts(value: string): string[] {
  const parts: string[] = [];
  let depth = 0;
  let part = "";
  for (const ch of value.trim()) {
    if (ch === "(") depth++;
    if (ch === ")") depth--;
    if (depth === 0 && /\s/.test(ch)) {
      if (part) parts.push(part);
      part = "";
    } else {
      part += ch;
    }
  }
  if (part) parts.push(part);
  return parts;
}

/** Writes `padding-inline`, `padding-block`, `margin-inline` and
 *  `margin-block` as the two sides they set. WebKit 14 drops these
 *  shorthands when the value holds a `var()`, and Tailwind's `px-*` /
 *  `py-*` / `mx-*` / `my-*` always do. The interface is laid out left to
 *  right, so inline start is left. */
const physicalSpacing = {
  postcssPlugin: "physical-spacing",
  Declaration(decl: {
    prop: string;
    value: string;
    clone(overrides: { prop: string; value: string }): unknown;
    replaceWith(...nodes: unknown[]): unknown;
  }) {
    const m = /^(padding|margin)-(inline|block)$/.exec(decl.prop);
    if (!m) return;
    const parts = valueParts(decl.value);
    if (parts.length < 1 || parts.length > 2) return;
    const [start, end] = m[2] === "inline" ? ["left", "right"] : ["top", "bottom"];
    decl.replaceWith(
      decl.clone({ prop: `${m[1]}-${start}`, value: parts[0] }),
      decl.clone({ prop: `${m[1]}-${end}`, value: parts[1] ?? parts[0] }),
    );
  },
};

// https://vite.dev/config/
export default defineConfig(async ({ command }) => ({
  plugins: [react(), tailwindcss()],

  resolve: {
    alias: {
      "@": path.resolve(import.meta.dirname, "./src"),
      // The logo and icons live outside the app, in the repo-root proprietary/
      // folder (not GPL); the UI reads them from there at build time.
      "@proprietary": path.resolve(import.meta.dirname, "../proprietary"),
    },
  },

  // The app runs in the system webview, and on macOS that is the WebKit of
  // the macOS version, not of the installed Safari: macOS 11 has Safari 14's,
  // macOS 12 Safari 15's. Vite's default target (Safari 16.4) leaves newer
  // syntax from dependencies as it is, and one class static block is a syntax
  // error there that takes the main window's whole chunk with it.
  build: {
    target: WEBVIEW_TARGET,
  },

  // Tailwind puts every rule into a cascade layer, and WebKit before 15.4
  // (macOS 11, and 12 up to 12.2) drops layered rules altogether: the app
  // came up unstyled there. The built stylesheet has the layers' order
  // written into the selectors instead. Builds only: the dev server is only
  // ever opened in a current webview.
  css: {
    postcss: {
      plugins: command === "build" ? [cascadeLayers(), physicalSpacing] : [],
    },
  },

  // Vite options tailored for Tauri development and only applied in `tauri dev` or `tauri build`
  //
  // 1. prevent Vite from obscuring rust errors
  clearScreen: false,
  // 2. tauri expects a fixed port, fail if that port is not available
  server: {
    port: 1420,
    strictPort: true,
    host: host || false,
    hmr: host
      ? {
          protocol: "ws",
          host,
          port: 1421,
        }
      : undefined,
    watch: {
      // 3. tell Vite to ignore watching `src-tauri`
      ignored: ["**/src-tauri/**"],
    },
    // 4. let the dev server read the repo-root proprietary/ folder
    fs: {
      allow: [import.meta.dirname, path.resolve(import.meta.dirname, "../proprietary")],
    },
  },
}));
