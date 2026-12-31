import * as React from "react"
import { XIcon } from "lucide-react"
import { Dialog as DialogPrimitive } from "radix-ui"

import { cn } from "@/lib/utils"
import { focusedBefore } from "@/lib/focus"
import { t } from "@/lib/i18n"
import { Button } from "@/components/ui/button"

function Dialog({
  ...props
}: React.ComponentProps<typeof DialogPrimitive.Root>) {
  return <DialogPrimitive.Root data-slot="dialog" {...props} />
}

function DialogTrigger({
  ...props
}: React.ComponentProps<typeof DialogPrimitive.Trigger>) {
  return <DialogPrimitive.Trigger data-slot="dialog-trigger" {...props} />
}

function DialogPortal({
  ...props
}: React.ComponentProps<typeof DialogPrimitive.Portal>) {
  return <DialogPrimitive.Portal data-slot="dialog-portal" {...props} />
}

function DialogClose({
  ...props
}: React.ComponentProps<typeof DialogPrimitive.Close>) {
  return <DialogPrimitive.Close data-slot="dialog-close" {...props} />
}

function DialogOverlay({
  className,
  ...props
}: React.ComponentProps<typeof DialogPrimitive.Overlay>) {
  return (
    <DialogPrimitive.Overlay
      data-slot="dialog-overlay"
      className={cn(
        "dialog-scrim fixed inset-0 z-50 bg-black/50",
        className
      )}
      {...props}
    />
  )
}

function DialogContent({
  className,
  children,
  showCloseButton = true,
  onOpenAutoFocus,
  onCloseAutoFocus,
  ...props
}: React.ComponentProps<typeof DialogPrimitive.Content> & {
  showCloseButton?: boolean
}) {
  const opener = React.useRef<HTMLElement | null>(null)
  return (
    <DialogPortal data-slot="dialog-portal">
      <DialogOverlay />
      <DialogPrimitive.Content
        data-slot="dialog-content"
        className={cn(
          // Sized for the 420px app window: the stock `sm:` breakpoints
          // never fire here, so the layout is stated outright instead. Never
          // taller than the window: a long dialog scrolls instead of losing
          // its title and buttons past the edges. The rise in and out lives
          // in index.css (`dialog-panel`).
          "dialog-panel fixed top-[50%] left-[50%] isolate z-50 flex max-h-[calc(100%-3.75rem)] w-[calc(100%-2rem)] max-w-[372px] translate-x-[-50%] translate-y-[-50%] flex-col outline-none"
        )}
        // Open with focus on the dialog itself, not on its first button: a
        // ring around "Cancel" the moment a dialog appears reads as a choice
        // already made. Tab still walks the controls from the top.
        onOpenAutoFocus={(e) => {
          opener.current = focusedBefore()
          onOpenAutoFocus?.(e)
          if (e.defaultPrevented) return
          e.preventDefault()
          ;(e.currentTarget as HTMLElement | null)?.focus()
        }}
        // Most dialogs here are opened by state, without a Radix trigger to go
        // back to. If what opened it is gone, the screen takes the focus.
        onCloseAutoFocus={(e) => {
          onCloseAutoFocus?.(e)
          if (e.defaultPrevented) return
          e.preventDefault()
          const el = opener.current
          if (el?.isConnected && !el.matches(":disabled")) el.focus()
          else document.querySelector<HTMLElement>("main")?.focus({ preventScroll: true })
        }}
        {...props}
        // Enter while nothing inside has focus presses the dialog's default
        // button (marked `data-default`), so a dialog that opens with focus on
        // itself still answers to the keyboard. A focused control keeps Enter.
        onKeyDown={(e) => {
          props.onKeyDown?.(e)
          if (e.defaultPrevented || e.key !== "Enter" || e.target !== e.currentTarget) return
          const btn = (e.currentTarget as HTMLElement).querySelector<HTMLButtonElement>(
            "button[data-default]"
          )
          if (!btn || btn.disabled) return
          e.preventDefault()
          btn.click()
        }}
      >
        {/* What the dialog is drawn on, apart from its content so that it can
            grow on the way in without the text growing with it (index.css).
            No shadow: the dimmed backdrop already sets the dialog apart. */}
        <span
          aria-hidden="true"
          className="dialog-surface pointer-events-none absolute inset-0 -z-10 rounded-2xl border bg-popover"
        />
        <div
          className={cn(
            // The transparent border stands in for the surface's, so the
            // content sits where it did inside a bordered box. grid-cols-1
            // (= minmax(0, 1fr)) keeps one long nowrap row, like a plugin
            // name, from widening the column past the dialog's edge.
            "scroll-slim relative grid min-h-0 grid-cols-1 gap-4 overflow-y-auto rounded-2xl border border-transparent p-5",
            className
          )}
        >
          {children}
          {showCloseButton && (
            <DialogPrimitive.Close
              data-slot="dialog-close"
              className="absolute top-3.5 right-3.5 grid size-6 place-items-center rounded-md opacity-60 ring-offset-background transition-opacity hover:opacity-100 focus-visible:ring-2 focus-visible:ring-ring focus-visible:ring-offset-2 focus-visible:outline-hidden disabled:pointer-events-none data-[state=open]:bg-accent data-[state=open]:text-muted-foreground [&_svg]:pointer-events-none [&_svg]:shrink-0 [&_svg:not([class*='size-'])]:size-4"
            >
              <XIcon aria-hidden="true" />
              <span className="sr-only">{t("close")}</span>
            </DialogPrimitive.Close>
          )}
        </div>
      </DialogPrimitive.Content>
    </DialogPortal>
  )
}

