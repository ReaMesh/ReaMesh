import { createContext, useContext, useEffect, useRef, useState, type ReactNode } from "react";
import { Undo2 } from "lucide-react";
import {
  AnimatePresence,
  animate,
  motion,
  useInView,
  useMotionValue,
  useReducedMotion,
  useTransform,
  type MotionValue,
} from "motion/react";
import { Button } from "@/components/ui/button";
import { BackHeader } from "@/components/BackHeader";
import { FadeScroll } from "@/components/FadeScroll";
import { BottomBar, ScreenTitle } from "@/components/Group";
import { PeerAvatar } from "@/components/PeerAvatar";
import {
  Arrangement,
  BAR,
  Box,
  Grid,
  H,
  ITEM,
  Item,
  Panel,
  Pointer,
  RULER,
  ROW,
  Slip,
  W,
  atBar,
  companionNames,
  companions,
  rowTop,
  useSize,
  type Pt,
} from "@/components/ProjectParts";
import { useAnswerKeys } from "@/lib/answerKeys";
import { inkFor } from "@/lib/colors";
import { t } from "@/lib/i18n";
import { PALETTE, useProfile } from "@/lib/profile";
import { SETTINGS_TABS } from "@/lib/settingsTab";
import type { Peer } from "@/lib/types";
import { useAppVersion } from "@/lib/updater";
import { cn } from "@/lib/utils";
import { TOPICS } from "@/settings/SettingsTabs";

// What is new since the last release, each with its name as the app uses it, a line
// and a picture. Shown once in front of the Lobby (lib/whatsNew.ts), and from Settings.

const person = (id: string, color: string): Peer => ({ id, name: id, color, is_self: false, is_owner: false, track: 0, rtt: 0 });

/** A mouse goes off quickly and takes its time to arrive. */
const REACH = [0.42, 0, 0.2, 1] as const;
/** With a button held it is steadier. */
const HAUL = [0.45, 0, 0.25, 1] as const;

/** Someone's pointer: where it is, and its button. */
function useMouse(at: Pt) {
  const x = useMotionValue(at.x);
  const y = useMotionValue(at.y);
  const [down, setDown] = useState(false);
  return { x, y, down, setDown };
}
type Mouse = ReturnType<typeof useMouse>;

type Stage = {
  wait: (ms: number) => Promise<void>;
  /** Takes the mouse to `to` in a slight arc: a wrist turns, it never draws a straight line. */
  move: (mouse: Mouse, to: Pt, seconds: number, held?: boolean) => Promise<void>;
};

/** Whether the picture around has been scrolled into view. */
const Seen = createContext(false);

/** Plays `story` once, from when its picture is in view. It stops where it is when
 *  the page closes. With reduced motion there is only how it ends. */
function useStory(story: (stage: Stage) => Promise<unknown>, end: () => void) {
  const still = useReducedMotion();
  const seen = useContext(Seen);
  const latest = useRef({ story, end });
  latest.current = { story, end };
  useEffect(() => {
    if (still) {
      latest.current.end();
      return;
    }
    if (!seen) return;
    const stops = new Set<() => void>();
    const wait = (ms: number) =>
      new Promise<void>((done) => {
        const id = setTimeout(done, ms);
        stops.add(() => clearTimeout(id));
      });
    const move: Stage["move"] = ({ x, y }, to, seconds, held = false) =>
      new Promise<void>((done) => {
        const from = { x: x.get(), y: y.get() };
        const bend = held ? 0.03 : 0.14;
        const mid = {
          x: (from.x + to.x) / 2 + (to.y - from.y) * bend,
          y: (from.y + to.y) / 2 - (to.x - from.x) * bend,
        };
        const on = (k: number, a: number, b: number, c: number) => (1 - k) ** 2 * a + 2 * k * (1 - k) * b + k * k * c;
        const run = animate(0, 1, {
          duration: seconds,
          ease: held ? HAUL : REACH,
          onUpdate: (k) => {
            x.set(on(k, from.x, mid.x, to.x));
            y.set(on(k, from.y, mid.y, to.y));
          },
          onComplete: done,
        });
        stops.add(() => run.stop());
      });
    void latest.current.story({ wait, move });
    return () => stops.forEach((stop) => stop());
  }, [still, seen]);
}

