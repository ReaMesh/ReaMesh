import { describe, expect, it } from "vitest";
import { radioStep } from "@/lib/radioKeys";

describe("radioStep", () => {
  it("goes through the options and starts over past either end", () => {
    expect(radioStep("ArrowRight", 0, 3)).toBe(1);
    expect(radioStep("ArrowDown", 2, 3)).toBe(0);
    expect(radioStep("ArrowLeft", 0, 3)).toBe(2);
    expect(radioStep("ArrowUp", 2, 3)).toBe(1);
  });
  it("jumps to the ends and leaves other keys alone", () => {
    expect(radioStep("Home", 2, 3)).toBe(0);
    expect(radioStep("End", 0, 3)).toBe(2);
    expect(radioStep("Enter", 0, 3)).toBeUndefined();
  });
});
