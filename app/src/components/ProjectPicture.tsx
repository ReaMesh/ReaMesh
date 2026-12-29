import { memo, useEffect, useLayoutEffect, useRef, useState, type PointerEvent, type Ref } from "react";
import {
  AnimatePresence,
  animate,
  motion,
  useIsPresent,
  useMotionValue,
  useReducedMotion,
  useSpring,
  useTransform,
  type MotionValue,
  type Transition,
} from "motion/react";
import { RMark } from "@/components/RMark";
import { MARK_H, TILE, TILE_LOOK } from "@/components/ScanSpinner";
import { isMac } from "@/lib/platform";
import type { Profile } from "@/lib/profile";
import { cn } from "@/lib/utils";

// The picture of the first-run setup: a small project, with what ReaMesh really
// adds to it. People's pointers and name tags, the box of someone dragging an
// item, the outline while they edit and the box of a take being recorded look
// as they do in REAPER (Style in extension/src/cursor_overlay_mac.mm).
//
// It starts inside the project. For the connection it steps back until REAPER's
// whole window is visible and shows what is true at that moment: not there yet,
// the R outside it, the R in it, closed. When REAPER starts, the R flies over to
// the waiting screen (ScanSpinner).

export type Phase =
  /** Two people at work. */
  | "welcome"
  /** Your own pointer joins them. */
  | "you"
  /** No REAPER found. */
  | "locate"
  /** REAPER is there, the extension isn't in it yet. */
  | "install"
  /** The extension is in, but this REAPER hasn't loaded it. */
  | "restart"
  /** REAPER is closed. */
  | "open";

const BAR = 20;
const BARS = 17;
const PANEL = 68;
const RULER = 20;
const ROW = 48;
const ITEM = ROW - 8;
const STRIP = 24;
const TRACKS = ["Drums", "Guitar", "Bass", "Vox", "Keys", "Pad", "Choir", "FX", "Room"];
const W = PANEL + BARS * BAR;
const H = RULER + TRACKS.length * ROW;
/** The window seen from outside shows fewer tracks, so it stays wide. */
const WINDOW_H = RULER + 6 * ROW;

const atBar = (bar: number) => PANEL + bar * BAR;
const rowTop = (row: number) => RULER + row * ROW + (ROW - ITEM) / 2;

const EASE_OUT = [0.16, 1, 0.3, 1] as const;
const CAMERA = { type: "spring", stiffness: 130, damping: 23, mass: 0.9 } as const;
const CAMERA_MS = 900;

/* ---------- waveforms ---------- */

type Sound = "drums" | "bass" | "guitar" | "vox";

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