const put = ({ x, y }: Mouse, at: Pt) => {
  x.jump(at.x);
  y.jump(at.y);
};

/** These go faster than the pointers in the other pictures, so the tag keeps closer. */
const TRAIL = { stiffness: 2600, damping: 102 };

function Hand({ who, mouse }: { who: Peer; mouse: Mouse }) {
  return <Pointer name={who.name} color={who.color} x={mouse.x} y={mouse.y} down={mouse.down} end={W - 4} trail={TRAIL} />;
}

/** The project, as wide as the picture, with `middle` at half its height. */
function Project({ middle, children }: { middle: number; children: ReactNode }) {
  const [ref, size] = useSize();
  const scale = size.w / W;
  const y = Math.max(size.h - H * scale, Math.min(0, size.h / 2 - middle * scale));
  return (
    <div ref={ref} className="relative h-full overflow-hidden">
      <div
        className="absolute top-0 left-0 origin-top-left"
        style={{ width: W, height: H, transform: `translateY(${y}px) scale(${scale})` }}
      >
        <Grid />
        <Panel />
        {children}
      </div>
    </div>
  );
}

const NOTE: Pt = { x: atBar(8), y: rowTop(3) + ITEM - 1 };
const NOTE_FROM: Pt = { x: atBar(14) + 4, y: rowTop(4) + 24 };
/** High enough that the name doesn't cover the note. */
const NOTE_PRESS: Pt = { x: NOTE.x + 22, y: rowTop(3) + 5 };
const NOTE_AFTER: Pt = { x: NOTE.x + 76, y: rowTop(3) + 25 };

/** The singer sticks a note under an item. */
function Note({ singer }: { singer: Peer }) {
  const mouse = useMouse(NOTE_FROM);
  const [stuck, setStuck] = useState(false);
  useStory(
    async ({ wait, move }) => {
      await wait(450);
      await move(mouse, NOTE_PRESS, 0.85);
      await wait(160);
      mouse.setDown(true);
      await wait(130);
      mouse.setDown(false);
      await wait(180);
      setStuck(true);
      await wait(420);
      await move(mouse, NOTE_AFTER, 0.6);
    },
    () => {
      put(mouse, NOTE_AFTER);
      setStuck(true);
    },
  );
  return (
    <Project middle={rowTop(3) + ITEM / 2 + 8}>
      <Arrangement />
      <motion.div
        className="absolute"
        style={{ left: NOTE.x, top: NOTE.y, transformOrigin: "0 0" }}
        initial={false}
        animate={{ opacity: stuck ? 1 : 0, scaleY: stuck ? 1 : 0.4 }}
        transition={{ duration: 0.25, ease: [0.16, 1, 0.3, 1] }}
      >
        <Slip x={0} y={0} color={singer.color}>
          Take 3?
        </Slip>
      </motion.div>
      <Hand who={singer} mouse={mouse} />
    </Project>
  );
}

function Messages({ bassist, singer }: { bassist: Peer; singer: Peer }) {
  const messages = [
    { by: bassist, text: "Chorus 2x?" },
    { by: singer, text: "Ok" },
    { by: bassist, text: "Take 3!" },
  ];
  return (
    <div className="flex h-full flex-col justify-center gap-2 px-4">
      {messages.map(({ by, text }) => (
        <div key={text} className="flex items-center gap-2.5">
          <PeerAvatar peer={by} size="sm" />
          <span className="min-w-0 flex-1">
            <span className="block text-[12px] leading-4 font-semibold">{by.name}</span>
            <span className="block truncate text-[13px] leading-[17px]">{text}</span>
          </span>
        </div>
      ))}
    </div>
  );
}

// You move an item, then the bassist moves his, and your undo takes back only yours.
const MINE = { row: 2, from: 1, to: 8, bars: 5 };
const HIS = { row: 1, from: 3, to: 9, bars: 6 };
type Move = typeof MINE;

const shift = (m: Move) => (m.to - m.from) * BAR;
const grip = (m: Move, moved = false): Pt => ({ x: atBar(moved ? m.to : m.from) + 44, y: rowTop(m.row) + (moved ? 17 : 14) });

