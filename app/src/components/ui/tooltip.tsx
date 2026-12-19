"use client"

import * as React from "react"
import { Tooltip as TooltipPrimitive } from "radix-ui"

import { cn } from "@/lib/utils"

function TooltipProvider({
  delayDuration = 0,
  ...props
}: React.ComponentProps<typeof TooltipPrimitive.Provider>) {
  return (
    <TooltipPrimitive.Provider
      data-slot="tooltip-provider"
      delayDuration={delayDuration}
      {...props}
    />
  )
}

function Tooltip({
  ...props
}: React.ComponentProps<typeof TooltipPrimitive.Root>) {
  return <TooltipPrimitive.Root data-slot="tooltip" {...props} />
}

function TooltipTrigger({
  ...props
}: React.ComponentProps<typeof TooltipPrimitive.Trigger>) {
  return <TooltipPrimitive.Trigger data-slot="tooltip-trigger" {...props} />
}

function TooltipContent({
  className,
  sideOffset = 0,
  children,
  ...props
}: React.ComponentProps<typeof TooltipPrimitive.Content>) {
  return (
    <TooltipPrimitive.Portal>
      <TooltipPrimitive.Content
        data-slot="tooltip-content"
        sideOffset={sideOffset}
        className={cn(
          // The tooltip itself only fades, like the app's popups (ui/pop.tsx):
          // its text never sits under a transform, so it can't jump by a pixel
          // when one ends. The transparent border keeps the paddings those of
          // a bordered box.
          "group/tip relative isolate z-50 w-fit border border-transparent px-3 py-1.5 text-xs text-balance text-foreground motion-reduce:animate-none",
          "data-[state=delayed-open]:animate-in data-[state=delayed-open]:duration-220 data-[state=delayed-open]:ease-[cubic-bezier(0.16,1,0.3,1)] data-[state=delayed-open]:fade-in-0",
          "data-[state=closed]:animate-out data-[state=closed]:duration-160 data-[state=closed]:ease-[cubic-bezier(0.4,0,1,1)] data-[state=closed]:fade-out-0",
          className
        )}
        {...props}
      >
        <span
          aria-hidden="true"
          className={cn(
            // Dark like the surfaces around it, set apart by its border and
            // shadow. After the wait it settles out of the trigger's direction;
            // moving on to the next tooltip within the skip window (instant-open)
            // has nothing to announce, so that one just appears. It leaves the
            // way it came, a little quicker.
            "pointer-events-none absolute -inset-px -z-10 origin-(--radix-tooltip-content-transform-origin) rounded-lg border border-border bg-background shadow-lg motion-reduce:animate-none",
            "group-data-[state=delayed-open]/tip:animate-in group-data-[state=delayed-open]/tip:duration-220 group-data-[state=delayed-open]/tip:ease-[cubic-bezier(0.16,1,0.3,1)] group-data-[state=delayed-open]/tip:zoom-in-[0.97]",
            "group-data-[side=bottom]/tip:slide-in-from-top-1 group-data-[side=top]/tip:slide-in-from-bottom-1 group-data-[side=left]/tip:slide-in-from-right-1 group-data-[side=right]/tip:slide-in-from-left-1",
            "group-data-[state=closed]/tip:animate-out group-data-[state=closed]/tip:duration-160 group-data-[state=closed]/tip:ease-[cubic-bezier(0.4,0,1,1)] group-data-[state=closed]/tip:zoom-out-[0.97]",
            "group-data-[side=bottom]/tip:slide-out-to-top-[3px] group-data-[side=top]/tip:slide-out-to-bottom-[3px] group-data-[side=left]/tip:slide-out-to-right-[3px] group-data-[side=right]/tip:slide-out-to-left-[3px]"
          )}
        />
        {children}
      </TooltipPrimitive.Content>
    </TooltipPrimitive.Portal>
  )
}

export { Tooltip, TooltipTrigger, TooltipContent, TooltipProvider }
