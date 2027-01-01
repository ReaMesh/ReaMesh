import { useEffect, useState } from "react";

/** Whether `on` has held for `ms`. */
export function useHeld(on: boolean, ms: number): boolean {
  const [held, setHeld] = useState(false);
  useEffect(() => {
    if (!on) return;
    const id = setTimeout(() => setHeld(true), ms);
    return () => {
      clearTimeout(id);
      setHeld(false);
    };
  }, [on, ms]);
  return on && held;
}