const MY_START: Pt = { x: atBar(9), y: rowTop(2) + 12 };
const HIS_START: Pt = { x: atBar(13), y: rowTop(1) + 4 };
/** Where the two let their mouse rest afterwards, next to their items. */
const MY_REST: Pt = { x: atBar(MINE.to + MINE.bars) + 5, y: rowTop(MINE.row) + 10 };
const HIS_REST: Pt = { x: atBar(HIS.to) + 72, y: rowTop(HIS.row) + 12 };

function Moved({ move, x, color, children }: { move: Move; x: MotionValue<number>; color?: string; children: ReactNode }) {
  return (
    <motion.div className="absolute inset-0" style={{ x }}>
      {children}
      <AnimatePresence>
        {color && (
          <motion.div
            key="box"
            initial={{ opacity: 0 }}
            animate={{ opacity: 1 }}
            exit={{ opacity: 0 }}
            transition={{ duration: 0.12 }}
          >
            <Box x={atBar(move.from)} y={rowTop(move.row)} w={move.bars * BAR - 1} color={color} />
          </motion.div>
        )}
      </AnimatePresence>
    </motion.div>
  );
}

/** An item that goes with the mouse holding it, and stays where that lets go. */
function useHeld(mouse: Mouse, move: Move) {
  const [touched, setTouched] = useState(false);
  const held = useRef(false);
  const left = useMotionValue(0);
  const x = useTransform(() => {
    const along = mouse.x.get() - grip(move).x;
    return held.current ? Math.min(shift(move), Math.max(0, along)) : left.get();
  });
  const press = () => {
    held.current = true;
    mouse.setDown(true);
    setTouched(true);
  };
  const release = () => {
    left.jump(shift(move));
    held.current = false;
    mouse.setDown(false);
  };
  return { x, left, touched, press, release };
}

function Undo({ me, bassist }: { me: Peer; bassist: Peer }) {
  const myMouse = useMouse(MY_START);
  const hisMouse = useMouse(HIS_START);
  const mine = useHeld(myMouse, MINE);
  const his = useHeld(hisMouse, HIS);
  const [undone, setUndone] = useState(false);
  useStory(
    async ({ wait, move }) => {
      const drag = async (mouse: Mouse, item: typeof mine, what: Move, rest: Pt) => {
        await move(mouse, grip(what), 0.75);
        await wait(140);
        item.press();
        await wait(110);
        await move(mouse, grip(what, true), 0.85, true);
        await wait(130);
        item.release();
        await wait(190);
        await move(mouse, rest, 0.55);
      };
      await wait(500);
      await Promise.all([
        drag(myMouse, mine, MINE, MY_REST),
        wait(900).then(() => drag(hisMouse, his, HIS, HIS_REST)),
      ]);
      await wait(450);
      // Undo is a key: the item goes back, the mouse stays where it is.
      setUndone(true);
      animate(mine.left, 0, { duration: 0.38, ease: [0.3, 0, 0.1, 1] });
    },
    () => {
      for (const item of [mine, his]) {
        item.press();
        item.release();
      }
      put(myMouse, MY_REST);
      put(hisMouse, HIS_REST);
      mine.left.jump(0);
      setUndone(true);
    },
  );
  return (
    <Project middle={RULER + 2 * ROW}>
      <Item row={0} from={0} bars={8} sound="drums" seed={11} />
      <Item row={0} from={8} bars={9} sound="drums" seed={23} />
      <Item row={3} from={2} bars={4} sound="vox" seed={71} />
      <Item row={3} from={7} bars={7} sound="vox" seed={73} />
      <motion.div
        className="absolute flex items-center justify-center rounded-[3px] border-[1.5px] border-dashed border-foreground/30 text-foreground/70"
        style={{ left: atBar(MINE.to), top: rowTop(MINE.row), width: MINE.bars * BAR - 1, height: ITEM }}
        initial={false}
        animate={{ opacity: undone ? 1 : 0 }}
        transition={{ duration: 0.25 }}
      >
        <Undo2 className="size-[18px]" />
      </motion.div>
      <Moved move={MINE} x={mine.x} color={mine.touched ? me.color : undefined}>
        <Item row={MINE.row} from={MINE.from} bars={MINE.bars} sound="vox" seed={79} />
      </Moved>
      <Moved move={HIS} x={his.x} color={his.touched ? bassist.color : undefined}>
        <Item row={HIS.row} from={HIS.from} bars={HIS.bars} sound="bass" seed={41} />
      </Moved>
      <Hand who={bassist} mouse={hisMouse} />
      <Hand who={me} mouse={myMouse} />
    </Project>
  );
}

