import { useEffect, useRef, useState } from "react";
import { resolveLang } from "./i18n";

/** Compact human-readable byte size ("412 MB", "1.30 GB"), locale-formatted. */
export function formatBytes(n: number, lang = resolveLang()): string {
  const fmt = (v: number, unit: string, digits: number) =>
    `${v.toLocaleString(lang, {
      minimumFractionDigits: digits,
      maximumFractionDigits: digits,
    })} ${unit}`;
  if (n >= 1e9) return fmt(n / 1e9, "GB", 2);
  if (n >= 1e6) return fmt(n / 1e6, "MB", 0);
  if (n >= 1e3) return fmt(n / 1e3, "kB", 0);
  return fmt(n, "B", 0);
}

/** A share from 0 to 1 the way the language writes it ("46 %", "46%"). It rounds
 *  down, so 100 % means done. */
export function formatPercent(share: number, lang = resolveLang()): string {
  // 0.29 * 100 = 28.999999999999996, thanks floats
  const whole = Math.floor(Math.min(1, Math.max(0, share)) * 100 + 1e-6) / 100;
  return whole.toLocaleString(lang, { style: "percent" });
}

/** The time left as it is said: seconds up to 90, minutes up to 90, then hours to
 *  the half. Null while there is nothing to go by. */
export function timeLeft(bytes: number, rate: number): { unit: "s" | "min" | "h"; n: number } | null {
  if (rate <= 0 || bytes <= 0) return null;
  const s = bytes / rate;
  if (s < 90) return { unit: "s", n: Math.max(1, Math.round(s)) };
  if (s < 90 * 60) return { unit: "min", n: Math.round(s / 60) };
  return { unit: "h", n: Math.round(s / 1800) / 2 };
}

/** A path with the user's home folder as "~" (macOS and Linux). */
export function tildePath(path: string): string {
  return path.replace(/^\/(?:Users(?!\/Shared\/)|home)\/[^/]+(?=\/)/, "~");
}

/** Where a path in one line is cut in two: the end stays readable while the rest
 *  gives way. At a separator, so no folder name is torn apart, unless the last
 *  one alone is too long. */
export function splitPath(path: string, end = 26): [string, string] {
  if (path.length <= end) return ["", path];
  const from = path.length - end;
  const at = path.slice(from, -1).search(/[/\\]/);
  const cut = at < 0 ? from : from + at;
  return [path.slice(0, cut), path.slice(cut)];
}

/** The oldest REAPER the extension works with, mirrored from
 *  `kMinReaperVersion` (extension/src/reamesh.cpp). */
export const MIN_REAPER = "7.12";

/** Sortable key for a REAPER version label. REAPER numbers releases as a
 *  decimal (7.0 < 7.07 < 7.12, 5.11 < 5.111 < 5.12), so the fraction digits are
 *  right-padded to three. Mirrors `reaperVersionKey` in the extension; -1 when
 *  the string doesn't start with a version. */
export function reaperVersionKey(v: string): number {
  const m = /^(\d+)(?:\.(\d{1,3}))?/.exec(v);
  if (!m) return -1;
  return Number(m[1]) * 1000 + Number((m[2] ?? "").padEnd(3, "0"));
}

/** After this much silence, report a stall and hide the ETA.
 *  The network timeout is longer than the UI's stall threshold. */
export const STALL_AFTER_MS = 6000;

export interface Transfer {
  /** Smoothed bytes/s. Decays toward 0 while nothing arrives, so it can't sit
   *  frozen at the last optimistic value through an entire stall. */
  rate: number;
  /** True once nothing has arrived for `STALL_AFTER_MS`. */
  stalled: boolean;
}

/** Smooth byte-counter deltas with an EMA. A timer decays the rate during
 *  stalls even when the counter stops changing. The first update after the
 *  manifest establishes the baseline, since it includes reused files that
 *  were never transferred over the network. */
export function useTransfer(done: number, total: number): Transfer {
  const ref = useRef({ last: 0, at: 0, ema: 0, seenTotal: false });
  const [state, setState] = useState<Transfer>({ rate: 0, stalled: false });

  useEffect(() => {
    const now = performance.now();
    const r = ref.current;

    // New (or restarted) download: rebaseline and report nothing yet.
    if (r.at === 0 || done < r.last) {
      ref.current = { last: done, at: now, ema: 0, seenTotal: total > 0 };
      setState({ rate: 0, stalled: false });
      return;
    }
    // The manifest just arrived and brought the deduped/already-present bytes
    // with it: a baseline, not a transfer.
    if (!r.seenTotal && total > 0) {
      r.seenTotal = true;
      r.last = done;
      r.at = now;
      setState({ rate: 0, stalled: false });
      return;
    }
    if (done > r.last) {
      const dt = (now - r.at) / 1000;
      if (dt > 0.05) {
        const inst = (done - r.last) / dt;
        r.ema = r.ema === 0 ? inst : r.ema * 0.8 + inst * 0.2;
        r.last = done;
        r.at = now;
        setState({ rate: r.ema, stalled: false });
      }
    }
  }, [done, total]);

  // Age the last sample even when nothing arrives.
  useEffect(() => {
    const id = setInterval(() => {
      const r = ref.current;
      if (r.at === 0) return;
      const idle = performance.now() - r.at;
      if (idle < STALL_AFTER_MS / 2) return;
      // Decay the rate with a half-life of STALL_AFTER_MS/2; set it to zero
      // and report a stall once the threshold is reached.
      const stalled = idle >= STALL_AFTER_MS;
      r.ema = stalled ? 0 : r.ema * 0.5;
      setState({ rate: r.ema, stalled });
    }, 1000);
    return () => clearInterval(id);
  }, []);

  return state;
}
