import { memo, useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import {
  AnimatePresence,
  animate,
  motion,
  useMotionValue,
  useReducedMotion,
  useSpring,
  useTransform,
  type MotionValue,
  type Transition,
} from "motion/react";
import { createLucideIcon } from "lucide-react";
import { isLight } from "@/lib/colors";
import { isMac } from "@/lib/platform";
import { initials } from "@/lib/types";
import { cn } from "@/lib/utils";

// The small project in the app's pictures: tracks with waveforms, REAPER's window
// around it, and what ReaMesh adds to it. People's pointers, their name tags, the boxes around
// items and the notes under them look as they do in REAPER (Style in extension/src/cursor_overlay_mac.mm).

export const BAR = 20;
export const BARS = 17;
export const PANEL = 68;
export const RULER = 20;
export const ROW = 48;
export const ITEM = ROW - 8;
export const TRACKS = ["Drums", "Guitar", "Bass", "Vox", "Keys", "Pad", "Choir", "FX", "Room"];
export const W = PANEL + BARS * BAR;
export const H = RULER + TRACKS.length * ROW;

export const atBar = (bar: number) => PANEL + bar * BAR;
export const rowTop = (row: number) => RULER + row * ROW + (ROW - ITEM) / 2;

/* ---------- waveforms ---------- */

export type Sound = "drums" | "bass" | "guitar" | "vox";

/** Repeatable noise, so the picture is the same at every launch. */
function noise(seed: number) {
  let s = seed;
  return () => (s = (s * 16807) % 2147483647) / 2147483647;
}

const HITS = [
  // Position in the bar, level, decay in bars.
  [0, 0.96, 0.1],
  [0.25, 0.3, 0.04],
  [0.5, 0.82, 0.15],
  [0.75, 0.34, 0.05],
];
const BASS_NOTES = [0, 0.7, 1, 1.5, 1.75, 2];
const SYLLABLES = [
  // Start, length, level, over four bars.
  [0.1, 0.42, 0.55],
  [0.5, 0.3, 0.8],
  [0.84, 0.5, 0.62],
  [1.6, 0.28, 0.5],
  [1.9, 0.66, 0.92],
  [2.6, 0.34, 0.45],
  [3.05, 0.6, 0.6],
];

/** How loud `sound` is `t` bars into its item, 0 to 1. */
function level(sound: Sound, t: number): number {
  switch (sound) {
    case "drums": {
      let a = 0.05;
      for (const bar of [Math.floor(t) - 1, Math.floor(t)])
        for (const [at, amp, decay] of HITS) {
          const since = t - bar - at;
          if (since >= 0) a = Math.max(a, amp * Math.exp(-since / decay));
        }
      return a;
    }
    case "bass": {
      const p = t % 2;
      const n = BASS_NOTES.findIndex((b, i) => p >= b && p < (BASS_NOTES[i + 1] ?? 2));
      const since = p - BASS_NOTES[n];
      const left = BASS_NOTES[n + 1] - p;
      return left < 0.07 ? 0.08 : 0.46 + 0.34 * Math.exp(-since / 0.12);
    }
    case "guitar": {
      const strum = Math.floor(t * 2);
      return [0.9, 0.5, 0.74, 0.58][strum % 4] * (0.25 + 0.75 * Math.exp(-(t * 2 - strum) / 0.55));
    }
    case "vox": {
      const p = t % 4;
      const s = SYLLABLES.find(([at, len]) => p >= at && p < at + len);
      return s ? s[2] * Math.pow(Math.sin((Math.PI * (p - s[0])) / s[1]), 0.55) : 0.02;
    }
  }
}

function wavePath(sound: Sound, w: number, seed: number): string {
  const rnd = noise(seed);
  const mid = ITEM / 2;
  const top: string[] = [];
  const bottom: string[] = [];
  for (let x = 0; x <= w; x++) {
    const a = level(sound, x / BAR) * (mid - 3);
    top.push(`${x} ${(mid - Math.max(0.3, a * (0.72 + 0.28 * rnd()))).toFixed(1)}`);
    bottom.push(`${x} ${(mid + Math.max(0.3, a * (0.72 + 0.28 * rnd()))).toFixed(1)}`);
  }
  return `M${top.join("L")}L${bottom.reverse().join("L")}Z`;
}

/** Chords and a melody as a MIDI item shows them: [start bar, length, pitch]. */
function notesPath(w: number, seed: number): string {
  const rnd = noise(seed);
  let d = "";
  const note = (x: number, len: number, y: number) => {
    const end = Math.min(x + len, w - 2);
    if (end > x) d += `M${x.toFixed(1)} ${y}H${end.toFixed(1)}`;
  };
  for (let bar = 0; bar * BAR < w; bar += 2) {
    const base = 26 + Math.round(rnd() * 5);
    for (const up of [0, 5, 9]) note(bar * BAR + 2, BAR * 2 - 4, base - up);
    for (let i = 0; i < 4; i++) note(bar * BAR + 2 + i * (BAR / 2), 4 + rnd() * 5, 6 + Math.round(rnd() * 3) * 3);
  }
  return d;
}

/* ---------- the project ---------- */

export const Item = memo(function Item({
  row,
  from,
  bars,
  sound,
  seed,
}: {
  row: number;
  from: number;
  bars: number;
  sound: Sound | "midi";
  seed: number;
}) {
  const w = bars * BAR - 1;
  return (
    <svg
      width={w}
      height={ITEM}
      viewBox={`0 0 ${w} ${ITEM}`}
      className="absolute rounded-[3px] bg-[#292930]"
      style={{ left: atBar(from), top: rowTop(row) }}
    >
      {sound === "midi" ? (
        <path d={notesPath(w, seed)} fill="none" stroke="#7a7a87" strokeWidth={1.6} />
      ) : (
        <path d={wavePath(sound, w, seed)} fill="#6d6d79" />
      )}
    </svg>
  );
});

export const Tracks = memo(function Tracks() {
  return (
    <>
      <Item row={0} from={0} bars={8} sound="drums" seed={11} />
      <Item row={0} from={8} bars={9} sound="drums" seed={23} />
      <Item row={1} from={12} bars={5} sound="guitar" seed={37} />
      <Item row={2} from={0} bars={6} sound="bass" seed={41} />
      <Item row={2} from={6} bars={6} sound="bass" seed={59} />
      <Item row={2} from={12} bars={5} sound="bass" seed={67} />
      <Item row={3} from={2} bars={4} sound="vox" seed={71} />
      <Item row={4} from={0} bars={6} sound="midi" seed={83} />
      <Item row={4} from={8} bars={9} sound="midi" seed={97} />
      <Item row={5} from={4} bars={13} sound="midi" seed={103} />
      <Item row={6} from={3} bars={5} sound="vox" seed={109} />
      <Item row={6} from={11} bars={6} sound="vox" seed={113} />
      <Item row={7} from={7} bars={4} sound="guitar" seed={127} />
      <Item row={8} from={0} bars={17} sound="drums" seed={131} />
    </>
  );
});

/** All of it: the tracks, and what Ben and Lena do in the setup finished. */
export const Arrangement = memo(function Arrangement() {
  return (
    <>
      <Tracks />
      <Item row={1} from={6} bars={5} sound="guitar" seed={31} />
      <Item row={3} from={7} bars={7} sound="vox" seed={79} />
    </>
  );
});

/** What has arrived. Two boxes slide against each other: the edge moves and
 *  nothing is drawn again. */
export function Arrived({ edge }: { edge: MotionValue<number> }) {
  const cut = useTransform(edge, (x) => x - W);
  const back = useTransform(edge, (x) => W - x);
  return (
    <motion.div className="absolute inset-0 overflow-hidden will-change-transform" style={{ x: cut }}>
      <motion.div className="absolute inset-0 will-change-transform" style={{ x: back }}>
        <Arrangement />
      </motion.div>
    </motion.div>
  );
}

export const Grid = memo(function Grid() {
  const bars = Array.from({ length: BARS }, (_, i) => i);
  return (
    <svg width={W} height={H} className="absolute inset-0">
      <rect x={PANEL} y={0} width={W - PANEL} height={RULER} fill="#1b1b20" />
      <rect x={0} y={0} width={PANEL} height={H} fill="#1b1b20" />
      {bars.map((b) => (
        <line
          key={b}
          x1={atBar(b)}
          x2={atBar(b)}
          y1={b % 4 ? RULER : 0}
          y2={H}
          stroke="#fff"
          strokeOpacity={b % 4 ? 0.022 : 0.05}
        />
      ))}
      {bars
        .filter((b) => b % 4 === 0)
        .map((b) => (
          <text key={b} x={atBar(b) + 4} y={13} fontSize={9} fill="#7d7d88" className="tabular-nums">
            {b + 1}
          </text>
        ))}
      {TRACKS.map((_, i) => (
        <line key={i} x1={0} x2={W} y1={RULER + i * ROW} y2={RULER + i * ROW} stroke="#fff" strokeOpacity={0.055} />
      ))}
    </svg>
  );
});

/** The track panel. `armed` is the track someone records on. */
export function Panel({ armed, names = true }: { armed?: number; names?: boolean }) {
  return (
    <>
      {TRACKS.map((name, i) => (
        <div
          key={name}
          className="absolute left-0 flex items-center justify-between pr-2 pl-2.5"
          style={{ top: RULER + i * ROW, width: PANEL, height: ROW }}
        >
          <span className="text-[10px] font-medium text-foreground/60">{names && name}</span>
          <span
            className={cn(
              "size-[9px] rounded-full border-[1.5px] transition-colors duration-150",
              i === armed
                ? "border-[#ff5a52] bg-[#ff5a52]"
                : "border-foreground/25 bg-transparent",
            )}
          />
        </div>
      ))}
    </>
  );
}

/* ---------- REAPER's window ---------- */

export const STRIP = 24;
/** Seen from outside it shows fewer tracks, so it stays wide. */
export const WINDOW_H = RULER + 6 * ROW;

const CAMERA = { type: "spring", stiffness: 130, damping: 23, mass: 0.9 } as const;
export const CAMERA_MS = 900;

/** `value` once it has stood for `ms`; the one before until then. */
export function useSettled<T>(value: T, ms: number): T {
  const [settled, setSettled] = useState(value);
  useEffect(() => {
    const id = setTimeout(() => setSettled(value), ms);
    return () => clearTimeout(id);
  }, [value, ms]);
  return settled;
}

/** How the picture gets to where it is now: it travels from one view to the next,
 *  as from inside the project to the whole window, and follows a resized page at
 *  once. */
export function useCameraMove(view: boolean | string): Transition {
  return useSettled(view, CAMERA_MS) === view ? { duration: 0 } : CAMERA;
}

/** The window with the project in it. Its strip lies above the project, so from
 *  `inside` only the project shows. */
export function ReaperWindow({
  inside,
  move,
  there = true,
  dim = false,
  children,
}: {
  inside: boolean;
  /** From useCameraMove. */
  move: Transition;
  /** Not while REAPER is closed. */
  there?: boolean;
  /** Steps back behind what lies on top of it. */
  dim?: boolean;
  children: ReactNode;
}) {
  return (
    <motion.div
      className="absolute overflow-hidden rounded-[12px] bg-card"
      style={{ left: 0, top: -STRIP, width: W }}
      initial={false}
      animate={{
        height: (inside ? H : WINDOW_H) + STRIP,
        opacity: there ? 1 : 0,
        scale: there ? 1 : 0.95,
      }}
      transition={{ height: move, opacity: { duration: 0.28 }, scale: { duration: 0.4, ease: [0.16, 1, 0.3, 1] } }}
    >
      <div className="relative flex items-center justify-center bg-[#26262c]" style={{ height: STRIP }}>
        <span className="text-[11px] font-medium text-foreground/60">REAPER</span>
        <span className={cn("absolute flex gap-[5px]", isMac ? "left-2.5" : "right-2.5")}>
          {[0, 1, 2].map((i) => (
            <span key={i} className="size-[8px] rounded-full bg-foreground/20" />
          ))}
        </span>
      </div>
      <motion.div
        className="absolute inset-x-0"
        style={{ top: STRIP, height: H }}
        initial={false}
        animate={{ opacity: dim ? 0.5 : 1 }}
        transition={{ duration: 0.4 }}
      >
        {children}
      </motion.div>
      <span
        className={cn(
          "pointer-events-none absolute inset-0 rounded-[12px] shadow-[inset_0_0_0_1px_rgb(255_255_255/0.1)] transition-opacity duration-300",
          inside && "opacity-0",
        )}
      />
    </motion.div>
  );
}

/* ---------- people ---------- */

export type Pt = { x: number; y: number };

// Each with a second colour, for when you have the first one.
const BEN = ["#7ed27e", "#6aa6f0"];
const LENA = ["#e87ec8", "#f0a05a"];
const other = ([first, second]: string[], mine: string) => (first === mine ? second : first);

/** The colours of the two who share the project with you. */
export const companions = (mine: string) => ({ ben: other(BEN, mine), lena: other(LENA, mine) });

/** What they are called: their initials stand next to yours, so never the same. */
export const companionNames = (mine: string) => {
  const own = initials(mine);
  return { ben: own === "B" ? "Tom" : "Ben", lena: own === "L" ? "Mia" : "Lena" };
};

/** The pointer the extension draws (tools/cursor_glyphs.ts), tip at 0,0. */
const POINTER =
  "M1.69-.37A1.6 1.6 0 0 0-.37 1.69L4.19 14A1.8 1.8 0 0 0 7.55 14.04L9 10.35A2.4 2.4 0 0 1 10.35 9L14.04 7.55A1.8 1.8 0 0 0 14 4.19Z";

/** The same pointer as a line icon: the line is its white edge. */
export const PointerIcon = createLucideIcon({
  name: "peer-pointer",
  size: 24,
  node: [
    [
      "path",
      {
        d: "M3.04 6.55A2.73 2.73 0 0 1 6.55 3.04L19.8 7.95A2.94 2.94 0 0 1 19.86 13.45L15.9 15.01A1.57 1.57 0 0 0 15.01 15.9L13.45 19.86A2.94 2.94 0 0 1 7.95 19.8Z",
        key: "pointer",
      },
    ],
  ],
});

export const GLIDE: Transition = { type: "spring", stiffness: 70, damping: 15, mass: 0.9 };
const TRAIL = { stiffness: 480, damping: 42 };
/** The tag's place right of the pointer (its left-[12px]). */
const TAG_X = 12;

/** A pointer with its name tag, wherever `x` and `y` are. */
export function Pointer({
  name,
  color,
  x,
  y,
  down = false,
  dim = false,
  end = Infinity,
  trail = TRAIL,
}: {
  name: string;
  color: string;
  x: MotionValue<number>;
  y: MotionValue<number>;
  down?: boolean;
  dim?: boolean;
  /** Where the picture ends: the tag stays left of it. */
  end?: number;
  /** How the tag follows the pointer. */
  trail?: typeof TRAIL;
}) {
  // The tag hangs on a softer spring, so it trails the pointer a little.
  const tagX = useSpring(x, trail);
  const tagY = useSpring(y, trail);
  const tag = useRef<HTMLSpanElement>(null);
  const tagW = useMotionValue(0);
  useLayoutEffect(() => tagW.set(tag.current?.offsetWidth ?? 0), [name, tagW]);
  const hangX = useTransform(() => Math.min(tagX.get(), end - TAG_X - tagW.get()));
  return (
    <motion.div
      className="absolute top-0 left-0"
      initial={{ opacity: 0 }}
      animate={{ opacity: dim ? 0.45 : 1 }}
      exit={{ opacity: 0 }}
      transition={{ duration: 0.25, ease: "easeOut" }}
    >
      <motion.div className="absolute" style={{ x, y }}>
        <AnimatePresence>
          {down && (
            <motion.span
              key="ripple"
              className="absolute -top-[9px] -left-[9px] size-[18px] rounded-full border-[1.5px]"
              style={{ borderColor: color }}
              initial={{ scale: 0.3, opacity: 0.7 }}
              animate={{ scale: 1.8, opacity: 0 }}
              transition={{ duration: 0.5, ease: "easeOut" }}
            />
          )}
        </AnimatePresence>
        <motion.svg
          width={22}
          height={22}
          viewBox="-3 -3 22 22"
          className="absolute -top-[3px] -left-[3px] drop-shadow-[0_1px_2px_rgb(0_0_0/0.4)]"
          style={{ transformOrigin: "3px 3px" }}
          initial={{ scale: 0.8 }}
          animate={{ scale: down ? 0.86 : 1 }}
          transition={{ duration: 0.12 }}
        >
          <path d={POINTER} fill="#fff" stroke="#fff" strokeWidth={3.5} strokeLinejoin="round" />
          <path d={POINTER} className="transition-[fill] duration-200" style={{ fill: color }} />
        </motion.svg>
      </motion.div>
      <motion.span
        ref={tag}
        className="absolute top-[14px] left-[12px] h-[18px] max-w-[132px] truncate rounded-full px-[7px] text-[11px] leading-[18px] font-semibold whitespace-nowrap shadow-[0_1px_3px_rgb(0_0_0/0.35)] transition-colors duration-200"
        style={{ x: hangX, y: tagY, backgroundColor: color, color: isLight(color) === false ? "#fff" : "#1a1a1a" }}
      >
        {name}
      </motion.span>
    </motion.div>
  );
}

/** Someone else: glides from target to target. */
export function Peer({
  from,
  to,
  move = GLIDE,
  ...look
}: {
  name: string;
  color: string;
  /** Where the pointer comes from when it appears. */
  from: Pt;
  to: Pt;
  move?: Transition;
  down?: boolean;
  dim?: boolean;
}) {
  const reduce = useReducedMotion();
  const x = useMotionValue(reduce ? to.x : from.x);
  const y = useMotionValue(reduce ? to.y : from.y);
  useEffect(() => {
    if (reduce) {
      x.jump(to.x);
      y.jump(to.y);
      return;
    }
    const runs = [animate(x, to.x, move), animate(y, to.y, move)];
    return () => runs.forEach((r) => r.stop());
    // `move` belongs to the target it came with.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [to.x, to.y, reduce]);
  return <Pointer {...look} x={x} y={y} />;
}

export function Box({
  x,
  y,
  w,
  color,
  dashed,
  fill = 0,
}: {
  x: number;
  y: number;
  w: number;
  color: string;
  dashed?: boolean;
  fill?: number;
}) {
  return (
    <svg className="absolute overflow-visible" width={w} height={ITEM} style={{ left: x, top: y }}>
      <rect
        x={0.75}
        y={0.75}
        width={w - 1.5}
        height={ITEM - 1.5}
        rx={3}
        fill={color}
        fillOpacity={fill}
        stroke={color}
        strokeWidth={1.5}
        strokeDasharray={dashed ? "5 4" : undefined}
      />
    </svg>
  );
}

/** `hex` mixed with white, as a note's paper is. */
function paper(hex: string): string {
  const v = parseInt(hex.slice(1), 16);
  const mixed = [16, 8, 0].map((shift) => {
    const c = (v >> shift) & 255;
    return Math.round(c + (255 - c) * 0.58);
  });
  return `rgb(${mixed.join(" ")})`;
}

/** A note, hanging from the lower edge of an item. */
export function Slip({ x, y, color, children }: { x: number; y: number; color: string; children: string }) {
  return (
    <span
      className="absolute rounded-b-[5px] px-2 pt-[3px] pb-1 text-[11px] leading-[13px] font-medium whitespace-nowrap text-[#1c1c20] shadow-[0_2px_5px_rgb(0_0_0/0.38)] transition-colors duration-200"
      style={{ left: x, top: y, backgroundColor: paper(color) }}
    >
      {children}
    </span>
  );
}

export function useSize() {
  const ref = useRef<HTMLDivElement>(null);
  const [size, setSize] = useState({ w: 420, h: 340 });
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return;
    const read = () => setSize({ w: el.clientWidth, h: el.clientHeight });
    read();
    const ro = new ResizeObserver(read);
    ro.observe(el);
    return () => ro.disconnect();
  }, []);
  return [ref, size] as const;
}
