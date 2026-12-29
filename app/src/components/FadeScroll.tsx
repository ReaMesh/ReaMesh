import { useImperativeHandle, useLayoutEffect, useRef, type ReactNode, type Ref } from "react";
import { isMac } from "@/lib/platform";
import { cn } from "@/lib/utils";

/** How far in from an edge the page is faded at most. */
const FADE = 28;

/** The scrolling part of a page between what stands at its top and its bottom.
 *  What goes on past an edge fades out there, the more of it the softer, so
 *  nothing looks cut off and an edge without anything behind it stays clean. */
export function FadeScroll({
  ref,
  hanging = false,
  fit = false,
  className,
  children,
}: {
  /** The element that scrolls. */
  ref?: Ref<HTMLDivElement>;
  /** From its lower end, where it stays by itself while the page grows: 0 is
   *  the end, further up is negative. */
  hanging?: boolean;
  /** Only as tall as its page while there is room: what comes after it follows
   *  right below and stays in sight. */
  fit?: boolean;
  className?: string;
  children: ReactNode;
}) {
  const pane = useRef<HTMLDivElement>(null);
  useImperativeHandle(ref, () => pane.current!, []);
  const page = useRef<HTMLDivElement>(null);
  useLayoutEffect(() => {
    const el = pane.current;
    if (!el || !page.current) return;
    const fade = () => {
      const hidden = el.scrollHeight - el.clientHeight;
      const above = hanging ? hidden + el.scrollTop : el.scrollTop;
      const below = hidden - above;
      const px = (past: number) => `${Math.min(FADE, Math.max(0, past))}px`;
      el.style.setProperty("--above", px(above));
      el.style.setProperty("--below", px(below));
    };
    fade();
    el.addEventListener("scroll", fade, { passive: true });
    const ro = new ResizeObserver(fade);
    ro.observe(el);
    ro.observe(page.current);
    return () => {
      el.removeEventListener("scroll", fade);
      ro.disconnect();
    };
  }, [hanging]);
  return (
    <div
      ref={pane}
      className={cn(
        // What is scrolled to stops short of the faded edges.
        "flex min-h-0 scroll-py-7 overflow-x-hidden overflow-y-auto",
        !fit && "flex-1",
        hanging ? "flex-col-reverse [overflow-anchor:none]" : "flex-col",
        "[mask-image:linear-gradient(transparent,#000_var(--above),#000_calc(100%-var(--below)),transparent)]",
        !isMac && "scroll-slim",
      )}
    >
      {/* As wide as the window allows whether or not there is a scrollbar: it
          lies in the page's margin instead of pushing the cards. */}
      <div ref={page} className={cn("ml-4 flex w-[calc(100vw-2rem)] shrink-0 flex-col", className)}>
        {children}
      </div>
    </div>
  );
}
