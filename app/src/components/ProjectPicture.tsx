import { useEffect, useLayoutEffect, useRef, useState, type PointerEvent, type Ref } from "react";
import {
  AnimatePresence,
  animate,
  motion,
  useIsPresent,
  useMotionValue,
  useReducedMotion,
  useTransform,
  type Transition,
} from "motion/react";
import {
  BAR,
  Box,
  CAMERA_MS,
  GLIDE,
  Grid,
  H,
  ITEM,
  Item,
  PANEL,
  Panel,
  Peer,
  Pointer,
  ROW,
  RULER,
  ReaperWindow,
  STRIP,
  Tracks,
  W,
  WINDOW_H,
  atBar,
  companionNames,
  companions,
  rowTop,
  useCameraMove,
  useSettled,
  useSize,
  type Pt,
} from "@/components/ProjectParts";
import { RMark } from "@/components/RMark";
import { MARK_H, TILE, TILE_LOOK } from "@/components/ScanSpinner";
import { Guest, Owner, camera as cameraOn, placeAll } from "@/components/HostAndGuests";
import type { Profile } from "@/lib/profile";
import { cn } from "@/lib/utils";

// The picture of the first-run setup: a small project (ProjectParts) with
// people at work in it. One drags an item, one records a take, one is you.
//
// It starts inside the project. Then it steps back: first the others' computers come
// into view next to yours (HostAndGuests), and for the connection only REAPER's window
// is left, with what is true at that moment: not there yet, the R outside it, the R in
// it, closed. When REAPER starts, the R flies over to the waiting screen (ScanSpinner).

export type Phase =
  /** Two people at work, and your own pointer joins them. */
  | "welcome"
  /** You host: the project goes over to the two of them. */
  | "together"
  /** No REAPER found. */
  | "locate"
  /** REAPER is there, the extension isn't in it yet. */
  | "install"
  /** The extension is in, but this REAPER hasn't loaded it. */
  | "restart"
  /** REAPER is closed. */
  | "open";

const EASE_OUT = [0.16, 1, 0.3, 1] as const;

const BASS = { row: 1, from: 1, to: 6, bars: 5 };
const TAKE = { row: 3, from: 7, bars: 7 };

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

// What the bassist and the singer do, once: she records a take, he drags an item to a later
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
const BASS_Y = rowTop(BASS.row);
const TAKE_Y = rowTop(TAKE.row);
const GRAB: Pt = { x: atBar(BASS.from) + 46, y: BASS_Y + 22 };
const DROP: Pt = { x: GRAB.x + (BASS.to - BASS.from) * BAR, y: GRAB.y };
const ARM: Pt = { x: PANEL - 13, y: RULER + TAKE.row * ROW + ROW / 2 };

/** The bassist's item: where it was, its box while he drags it, and where he put it. */
function DraggedItem({ beat, color }: { beat: Beat; color: string }) {
  const w = BASS.bars * BAR - 1;
  const dropped = beat >= Beat.Drop;
  const dragging = beat === Beat.Grab || beat === Beat.Drag;
  const shift = (BASS.to - BASS.from) * BAR;
  return (
    <>
      <div
        className="transition-opacity duration-200"
        style={{ transform: `translateX(${dropped ? shift : 0}px)`, opacity: dragging ? 0.45 : 1 }}
      >
        <Item row={BASS.row} from={BASS.from} bars={BASS.bars} sound="bass" seed={31} />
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
            <Box x={atBar(BASS.from)} y={BASS_Y} w={w} color={color} fill={0.16} dashed />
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
            <Box x={atBar(BASS.to)} y={BASS_Y} w={w} color={color} />
          </motion.div>
        )}
      </AnimatePresence>
    </>
  );
}

/** The singer's take: a box that grows while she records, then the item itself. */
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

/** How the picture shares a page with the text under it: it takes what is left,
 *  up to where the project ends. */
export const PICTURE_FIT = "max-h-[110vw] min-h-[132px] flex-1";

const EDGE = 16;
/** From here down (a share of the height) the project is mostly gone. */
const FADED = 0.7;

