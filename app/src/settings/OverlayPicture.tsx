import { useEffect, useLayoutEffect, useRef, useState } from "react";
import { ChevronUp, Flag, MessageCircle, StickyNote } from "lucide-react";
import { AnimatePresence, motion } from "motion/react";
import {
  BAR,
  Box,
  Grid,
  H,
  ITEM,
  Item,
  Panel,
  Peer,
  RULER,
  Slip,
  TRACKS,
  Tracks,
  W,
  atBar,
  companionNames,
  companions,
  rowTop,
  useSize,
} from "@/components/ProjectParts";
import { SwapText } from "@/components/Swap";
import { inkFor } from "@/lib/colors";
import { t } from "@/lib/i18n";
import { useOverlaySettings } from "@/lib/overlaySettings";
import { useProfile } from "@/lib/profile";
import { initials } from "@/lib/types";
import { cn } from "@/lib/utils";

// What the switches under it do, shown on a small project: the overlay window
// (overlay/Overlay.tsx) and what ReaMesh draws inside REAPER. The marked item
// looks as there: darker, outlined in the colour of whoever edits it. Your own
// pointer isn't in it: the real one is on the screen already, and sharing it only
// changes what the others see.

const FOLD = { type: "spring", stiffness: 400, damping: 38 } as const;
const MOVE = { type: "spring", stiffness: 210, damping: 26 } as const;

/** The item the bassist is editing. */
const EDITED = { row: 1, from: 1, bars: 6 };
const EDITED_X = atBar(EDITED.from);
const EDITED_Y = rowTop(EDITED.row);
const EDITED_W = EDITED.bars * BAR - 1;

const BASSIST_AT = { x: EDITED_X + 58, y: EDITED_Y + 18 };
const SINGER_AT = { x: atBar(2) - 6, y: rowTop(2) + 14 };
/** The singer's note under it. */
const NOTE_AT = { x: EDITED_X + 6, y: EDITED_Y + ITEM };
/** Where a pointer comes in from when it is switched on: just next to its place. */
const near = ({ x, y }: { x: number; y: number }) => ({ x: x + 14, y: y - 8 });

/** The overlay window: in its corner, below the ruler, or where someone dragged
 *  it to. */
const CORNER = { right: 12, top: 28 };
const DRAGGED = { x: 30, y: 20 };
const OVERLAY_W = 152;
const OVERLAY_H = 120;

type Person = { name: string; color: string; track: number; me?: boolean };
const person = ({ name, color }: Person) => ({ name, color });

function OverlayWindow({ people, roster, numbers }: { people: Person[]; roster: boolean; numbers: boolean }) {
  return (
    <div className="overflow-hidden rounded-[9px] border border-white/10 bg-background/95">
      <div className="flex h-[26px] items-center justify-between px-2">
        <span className="text-[10px] font-semibold">Nightfall</span>
        <ChevronUp className="size-3 text-muted-foreground" />
      </div>
      <AnimatePresence initial={false}>
        {roster && (
          <motion.div
            key="roster"
            className="overflow-hidden"
            initial={{ height: 0, opacity: 0 }}
            animate={{ height: "auto", opacity: 1 }}
            exit={{ height: 0, opacity: 0 }}
            transition={FOLD}
          >
            <div className="border-t border-white/10 px-1 py-1">
              {people.map((p) => {
                const track = numbers ? t("trackN", { n: p.track }) : TRACKS[p.track - 1];
                return (
                  <div key={p.track} className="flex h-5 items-center gap-1.5 px-1">
                    <span
                      className="grid size-3.5 shrink-0 place-items-center rounded-full text-[7px] font-semibold transition-colors duration-300"
                      style={{ backgroundColor: p.color, color: inkFor(p.color) }}
                    >
                      {initials(p.name)}
                    </span>
                    <span className="flex min-w-0 flex-1 items-baseline gap-1">
                      <span className="truncate text-[10px] font-medium">{p.name}</span>
                      {p.me && <span className="shrink-0 text-[9px] text-muted-foreground">{t("youBadge")}</span>}
                    </span>
                    <span className="shrink-0 text-[9px] text-muted-foreground tabular-nums">
                      <SwapText value={track}>{track}</SwapText>
                    </span>
                  </div>
                );
              })}
            </div>
          </motion.div>
        )}
      </AnimatePresence>
      <div className="flex h-[22px] items-center gap-2 border-t border-white/10 pr-2 text-foreground/65">
        <span className="flex flex-1 items-center justify-center gap-1">
          <Flag className="size-2.5" />
          <span className="text-[9px] font-medium">{t("markerTool")}</span>
        </span>
        <MessageCircle className="size-2.5" />
        <StickyNote className="size-2.5" />
      </div>
    </div>
  );
}