const Item = memo(function Item({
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

const GTR = { row: 1, from: 1, to: 6, bars: 5 };
const TAKE = { row: 3, from: 7, bars: 7 };

const Tracks = memo(function Tracks() {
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

const Grid = memo(function Grid() {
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

function Panel({ recording }: { recording: boolean }) {
  return (
    <>
      {TRACKS.map((name, i) => (
        <div
          key={name}
          className="absolute left-0 flex items-center justify-between pr-2 pl-2.5"
          style={{ top: RULER + i * ROW, width: PANEL, height: ROW }}
        >
          <span className="text-[10px] font-medium text-foreground/60">{name}</span>
          <span
            className={cn(
              "size-[9px] rounded-full border-[1.5px] transition-colors duration-150",
              recording && i === TAKE.row
                ? "border-[#ff5a52] bg-[#ff5a52]"
                : "border-foreground/25 bg-transparent",
            )}
          />
        </div>
      ))}
    </>
  );
}

/* ---------- people ---------- */

type Pt = { x: number; y: number };

/** The pointer the extension draws (tools/cursor_glyphs.ts), tip at 0,0. */
const POINTER =
  "M1.69-.37A1.6 1.6 0 0 0-.37 1.69L4.19 14A1.8 1.8 0 0 0 7.55 14.04L9 10.35A2.4 2.4 0 0 1 10.35 9L14.04 7.55A1.8 1.8 0 0 0 14 4.19Z";

/** Dark text on light colours, by the extension's own rule for its tags. */
function tagInk(hex: string): string {
  const v = parseInt(hex.slice(1), 16);
  const [r, g, b] = [(v >> 16) & 255, (v >> 8) & 255, v & 255];
  return (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255 > 0.62 ? "#1a1a1a" : "#fff";
}

const GLIDE: Transition = { type: "spring", stiffness: 70, damping: 15, mass: 0.9 };
const TRAIL = { stiffness: 480, damping: 42 };

/** A pointer with its name tag, wherever `x` and `y` are. */
function Pointer({
  name,
  color,
  x,
  y,
  down = false,
  dim = false,
}: {
  name: string;
  color: string;
  x: MotionValue<number>;
  y: MotionValue<number>;
  down?: boolean;
  dim?: boolean;
}) {
  // The tag hangs on a softer spring, so it trails the pointer a little.
  const tagX = useSpring(x, TRAIL);
  const tagY = useSpring(y, TRAIL);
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
        className="absolute top-[14px] left-[12px] h-[18px] max-w-[132px] truncate rounded-full px-[7px] text-[11px] leading-[18px] font-semibold whitespace-nowrap shadow-[0_1px_3px_rgb(0_0_0/0.35)] transition-colors duration-200"
        style={{ x: tagX, y: tagY, backgroundColor: color, color: tagInk(color) }}
      >
        {name}
      </motion.span>
    </motion.div>
  );
}

/** Someone else: glides from target to target. */
function Peer({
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

const ME_FROM: Pt = { x: 124, y: 290 };
const ME: Pt = { x: atBar(4) + 6, y: rowTop(2) + 20 };

/** You: resting in the picture until your mouse enters it, then under your
 *  mouse. `at` is where that is, null while it's elsewhere. */
function Me({ at, ...look }: { name: string; color: string; at: Pt | null }) {
  const reduce = useReducedMotion();
  const x = useMotionValue(reduce ? ME.x : ME_FROM.x);
  const y = useMotionValue(reduce ? ME.y : ME_FROM.y);
  // What is left of the way to the mouse, so the pointer catches up with it
  // and then moves exactly as it does.
  const lagX = useMotionValue(0);
  const lagY = useMotionValue(0);
  const atX = useTransform(() => x.get() + lagX.get());
  const atY = useTransform(() => y.get() + lagY.get());
  const followed = useRef(false);
  useLayoutEffect(() => {
    if (at) {
      if (!followed.current) {
        followed.current = true;
        lagX.set(x.get() - at.x);
        lagY.set(y.get() - at.y);
        for (const lag of [lagX, lagY]) animate(lag, 0, { duration: reduce ? 0 : 0.28, ease: EASE_OUT });
      }
      x.set(at.x);
      y.set(at.y);
      return;
    }
    followed.current = false;
    const move = reduce ? { duration: 0 } : GLIDE;
    const runs = [animate(x, ME.x, move), animate(y, ME.y, move)];
    return () => runs.forEach((r) => r.stop());
  }, [at, reduce, x, y, lagX, lagY]);
  return <Pointer {...look} x={atX} y={atY} />;
}

// Each with a second colour, for when you have the first one.
const BEN = ["#7ed27e", "#6aa6f0"];
const LENA = ["#e87ec8", "#f0a05a"];
const other = ([first, second]: string[], mine: string) => (first === mine ? second : first);

// What Ben and Lena do, once: she records a take, he drags an item to a later
// bar. Each beat only sets targets, so leaving early just lets it settle.
const BEATS = [400, 1000, 1150, 1700, 1850, 2850, 3500, 3900];
const enum Beat {
  Start,
  Arrive,
  RecordPress,
  Record,
  Grab,
  Drag,
  Drop,
  LetGo,
  Done,
}

function useStory(play: boolean): Beat {
  const [beat, setBeat] = useState<Beat>(play ? Beat.Start : Beat.Done);
  useEffect(() => {
    if (!play) {
      setBeat(Beat.Done);
      return;
    }
    // Never backwards: coming back to the welcome doesn't play it again.
    const timers = BEATS.map((ms, i) => setTimeout(() => setBeat((b) => Math.max(b, i + 1)), ms));
    return () => timers.forEach(clearTimeout);
  }, [play]);
  return beat;
}

const DRAG: Transition = { duration: 0.95, ease: [0.5, 0, 0.2, 1] };
const GTR_Y = rowTop(GTR.row);
const TAKE_Y = rowTop(TAKE.row);
const GRAB: Pt = { x: atBar(GTR.from) + 46, y: GTR_Y + 22 };
const DROP: Pt = { x: GRAB.x + (GTR.to - GTR.from) * BAR, y: GRAB.y };
const ARM: Pt = { x: PANEL - 13, y: RULER + TAKE.row * ROW + ROW / 2 };

function Box({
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

/** Ben's item: where it was, its box while he drags it, and where he put it. */
function DraggedItem({ beat, color }: { beat: Beat; color: string }) {
  const w = GTR.bars * BAR - 1;
  const dropped = beat >= Beat.Drop;
  const dragging = beat === Beat.Grab || beat === Beat.Drag;
  const shift = (GTR.to - GTR.from) * BAR;
  return (
    <>
      <div
        className="transition-opacity duration-200"
        style={{ transform: `translateX(${dropped ? shift : 0}px)`, opacity: dragging ? 0.45 : 1 }}
      >
        <Item row={GTR.row} from={GTR.from} bars={GTR.bars} sound="guitar" seed={31} />
      </div>
      <AnimatePresence>
        {dragging && (
          <motion.div
            key="drag"
            className="absolute inset-0"
            initial={{ x: 0, opacity: 0 }}
            animate={{ x: beat === Beat.Drag ? shift : 0, opacity: 1 }}
            exit={{ opacity: 0 }}
            transition={{ x: DRAG, opacity: { duration: 0.12 } }}
          >
            <Box x={atBar(GTR.from)} y={GTR_Y} w={w} color={color} fill={0.16} dashed />
          </motion.div>
        )}
        {beat === Beat.Drop && (
          <motion.div
            key="mark"
            className="absolute inset-0"
            initial={{ opacity: 1 }}
            exit={{ opacity: 0 }}
            transition={{ duration: 0.3 }}
          >
            <Box x={atBar(GTR.to)} y={GTR_Y} w={w} color={color} />
          </motion.div>
        )}
      </AnimatePresence>
    </>
  );
}

/** Lena's take: a box that grows while she records, then the item itself. */
function Take({ beat, color }: { beat: Beat; color: string }) {
  const w = TAKE.bars * BAR - 1;
  const recording = beat >= Beat.Record && beat < Beat.Done;
  return (
    <>
      <motion.div
        initial={false}
        animate={{ opacity: beat >= Beat.Done ? 1 : 0 }}
        transition={{ duration: 0.35, ease: "easeOut" }}
      >
        <Item row={TAKE.row} from={TAKE.from} bars={TAKE.bars} sound="vox" seed={79} />
      </motion.div>
      <AnimatePresence>
        {recording && (
          <motion.div
            key="take"
            className="absolute overflow-hidden rounded-[3px] border-[1.5px]"
            style={{
              left: atBar(TAKE.from),
              top: TAKE_Y,
              height: ITEM,
              borderColor: color,
              backgroundColor: `${color}4d`,
            }}
            initial={{ width: 3, opacity: 0 }}
            animate={{ width: w, opacity: 1 }}
            exit={{ opacity: 0 }}
            transition={{
              width: { duration: (BEATS[Beat.Done - 1] - BEATS[Beat.Record - 1]) / 1000, ease: "linear" },
              opacity: { duration: 0.2 },
            }}
          >
            <span className="absolute top-1 left-1 size-[7px] rounded-full bg-[#ff4a42]" />
          </motion.div>
        )}
      </AnimatePresence>
    </>
  );
}

/* ---------- the whole picture ---------- */

function useSize() {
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

/** `value` once it has stood for `ms`; the one before until then. */
function useSettled<T>(value: T, ms: number): T {
  const [settled, setSettled] = useState(value);
  useEffect(() => {
    const id = setTimeout(() => setSettled(value), ms);
    return () => clearTimeout(id);
  }, [value, ms]);
  return settled;
}

const EDGE = 16;

export function ProjectPicture({
  phase,
  me,
  tile,
  className,
}: {
  phase: Phase;
  me: Profile;
  /** The R's tile, while the picture has one. */
  tile?: Ref<HTMLDivElement>;
  className?: string;
}) {
  const [ref, size] = useSize();
  const reduce = useReducedMotion();
  // On the way out the waiting screen has the tile.
  const gone = !useIsPresent() && !reduce;

  const inside = phase === "welcome" || phase === "you";
  const beat = useStory(phase === "welcome" && !reduce);
  const ben = other(BEN, me.color);
  const lena = other(LENA, me.color);
  const room = size.h - EDGE - TILE / 2 - 8;
  const scale = inside ? size.w / W : Math.min((size.w - 72) / W, room / (WINDOW_H + STRIP));
  const camera = {
    scale,
    x: inside ? 0 : (size.w - W * scale) / 2,
    // Inside, a low picture scrolls until the people are in its clear upper half.
    y: inside
      ? Math.min(0, size.h * 0.46 - ME.y * scale)
      : EDGE + (room - (WINDOW_H + STRIP) * scale) / 2 + STRIP * scale,
  };
  // The camera travels between the two views; a resized window is followed at once.
  const cameraMove: Transition = useSettled(inside, CAMERA_MS) === inside ? { duration: 0 } : CAMERA;

  const there = phase !== "locate" && phase !== "open";
  const tileIn = phase !== "locate" && phase !== "install";
  const windowBottom = camera.y + WINDOW_H * scale;
  const windowMiddle = camera.y + ((WINDOW_H - STRIP) / 2) * scale;

  // Your mouse over the picture moves your pointer in it.
  const [mouse, setMouse] = useState<Pt | null>(null);
  const track = (e: PointerEvent<HTMLDivElement>) => {
    const box = e.currentTarget.getBoundingClientRect();
    setMouse({ x: (e.clientX - box.left) / scale, y: (e.clientY - box.top - camera.y) / scale });
  };

  return (
    <div
      ref={ref}
      aria-hidden="true"
      className={cn("relative overflow-hidden", phase === "you" && "cursor-none", className)}
      onPointerMove={phase === "you" ? track : undefined}
      onPointerLeave={() => setMouse(null)}
    >
      <motion.div
        // Reduced motion: the other view fades in instead of the camera moving.
        key={reduce ? String(inside) : "camera"}
        className="absolute top-0 left-0"
        style={{ width: W, height: H, transformOrigin: "0 0" }}
        initial={reduce ? { ...camera, opacity: 0 } : false}
        animate={{ ...camera, opacity: 1 }}
        transition={{ ...cameraMove, opacity: { duration: 0.25 } }}
      >
        {/* Where REAPER's window would be. */}
        <motion.svg
          className="absolute overflow-visible"
          style={{ left: 0, top: -STRIP }}
          width={W}
          height={WINDOW_H + STRIP}
          initial={false}
          animate={{ opacity: there ? 0 : 1 }}
          transition={{ duration: 0.3 }}
        >
          <rect
            x={0.75}
            y={0.75}
            width={W - 1.5}
            height={WINDOW_H + STRIP - 1.5}
            rx={12}
            fill="none"
            stroke="#fff"
            strokeOpacity={0.2}
            strokeWidth={1.5}
            strokeDasharray="6 6"
          />
        </motion.svg>
        <motion.div
          className="absolute overflow-hidden rounded-[12px] bg-card"
          style={{ left: 0, top: -STRIP, width: W }}
          initial={false}
          animate={{
            height: (inside ? H : WINDOW_H) + STRIP,
            opacity: there ? 1 : 0,
            scale: there ? 1 : 0.95,
          }}
          transition={{ height: cameraMove, opacity: { duration: 0.28 }, scale: { duration: 0.4, ease: EASE_OUT } }}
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
            animate={{ opacity: inside ? 1 : 0.5 }}
            transition={{ duration: 0.4 }}
          >
            <Grid />
            <Panel recording={beat >= Beat.RecordPress && beat < Beat.Done} />
            <Tracks />
            <DraggedItem beat={beat} color={ben} />
            <Take beat={beat} color={lena} />
          </motion.div>
          <span
            className={cn(
              "pointer-events-none absolute inset-0 rounded-[12px] shadow-[inset_0_0_0_1px_rgb(255_255_255/0.1)] transition-opacity duration-300",
              inside && "opacity-0",
            )}
          />
        </motion.div>

        <AnimatePresence>
          {inside && beat >= Beat.Arrive && (
            <Peer
              key="lena"
              name="Lena"
              color={lena}
              from={{ x: 128, y: 214 }}
              to={beat < Beat.Grab ? ARM : { x: atBar(TAKE.from) + 24, y: TAKE_Y + 24 }}
              down={beat === Beat.RecordPress}
              dim={phase === "you"}
            />
          )}
          {inside && beat >= Beat.Arrive && (
            <Peer
              key="ben"
              name="Ben"
              color={ben}
              from={{ x: 262, y: 44 }}
              to={beat < Beat.Drag ? GRAB : beat < Beat.LetGo ? DROP : { x: DROP.x + 34, y: DROP.y - 14 }}
              move={beat === Beat.Drag ? DRAG : GLIDE}
              down={beat >= Beat.Grab && beat < Beat.Drop}
              dim={phase === "you"}
            />
          )}
          {inside && phase !== "welcome" && (
            <Me key="me" name={me.name} color={me.color} at={phase === "you" ? mouse : null} />
          )}
        </AnimatePresence>
      </motion.div>

      {/* Inside, the project runs out into the page below it. */}
      <motion.div
        className="pointer-events-none absolute inset-x-0 bottom-0 h-1/2 bg-linear-to-t from-background to-transparent"
        initial={false}
        animate={{ opacity: inside ? 1 : 0 }}
        transition={{ duration: 0.4 }}
      />

      <AnimatePresence>
        {!inside && (
          <motion.div
            key="tile"
            ref={tile}
            className={cn("absolute top-0 left-0 grid place-items-center", TILE_LOOK, gone && "invisible")}
            style={{ width: TILE, height: TILE }}
            initial={{ opacity: 0, x: size.w / 2 - TILE / 2, y: windowBottom + 14, scale: 0.9 }}
            animate={{
              opacity: 1,
              x: size.w / 2 - TILE / 2,
              y: (tileIn ? windowMiddle : windowBottom) - TILE / 2,
              scale: 1,
            }}
            exit={{ opacity: 0, scale: 1.5, transition: { duration: 0.3, ease: "easeOut" } }}
            transition={{ type: "spring", stiffness: 210, damping: 22, opacity: { duration: 0.2 } }}
          >
            <RMark height={MARK_H} />
          </motion.div>
        )}
      </AnimatePresence>
    </div>
  );
}