export function ProjectPicture({
  phase,
  me,
  tile,
  still = false,
  className,
}: {
  phase: Phase;
  me: Profile;
  /** The R's tile, while the picture has one. */
  tile?: Ref<HTMLDivElement>;
  /** It opens as things stand, the R in its place instead of on its way there. */
  still?: boolean;
  className?: string;
}) {
  const [ref, size] = useSize();
  const reduce = useReducedMotion();
  // On the way out the waiting screen has the tile.
  const gone = !useIsPresent() && !reduce;

  const inside = phase === "welcome";
  const places = phase === "together" ? placeAll(size) : null;
  const beat = useStory(phase === "welcome" && !reduce);
  const { bassist, singer } = companions(me.color);
  const names = companionNames();
  const room = size.h - EDGE - TILE / 2 - 8;
  const scale = inside ? size.w / W : Math.min((size.w - 72) / W, room / (WINDOW_H + STRIP));
  const camera = places
    ? cameraOn(places.host)
    : {
        scale,
        x: inside ? 0 : (size.w - W * scale) / 2,
        // Inside, a low picture scrolls until the people are in its clear upper half.
        y: inside
          ? Math.min(0, size.h * 0.46 - ME.y * scale)
          : EDGE + (room - (WINDOW_H + STRIP) * scale) / 2 + STRIP * scale,
      };
  const view = inside ? "inside" : places ? "together" : "alone";
  const cameraMove = useCameraMove(view);

  const alone = view === "alone";
  const there = phase !== "locate" && phase !== "open";
  const tileIn = phase !== "locate" && phase !== "install";
  const tileRests = useSettled(tileIn, CAMERA_MS) === tileIn;
  const windowBottom = camera.y + WINDOW_H * scale;
  const windowMiddle = camera.y + ((WINDOW_H - STRIP) / 2) * scale;

  // Your mouse over the picture moves your pointer in it, down to where it has
  // faded into the page.
  const [mouse, setMouse] = useState<Pt | null>(null);
  const mine = inside && beat >= Beat.Record;
  const track = (e: PointerEvent<HTMLDivElement>) => {
    const box = e.currentTarget.getBoundingClientRect();
    const y = e.clientY - box.top;
    setMouse(y > box.height * FADED ? null : { x: (e.clientX - box.left) / scale, y: (y - camera.y) / scale });
  };

  return (
    <div
      ref={ref}
      aria-hidden="true"
      className={cn(
        "relative overflow-hidden transition-opacity duration-200",
        // Only while yours is drawn in its place.
        mine && mouse && "cursor-none",
        // Too low for computers with something between them.
        places && size.h < 96 && "opacity-0",
        className,
      )}
      onPointerMove={inside ? track : undefined}
      onPointerLeave={() => setMouse(null)}
    >
      <AnimatePresence>
        {places && <Guest key="bassist" way="wifi" places={places} name={names.bassist} color={bassist} mine={me.color} />}
        {places && <Guest key="singer" way="internet" places={places} name={names.singer} color={singer} mine={me.color} />}
      </AnimatePresence>

      <motion.div
        // Reduced motion: the other view fades in instead of the camera moving.
        key={reduce ? view : "camera"}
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
        <ReaperWindow inside={inside} move={cameraMove} there={there} dim={alone}>
          <Grid />
          <Panel armed={beat >= Beat.RecordPress && beat < Beat.Done ? TAKE.row : undefined} />
          <Tracks />
          <DraggedItem beat={beat} color={bassist} />
          <Take beat={beat} color={singer} />
        </ReaperWindow>

        <AnimatePresence>
          {inside && beat >= Beat.Arrive && (
            <Peer
              key="singer"
              name={names.singer}
              color={singer}
              from={{ x: 128, y: 214 }}
              to={beat < Beat.Grab ? ARM : { x: atBar(TAKE.from) + 24, y: TAKE_Y + 24 }}
              down={beat === Beat.RecordPress}
            />
          )}
          {inside && beat >= Beat.Arrive && (
            <Peer
              key="bassist"
              name={names.bassist}
              color={bassist}
              from={{ x: 262, y: 44 }}
              to={beat < Beat.Drag ? GRAB : beat < Beat.LetGo ? DROP : { x: DROP.x + 34, y: DROP.y - 14 }}
              move={beat === Beat.Drag ? DRAG : GLIDE}
              down={beat >= Beat.Grab && beat < Beat.Drop}
            />
          )}
          {mine && <Me key="me" name={me.name} color={me.color} at={mouse} />}
        </AnimatePresence>
      </motion.div>

      <AnimatePresence>
        {places && <Owner key="me" place={places.host} {...me} />}
      </AnimatePresence>

      {/* Inside, the project runs out into the page below it. */}
      <motion.div
        className="pointer-events-none absolute inset-x-0 bottom-0 h-1/2 bg-linear-to-t from-background to-transparent"
        initial={false}
        animate={{ opacity: inside ? 1 : 0 }}
        transition={{ duration: 0.4 }}
      />

      <AnimatePresence initial={!still}>
        {alone && (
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
            transition={
              // It only travels into REAPER or out of it, not when the picture is measured or resized.
              still && tileRests
                ? { duration: 0 }
                : { type: "spring", stiffness: 210, damping: 22, opacity: { duration: 0.2 } }
            }
          >
            <RMark height={MARK_H} />
          </motion.div>
        )}
      </AnimatePresence>
    </div>
  );
}
