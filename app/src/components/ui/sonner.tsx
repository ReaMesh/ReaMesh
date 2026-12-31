import { useLayoutEffect, useState } from "react";
import { Toaster as Sonner, useSonner, type ToasterProps } from "sonner";

/** Under the title bar. */
const TOP = 50;

/** A screen that has its way back or its topics at the top marks them with
 *  `data-toasts-below`: a message must not cover what leads away from there. */
function useTop() {
  const { toasts } = useSonner();
  const [top, setTop] = useState(TOP);
  useLayoutEffect(() => {
    if (toasts.length === 0) return;
    const ends = [...document.querySelectorAll("[data-toasts-below]")].map((el) => el.getBoundingClientRect().bottom);
    setTop(Math.max(TOP, ...ends.map((y) => Math.round(y) + 6)));
  }, [toasts]);
  return top;
}

// Always dark: the app has a single charcoal theme.
const Toaster = ({ ...props }: ToasterProps) => {
  const top = useTop();
  return (
    <Sonner
      theme="dark"
      // Never over the bottom action button.
      position="top-center"
      offset={{ top }}
      mobileOffset={{ top }}
      visibleToasts={2}
      // Two at once sit one under the other, both readable, instead of
      // stacking into each other.
      expand
      toastOptions={{
        // Regular text; only the names inside are bold.
        classNames: { title: "font-normal!" },
        style: {
          background: "var(--popover)",
          color: "var(--popover-foreground)",
          border: "1px solid var(--border)",
          borderRadius: "10px",
          padding: "12px 14px",
          // Flat like the rest of the app: the border sets it apart.
          boxShadow: "none",
        },
        // A toast's action is a side door, not the screen's main button.
        actionButtonStyle: {
          background: "var(--secondary)",
          color: "var(--secondary-foreground)",
        },
      }}
      {...props}
    />
  );
};

export { Toaster };
