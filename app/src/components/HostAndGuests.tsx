import { useEffect, useState, type CSSProperties } from "react";
import { animate, motion, useMotionValue, useReducedMotion, useTransform, type Transition } from "motion/react";
import { Globe, Wifi } from "lucide-react";
import { HostFace } from "@/components/PeerAvatar";
import {
  Arrangement,
  Arrived,
  Grid,
  H,
  PANEL,
  Panel,
  ReaperWindow,
  STRIP,
  W,
  WINDOW_H,
} from "@/components/ProjectParts";

// Working together, in the setup's picture (ProjectPicture): your computer has the
// project, one guest sits in the same network and one somewhere else. The project
// goes over to both, and from then on everyone's edits run both ways.
//
// Only the host's window travels, from the view before. The rest fades in where it
// belongs: the picture changes its height at the same time, and anything with a
// transition of its own would lag behind and get cut off.

/** REAPER's window on one of them, with its title strip. */
type Place = { x: number; y: number; scale: number };
export type Way = "wifi" | "internet";
type Pt = { x: number; y: number };
type Link = { d: string; icon: Pt };
export type Places = { host: Place; guests: Record<Way, { place: Place; link: Link }> };

const SCREEN_H = WINDOW_H + STRIP;
const EASE: Transition["ease"] = [0.16, 1, 0.3, 1];
const AT_ONCE: Transition = { duration: 0 };

/** The host is a little bigger than the guests. */
const HOST = 1.15;
const FACE = 26;
const ICON = 26;

/** The host above the two, or between them in a low picture. */
export function placeAll({ w, h }: { w: number; h: number }): Places {
  const arm = 36; // how far a line runs out sideways before it turns down
  const drop = 24;
  const above = Math.min(
    (w - 48 - 2 * arm) / (W * (1 + HOST)),
    (h - 36 - drop - FACE / 2) / (SCREEN_H * (1 + HOST)),
  );
  const gap = 58;
  const beside = Math.max(
    0.05,
    Math.min((w - 32 - 2 * gap) / (W * (2 + HOST)), (h - 24 - FACE / 2) / (SCREEN_H * HOST)),
  );
  const tall = above > beside;
  const scale = tall ? above : beside;
  const big = scale * HOST;
  const mid = w / 2;
  const top = tall
    ? (h - SCREEN_H * (scale + big) - drop - FACE / 2) / 2
    : (h - SCREEN_H * big - FACE / 2) / 2;
  const host = { x: mid - (W * big) / 2, y: top, scale: big };
  const lineY = top + (SCREEN_H * big) / 2;
  const guest = (side: -1 | 1) => {
    const edge = mid + (side * W * big) / 2;
    const center = edge + side * (tall ? arm : gap + (W * scale) / 2);
    const y = tall ? top + SCREEN_H * big + drop : lineY - (SCREEN_H * scale) / 2;
    const place = { x: center - (W * scale) / 2, y, scale };
    const half = edge + (side * gap) / 2;
    return {
      place,
      link: tall
        ? {
            d: `M${edge} ${lineY}C${center} ${lineY} ${center} ${lineY} ${center} ${y}`,
            // On the curve, halfway.
            icon: { x: edge / 8 + (center * 7) / 8, y: (lineY * 7) / 8 + y / 8 },
          }
        : {
            d: `M${edge} ${lineY}C${half} ${lineY} ${half} ${lineY} ${edge + side * gap} ${lineY}`,
            icon: { x: half, y: lineY },
          },
    };
  };
  return { host, guests: { wifi: guest(-1), internet: guest(1) } };
}

/** `place` for the box the project is drawn in: the window's strip lies above it. */
export const camera = ({ x, y, scale }: Place) => ({ x, y: y + STRIP * scale, scale });

/* ---------- what runs along a line ---------- */

/** Pixels per second. */
const SPEED = 46;