export function OverlayPicture({ className }: { className?: string }) {
  const [ref, size] = useSize();
  // Drawn once it is measured, so everything starts out in its place.
  const [measured, setMeasured] = useState(false);
  useLayoutEffect(() => setMeasured(true), []);
  return (
    <div ref={ref} aria-hidden="true" className={cn("relative shrink-0 overflow-hidden select-none", className)}>
      {measured && <Scene {...size} />}
    </div>
  );
}

function Scene({ w, h }: { w: number; h: number }) {
  const overlay = useOverlaySettings();
  const profile = useProfile();
  const scale = w / W;
  // What is on when the page opens is simply there.
  const open = useRef(false);
  useEffect(() => void (open.current = true), []);
  const from = (at: typeof BASSIST_AT) => (open.current ? near(at) : at);
  const me: Person = { name: profile.name.trim() || t("youBadge"), color: profile.color, track: 1, me: true };
  const colors = companions(me.color);
  const names = companionNames();
  const bassist: Person = { name: names.bassist, color: colors.bassist, track: 2 };
  const singer: Person = { name: names.singer, color: colors.singer, track: 3 };
  // A low picture gives up the ruler, so the people and the window still fit.
  const lift = Math.round(Math.min(RULER * scale, Math.max(0, CORNER.top + OVERLAY_H + 8 - h)));
  // Dragged as far as it covers nobody.
  const beside = w - CORNER.right - OVERLAY_W - (EDITED_X + EDITED_W) * scale - 6;
  const below = h - 8 - (CORNER.top - lift + OVERLAY_H);
  const place = overlay.rememberPos
    ? {
        // On whole pixels: in between, WebKit shifts the names in it by part of one
        // whenever something next to them animates.
        x: -Math.round(Math.max(0, Math.min(DRAGGED.x, beside))),
        y: Math.round(Math.max(0, Math.min(DRAGGED.y, below))),
      }
    : { x: 0, y: 0 };
  const view = `translateY(${-lift}px) scale(${scale})`;

  return (
    <>
      <div className="absolute top-0 left-0 origin-top-left" style={{ width: W, height: H, transform: view }}>
        <Grid />
        <Panel />
        <Tracks />
        <Item {...EDITED} sound="bass" seed={31} />
        <AnimatePresence initial={false}>
          {overlay.tint && (
            <motion.div
              key="mark"
              className="absolute inset-0"
              initial={{ opacity: 0 }}
              animate={{ opacity: 1, transition: { duration: 0.15 } }}
              exit={{ opacity: 0, transition: { duration: 0.3 } }}
            >
              <span
                className="absolute rounded-[3px] bg-black/30"
                style={{ left: EDITED_X, top: EDITED_Y, width: EDITED_W, height: ITEM }}
              />
              <Box x={EDITED_X} y={EDITED_Y} w={EDITED_W} color={bassist.color} />
            </motion.div>
          )}
        </AnimatePresence>
      </div>

      {/* The project runs out into the page below it, the people in it and their
          note don't. */}
      <div className="absolute inset-x-0 bottom-0 h-[42%] bg-linear-to-t from-background to-transparent" />

      <div className="absolute top-0 left-0 origin-top-left" style={{ transform: view }}>
        <AnimatePresence initial={false}>
          {overlay.notes && (
            <motion.div
              key="note"
              initial={{ opacity: 0 }}
              animate={{ opacity: 1 }}
              exit={{ opacity: 0 }}
              transition={{ duration: 0.18 }}
            >
              <Slip {...NOTE_AT} color={singer.color}>
                Take 3?
              </Slip>
            </motion.div>
          )}
        </AnimatePresence>
        <AnimatePresence initial={false}>
          {overlay.cursors && <Peer key="singer" {...person(singer)} from={from(SINGER_AT)} to={SINGER_AT} />}
          {overlay.cursors && <Peer key="bassist" {...person(bassist)} from={from(BASSIST_AT)} to={BASSIST_AT} />}
        </AnimatePresence>
      </div>

      <AnimatePresence initial={false}>
        {overlay.hud && (
          <motion.div
            key="overlay"
            className="absolute"
            style={{ right: CORNER.right, top: CORNER.top - lift, width: OVERLAY_W }}
            initial={{ opacity: 0, scale: 0.96, ...place }}
            animate={{ opacity: 1, scale: 1, ...place }}
            exit={{ opacity: 0, scale: 0.96 }}
            transition={{ ...MOVE, opacity: { duration: 0.18 } }}
          >
            <OverlayWindow people={[me, bassist, singer]} roster={overlay.roster} numbers={overlay.trackNumbersOnly} />
          </motion.div>
        )}
      </AnimatePresence>
    </>
  );
}