const TAB_BASSIST_FROM: Pt = { x: atBar(12), y: rowTop(2) + 2 };
const TAB_BASSIST: Pt = { x: atBar(7) + 8, y: rowTop(1) + 12 };
const TAB_SINGER: Pt = { x: atBar(2) + 8, y: rowTop(2) + 10 };

/** REAPER's project tabs: your project is open, and a session comes in next to it. */
function Tabs({ bassist, singer }: { bassist: Peer; singer: Peer }) {
  const mouse = useMouse(TAB_BASSIST_FROM);
  const singerMouse = useMouse(TAB_SINGER);
  const [joined, setJoined] = useState(false);
  useStory(
    async ({ wait, move }) => {
      await wait(900);
      setJoined(true);
      await wait(700);
      await move(mouse, TAB_BASSIST, 0.9);
    },
    () => {
      put(mouse, TAB_BASSIST);
      setJoined(true);
    },
  );
  const tab = (name: string, on: boolean) => (
    <span
      className={cn(
        "flex h-full w-[104px] items-center px-3 text-[11px] font-medium transition-colors duration-200",
        on ? "bg-[#34343b] text-foreground" : "text-foreground/50",
      )}
    >
      {name}
    </span>
  );
  const fade = (on: boolean) => ({ initial: false, animate: { opacity: on ? 1 : 0 }, transition: { duration: 0.25 } });
  return (
    <div className="flex h-full flex-col">
      <div className="flex h-[26px] shrink-0 gap-px bg-[#1f1f24]">
        {tab("Demo", !joined)}
        <motion.div
          initial={false}
          animate={{ opacity: joined ? 1 : 0, x: joined ? 0 : -10 }}
          transition={{ duration: 0.3, ease: [0.16, 1, 0.3, 1] }}
        >
          {tab("Nightfall", joined)}
        </motion.div>
      </div>
      <div className="min-h-0 flex-1">
        <Project middle={RULER + 2.2 * ROW}>
          <motion.div {...fade(!joined)}>
            <Item row={1} from={0} bars={7} sound="bass" seed={43} />
            <Item row={2} from={4} bars={8} sound="vox" seed={47} />
            <Item row={3} from={0} bars={4} sound="vox" seed={53} />
          </motion.div>
          <motion.div {...fade(joined)}>
            <Arrangement />
            <Hand who={singer} mouse={singerMouse} />
            <Hand who={bassist} mouse={mouse} />
          </motion.div>
        </Project>
      </div>
    </div>
  );
}

/** Settings with its topics across the top, open at your name and color. It is made
 *  like the real page, but nothing in it can be clicked. */
function SettingsPage({ me }: { me: Peer }) {
  return (
    <div className="pointer-events-none flex flex-col items-center rounded-xl p-2 pb-4 ring-1 ring-white/[0.09] ring-inset">
      <div className="flex w-full gap-1">
        {SETTINGS_TABS.map((id, i) => {
          const { icon: Icon, label } = TOPICS[id];
          return (
            <span
              key={id}
              className={cn(
                "flex h-[50px] min-w-0 flex-1 flex-col items-center justify-center gap-[5px] rounded-xl",
                i === 0 ? "bg-foreground/[0.09]" : "text-muted-foreground",
              )}
            >
              <Icon className="size-[18px]" strokeWidth={1.75} />
              <span className="text-[11px] leading-none font-medium">{label()}</span>
            </span>
          );
        })}
      </div>
      <PeerAvatar peer={me} size="lg" className="mt-4" />
      <div className="mt-2 text-[14px] leading-5 font-medium">{me.name}</div>
      <div className="mt-2.5 flex gap-3">
        {PALETTE.map((color) => (
          <span key={color} className="grid size-[18px] place-items-center rounded-full" style={{ backgroundColor: color }}>
            {color === me.color && <span className="size-[7px] rounded-full" style={{ backgroundColor: inkFor(color) }} />}
          </span>
        ))}
      </div>
    </div>
  );
}

