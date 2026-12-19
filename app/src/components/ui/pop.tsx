import { cn } from "@/lib/utils"

// How the app's small popups (the menus and popovers) come and go: the panel
// only fades, and what grows out of the trigger is a surface behind its text.
// Text under a scale sits between pixels while it moves and snaps to the grid
// when the transform ends. On a display scaled 125 or 150 % its lines then
// jump by a pixel, each on its own. The tooltips (ui/tooltip.tsx) are built
// the same way.
//
// The panel keeps a transparent border, so its paddings and widths are those
// of a bordered box, and the surface draws the visible border over it.

/** For the Radix content element. */
export const popPanel =
  "group/pop relative isolate z-50 border border-transparent outline-none duration-180 ease-[cubic-bezier(0.16,1,0.3,1)] motion-reduce:animate-none data-[state=closed]:animate-out data-[state=closed]:duration-120 data-[state=closed]:fade-out-0 data-[state=open]:animate-in data-[state=open]:fade-in-0"

/** The first child of that element. `className` names the transform origin
 *  (Radix's variable for the primitive in use) and a closing of its own, given
 *  to the panel too. */
export function PopSurface({ className }: { className?: string }) {
  return (
    <span
      aria-hidden="true"
      className={cn(
        "pointer-events-none absolute -inset-px -z-10 rounded-xl border bg-popover shadow-xl duration-180 ease-[cubic-bezier(0.16,1,0.3,1)] motion-reduce:animate-none group-data-[state=closed]/pop:animate-out group-data-[state=closed]/pop:duration-120 group-data-[state=closed]/pop:zoom-out-95 group-data-[state=open]/pop:animate-in group-data-[state=open]/pop:zoom-in-95",
        className
      )}
    />
  )
}