function DialogHeader({ className, ...props }: React.ComponentProps<"div">) {
  return (
    <div
      data-slot="dialog-header"
      className={cn("flex flex-col gap-1.5 pr-6 text-left", className)}
      {...props}
    />
  )
}

function DialogFooter({
  className,
  showCloseButton = false,
  children,
  ...props
}: React.ComponentProps<"div"> & {
  showCloseButton?: boolean
}) {
  return (
    <div
      data-slot="dialog-footer"
      className={cn(
        // Side by side, equal width, primary on the right.
        "flex gap-2 [&>button]:h-9 [&>button]:flex-1",
        className
      )}
      {...props}
    >
      {children}
      {showCloseButton && (
        <DialogPrimitive.Close asChild>
          <Button variant="outline">{t("close")}</Button>
        </DialogPrimitive.Close>
      )}
    </div>
  )
}

function DialogTitle({
  className,
  ...props
}: React.ComponentProps<typeof DialogPrimitive.Title>) {
  return (
    <DialogPrimitive.Title
      data-slot="dialog-title"
      className={cn("text-[15px] leading-snug font-semibold", className)}
      {...props}
    />
  )
}

function DialogDescription({
  className,
  ...props
}: React.ComponentProps<typeof DialogPrimitive.Description>) {
  return (
    <DialogPrimitive.Description
      data-slot="dialog-description"
      className={cn("text-[12.5px] leading-relaxed text-muted-foreground", className)}
      {...props}
    />
  )
}

/** Fact sheet inside a dialog: label left, value right, hairlines between. */
function DialogFacts({ className, ...props }: React.ComponentProps<"dl">) {
  return (
    <dl
      className={cn(
        "flex flex-col divide-y divide-white/[0.07] rounded-xl bg-white/[0.04] px-3",
        className
      )}
      {...props}
    />
  )
}

function DialogFact({
  label,
  children,
}: {
  label: React.ReactNode
  children: React.ReactNode
}) {
  return (
    <div className="flex min-h-9 items-center justify-between gap-3 py-2 text-[12.5px]">
      <dt className="shrink-0 text-muted-foreground">{label}</dt>
      <dd className="flex min-w-0 items-center gap-2 text-right font-medium">{children}</dd>
    </div>
  )
}

export {
  Dialog,
  DialogFact,
  DialogFacts,
  DialogClose,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogOverlay,
  DialogPortal,
  DialogTitle,
  DialogTrigger,
}