/** Dashes on their way, for as long as the picture shows: they fade, they never stop. */
function Flow({
  d,
  color,
  dash,
  every,
  back = false,
  ahead = 0,
  on,
}: {
  d: string;
  color: string;
  dash: number;
  every: number;
  /** Towards the host. */
  back?: boolean;
  /** Its head start, in pixels. */
  ahead?: number;
  on: boolean;
}) {
  return (
    <motion.path
      d={d}
      fill="none"
      stroke={color}
      strokeWidth={2.5}
      strokeLinecap="round"
      strokeDasharray={`${dash} ${every - dash}`}
      className="line-flow"
      style={
        {
          "--by": `${back ? every : -every}px`,
          animationDuration: `${every / SPEED}s`,
          animationDelay: `${-ahead / SPEED}s`,
        } as CSSProperties
      }
      initial={{ opacity: 0 }}
      animate={{ opacity: on ? 1 : 0 }}
      transition={{ duration: 0.6, ease: "easeInOut" }}
    />
  );
}

/* ---------- a guest ---------- */

/** Until the host's window is about where it belongs. */
const ARRIVE = 0.3;
const SEND_AFTER = 0.9;

/** A guest's REAPER and the line to it. The project fills it from the left, as it
 *  does on the join screen. */
export function Guest({
  way,
  places,
  name,
  color,
  mine,
}: {
  way: Way;
  places: Places;
  name: string;
  color: string;
  /** Your colour. */
  mine: string;
}) {
  const { place, link } = places.guests[way];
  const reduce = useReducedMotion();
  const near = way === "wifi";
  const [sent, setSent] = useState(!!reduce);
  const share = useMotionValue(reduce ? 1 : 0);
  const edge = useTransform(share, (v) => PANEL + v * (W - PANEL));
  useEffect(() => {
    if (share.get() === 1) return;
    const run = animate(share, 1, {
      delay: SEND_AFTER,
      // The internet takes a little longer.
      duration: near ? 2 : 2.9,
      ease: [0.45, 0, 0.35, 1],
      onComplete: () => setSent(true),
    });
    return () => run.stop();
  }, [near, share]);
  const at = camera(place);
  const Icon = near ? Wifi : Globe;
  return (
    <motion.div
      className="absolute inset-0"
      initial={{ opacity: 0 }}
      animate={{ opacity: 1, transition: { duration: 0.4, delay: near ? ARRIVE : ARRIVE + 0.1 } }}
      exit={{ opacity: 0, transition: { duration: 0.2 } }}
    >
      <svg className="pointer-events-none absolute inset-0 size-full overflow-visible">
        <path d={link.d} fill="none" stroke="#fff" strokeOpacity={0.18} strokeWidth={1.5} />
        {!reduce && (
          <>
            <Flow d={link.d} color="#fff" dash={6} every={15} on={!sent} />
            <Flow d={link.d} color={mine} dash={7} every={84} on={sent} ahead={near ? 0 : 34} />
            <Flow d={link.d} color={color} dash={7} every={104} back on={sent} ahead={near ? 60 : 12} />
          </>
        )}
      </svg>
      <span
        className="absolute grid place-items-center rounded-full bg-[#26262c] text-foreground/80"
        style={{ width: ICON, height: ICON, left: link.icon.x - ICON / 2, top: link.icon.y - ICON / 2 }}
      >
        <Icon className="size-3.5" />
      </span>
      <div
        className="absolute top-0 left-0"
        style={{
          width: W,
          height: H,
          transformOrigin: "0 0",
          transform: `translate(${at.x}px, ${at.y}px) scale(${at.scale})`,
        }}
      >
        <ReaperWindow inside={false} move={AT_ONCE}>
          <Grid />
          <Panel />
          <div className="opacity-25">
            <Arrangement />
          </div>
          <Arrived edge={edge} />
        </ReaperWindow>
      </div>
      <Owner place={place} name={name} color={color} />
    </motion.div>
  );
}

/** Whose computer it is, on the lower edge of its window. */
export function Owner({ place, name, color }: { place: Place; name: string; color: string }) {
  return (
    <motion.div
      className="absolute"
      style={{ left: place.x + (W * place.scale) / 2 - FACE / 2, top: place.y + SCREEN_H * place.scale - FACE / 2 }}
      initial={{ opacity: 0, scale: 0.8 }}
      animate={{ opacity: 1, scale: 1, transition: { duration: 0.35, delay: ARRIVE, ease: EASE } }}
      exit={{ opacity: 0, scale: 0.8, transition: { duration: 0.15 } }}
    >
      <HostFace name={name} color={color} className="size-[26px] text-[11px] ring-[3px] ring-background" />
    </motion.div>
  );
}
