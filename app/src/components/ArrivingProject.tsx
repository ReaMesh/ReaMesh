import { memo, useEffect, useLayoutEffect, useRef, useState } from "react";
import {
  AnimatePresence,
  animate,
  motion,
  useMotionValue,
  useReducedMotion,
  useTransform,
  type MotionValue,
  type Transition,
} from "motion/react";
import { ArcRing } from "@/components/ArcRing";
import {
  GLIDE,
  Grid,
  H,
  ITEM,
  Item,
  PANEL,
  Panel,
  Pointer,
  RULER,
  ReaperWindow,
  STRIP,
  Tracks,
  W,
  WINDOW_H,
  rowTop,
  useCameraMove,
  useSize,
} from "@/components/ProjectParts";
import { TILE, TILE_LOOK } from "@/components/ScanSpinner";
import { DrawnCheck } from "@/components/Swap";
import { FG_COLOR, FOUND_COLOR } from "@/lib/colors";
import { displayName, type Peer } from "@/lib/types";
import { cn } from "@/lib/utils";

// The picture of the join screen: the project of the first-run setup
// (ProjectParts) on its way here. It is its own progress bar: what has arrived is
// solid, from the left, since media comes in timeline order, and whoever sends is
// at the edge with their pointer. Once everything is here it steps back, as the
// setup's picture does, and the project is in REAPER's window.

export type ArrivingPhase =
  /** The host hasn't answered yet. */
  | "connecting"
  | "arriving"
  /** All of it is here. */
  | "arrived"
  /** REAPER opens it. */
  | "opening"
  | "done";

/** Around REAPER's window. */
const MARGIN = 16;

const FADE: Transition = { duration: 0.2, ease: "easeOut" };