/** One new thing: what it is called, a line about it, and its picture. */
function Point({ name, line, children }: { name: string; line: string; children: ReactNode }) {
  const ref = useRef<HTMLDivElement>(null);
  const inView = useInView(ref, { once: true, amount: 0.7 });
  const still = useReducedMotion();
  return (
    <section>
      <h2 className="px-1 text-[15px] leading-5 font-semibold">{name}</h2>
      <p className="px-1 text-[13px] leading-[18px] text-pretty text-foreground/65">{line}</p>
      <div ref={ref} aria-hidden="true" className="mt-2.5 select-none">
        <Seen.Provider value={inView || !!still}>{children}</Seen.Provider>
      </div>
    </section>
  );
}

/** Around a picture. */
function Frame({ children }: { children: ReactNode }) {
  return <div className="h-[136px] overflow-hidden rounded-xl bg-card">{children}</div>;
}

/** The keys that scroll a page, wherever the focus is: nothing on this one takes it
 *  but the buttons around it. */
function useScrollKeys() {
  const pane = useRef<HTMLDivElement>(null);
  const still = useReducedMotion();
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const el = pane.current;
      if (!el || e.defaultPrevented || e.metaKey || e.ctrlKey || e.altKey) return;
      if (document.querySelector("[role=dialog], [role=menu]")) return;
      const page = el.clientHeight * 0.85;
      const by = {
        ArrowDown: 60,
        ArrowUp: -60,
        PageDown: page,
        PageUp: -page,
        End: el.scrollHeight,
        Home: -el.scrollHeight,
      }[e.key];
      if (by === undefined) return;
      e.preventDefault();
      el.scrollBy({ top: by, behavior: still || e.repeat ? "auto" : "smooth" });
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [still]);
  return pane;
}

export function WhatsNew(props: { onDone: () => void } | { onBack: () => void }) {
  const profile = useProfile();
  const me = person(profile.name.trim() || t("youBadge"), profile.color);
  const colors = companions(me.color);
  const names = companionNames();
  const bassist = person(names.bassist, colors.bassist);
  const singer = person(names.singer, colors.singer);
  // "1.5": the page is about the whole release, its later fixes included.
  const version = useAppVersion().split(".").slice(0, 2).join(".");
  const title = version ? t("whatsNewIn", { version }) : t("whatsNewTitle");
  const onDone = "onDone" in props ? props.onDone : undefined;
  useAnswerKeys(!!onDone, onDone, onDone);
  const pane = useScrollKeys();
  return (
    <div className="flex min-h-0 flex-1 flex-col">
      {"onBack" in props ? (
        <div className="shrink-0 px-4 pt-1 pb-3">
          <BackHeader screen="news" title={title} onBack={props.onBack} />
        </div>
      ) : (
        <ScreenTitle className="shrink-0 px-4 pt-1 pb-3 text-center">{title}</ScreenTitle>
      )}
      <FadeScroll ref={pane} className="gap-7 pt-1 pb-5">
        <Point name={t("notes")} line={t("whatsNewNotes")}>
          <Frame>
            <Note singer={singer} />
          </Frame>
        </Point>
        <Point name={t("chat")} line={t("whatsNewChat")}>
          <Frame>
            <Messages bassist={bassist} singer={singer} />
          </Frame>
        </Point>
        <Point name={t("undo")} line={t("whatsNewUndo")}>
          <Frame>
            <Undo me={me} bassist={bassist} />
          </Frame>
        </Point>
        <Point name={t("whatsNewTab")} line={t("whatsNewTabLine")}>
          <Frame>
            <Tabs bassist={bassist} singer={singer} />
          </Frame>
        </Point>
        <Point name={t("whatsNewLook")} line={t("whatsNewLookLine")}>
          <SettingsPage me={me} />
        </Point>
      </FadeScroll>
      {onDone && (
        <BottomBar>
          <Button className="flex-1" onClick={onDone}>
            {t("next")}
          </Button>
        </BottomBar>
      )}
    </div>
  );
}