/** The setup's tracks, with what Ben and Lena do there finished. */
const Arrangement = memo(function Arrangement() {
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
function Arrived({ edge }: { edge: MotionValue<number> }) {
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

/* ---------- the edge ---------- */

/** Small files fly by, so each name stays at least this long. */
const NAME_MS = 600;

/** The name in the flag. The last one stays: after it nothing else arrives. */
function useName(file: string): string {
  const [name, setName] = useState(file);
  const at = useRef(0);
  useEffect(() => {
    if (!file) return;
    const id = setTimeout(
      () => {
        at.current = performance.now();
        setName(file);
      },
      Math.max(0, at.current + NAME_MS - performance.now()),
    );
    return () => clearTimeout(id);
  }, [file]);
  return name;
}

/** A file name that fits the flag. The end stays: it says which take it is. */
function shorten(name: string): string {
  const c = [...name];
  return c.length > 25 ? `${c.slice(0, 13).join("")}…${c.slice(-11).join("")}` : name;
}

/** How far the project is, with the file that is arriving on it in the ruler,
 *  as REAPER shows a marker. */
function Edge({ edge, file, pale }: { edge: MotionValue<number>; file: string; pale: boolean }) {
  const name = shorten(useName(file));
  const flag = useRef<HTMLSpanElement>(null);
  const width = useMotionValue(0);
  useLayoutEffect(() => width.set(flag.current?.offsetWidth ?? 0), [name, width]);
  const x = useTransform(() => Math.min(edge.get(), W - width.get()));
  return (
    <motion.div
      className="absolute inset-0"
      initial={{ opacity: 0 }}
      animate={{ opacity: 1 }}
      exit={{ opacity: 0 }}
      transition={FADE}
    >
      {/* Clears the ruler around the flag, so it never cuts a bar number in two. */}
      <div className="absolute inset-x-0 top-0 overflow-hidden" style={{ height: RULER - 1 }}>
        <motion.div className="h-full bg-[#1b1b20] shadow-[0_0_12px_12px_#1b1b20]" style={{ x, width }} />
      </div>
      <motion.div
        className={cn(
          "absolute top-0 -left-px h-full w-[1.5px] transition-colors duration-300",
          pale ? "bg-foreground/35" : "bg-foreground/85",
        )}
        style={{ x: edge }}
      />
      {name && (
        <motion.span
          ref={flag}
          className={cn(
            "absolute top-0 left-0 max-w-[160px] truncate bg-[#34343b] px-1.5 text-[10px] font-medium transition-colors duration-300",
            pale ? "text-foreground/40" : "text-foreground/85",
          )}
          style={{ x, height: RULER, lineHeight: `${RULER}px` }}
        >
          {name}
        </motion.span>
      )}
    </motion.div>
  );
}

/** The tracks at the edge, in the order they are taken. */
const ROWS = [1, 3, 2, 0];
const MAX_SENDERS = 3;
/** Pieces over a slow link come seconds apart, so a place is kept for a while. */
const KEEP_MS = 5000;

/** `at` is when they last sent something. */
type Seat = { peer: Peer; row: number; at: number };

/** The people who send, each on one of `rows` that they keep. */
function useSeats(senders: Peer[], rows: number[]): Seat[] {
  const before = useRef<Seat[]>([]);
  const now = performance.now();
  const seats = before.current.flatMap((s) => {
    if (!rows.includes(s.row)) return [];
    const peer = senders.find((p) => p.id === s.peer.id);
    if (peer) return [{ peer, row: s.row, at: now }];
    return now - s.at < KEEP_MS ? [s] : [];
  });
  for (const peer of senders) {
    const row = rows.find((r) => seats.every((s) => s.row !== r));
    if (row !== undefined && seats.every((s) => s.peer.id !== peer.id)) seats.push({ peer, row, at: now });
  }
  useEffect(() => {
    before.current = seats;
  });
  return seats;
}

/** Someone who sends: comes to the edge and moves with it. */
function Sender({ peer, row, edge, pale }: { peer: Peer; row: number; edge: MotionValue<number>; pale: boolean }) {
  const reduce = useReducedMotion();
  // What is left of the way there.
  const wayX = useMotionValue(reduce ? 0 : 64);
  const wayY = useMotionValue(reduce ? 0 : 26);
  useEffect(() => {
    const runs = [animate(wayX, 0, GLIDE), animate(wayY, 0, GLIDE)];
    return () => runs.forEach((r) => r.stop());
  }, [wayX, wayY]);
  const x = useTransform(() => Math.min(edge.get() + wayX.get(), W - 18));
  const y = useTransform(() => rowTop(row) + 9 + wayY.get());
  return <Pointer name={displayName(peer)} color={peer.color} x={x} y={y} dim={pale} end={W - 4} />;
}

/* ---------- the whole picture ---------- */

export function ArrivingProject({
  phase,
  share,
  senders,
  file,
  pale,
  face = false,
  className,
}: {
  phase: ArrivingPhase;
  /** How much of it is here, 0 to 1. */
  share: MotionValue<number>;
  /** Who sends right now. */
  senders: Peer[];
  /** The file that is arriving. */
  file: string;
  /** Nothing arrives any more. */
  pale: boolean;
  /** The host's face, below the picture, is what waits for the host. */
  face?: boolean;
  className?: string;
}) {
  const [ref, size] = useSize();
  const reduce = useReducedMotion();
  const edge = useTransform(share, (v) => PANEL + Math.min(1, Math.max(0, v)) * (W - PANEL));
  // Only tracks that end above the number, in a low window too.
  const rows = ROWS.filter((r) => rowTop(r) + ITEM + 20 < (size.h * W) / size.w);
  const seats = useSeats(senders, rows.slice(0, MAX_SENDERS));
  const arriving = phase === "arriving";
  const done = phase === "done";

  const inside = phase !== "opening" && !done;
  const near = { scale: size.w / W, x: 0, y: 0 };
  const room = size.h - 2 * MARGIN;
  const small = Math.min((size.w - 72) / W, room / (WINDOW_H + STRIP));
  const far = {
    scale: small,
    x: (size.w - W * small) / 2,
    y: MARGIN + (room - (WINDOW_H + STRIP) * small) / 2 + STRIP * small,
  };
  const camera = inside ? near : far;
  const cameraMove = useCameraMove(inside);

  return (
    <div ref={ref} aria-hidden="true" className={cn("relative overflow-hidden", className)}>
      <AnimatePresence initial={false}>
        <motion.div
          // Reduced motion: the views change over instead of the camera moving.
          key={reduce ? String(inside) : "camera"}
          className="absolute top-0 left-0"
          style={{ width: W, height: H, transformOrigin: "0 0" }}
          initial={{ ...camera, opacity: 0 }}
          animate={{ ...camera, opacity: 1 }}
          exit={{ opacity: 0 }}
          transition={{ ...cameraMove, opacity: { duration: 0.25 } }}
        >
          <ReaperWindow inside={inside} move={cameraMove} dim={phase === "opening"}>
            <Grid />
            <Panel names={false} />
            <div className="opacity-30">
              <Arrangement />
            </div>
            <Arrived edge={edge} />
          </ReaperWindow>

          <AnimatePresence>
            {arriving && <Edge key="edge" edge={edge} file={file} pale={pale} />}
          </AnimatePresence>
        </motion.div>
      </AnimatePresence>

      {/* Inside, the project runs out into the page below it. */}
      <motion.div
        className="pointer-events-none absolute inset-x-0 bottom-0 h-1/2 bg-linear-to-t from-background from-18% to-transparent"
        initial={false}
        animate={{ opacity: inside ? 1 : 0 }}
        transition={{ duration: 0.4 }}
      />

      {/* Above the fade: only someone who has stopped sending looks pale. */}
      <motion.div
        className="absolute top-0 left-0"
        style={{ width: W, height: H, transformOrigin: "0 0" }}
        initial={false}
        animate={reduce ? near : camera}
        transition={cameraMove}
      >
        <AnimatePresence>
          {arriving &&
            seats.map(({ peer, row }) => <Sender key={peer.id} peer={peer} row={row} edge={edge} pale={pale} />)}
        </AnimatePresence>
      </motion.div>

      <AnimatePresence>
        {!arriving && phase !== "arrived" && !(face && phase === "connecting") && (
          <motion.div
            key="tile"
            className={cn("absolute grid place-items-center", TILE_LOOK)}
            style={{ width: TILE, height: TILE, left: (size.w - TILE) / 2, top: (size.h - TILE) / 2 }}
            initial={{ opacity: 0, scale: 0.9 }}
            animate={{ opacity: 1, scale: 1 }}
            exit={{ opacity: 0, scale: 0.8, transition: FADE }}
            transition={{ type: "spring", stiffness: 210, damping: 22, opacity: { duration: 0.2 } }}
          >
            <span className="relative grid size-11 place-items-center">
              <ArcRing
                size={44}
                radius={11}
                strokeWidth={2.5}
                spinning={!done}
                progress={done ? 1 : 0}
                color={done ? FOUND_COLOR : FG_COLOR}
                track={false}
              />
              {done && <DrawnCheck className="size-3 text-found" strokeWidth={3.5} />}
            </span>
          </motion.div>
        )}
      </AnimatePresence>
    </div>
  );
}
