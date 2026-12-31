import { describe, expect, it } from "vitest";
import { answerTo } from "./answerKeys";

describe("answerTo", () => {
  it("takes Return for yes and Escape for no", () => {
    expect(answerTo("Enter", 5000, false)).toBe("yes");
    expect(answerTo("Escape", 5000, false)).toBe("no");
    expect(answerTo(" ", 5000, false)).toBeNull();
  });
  it("leaves Return to a control that uses it", () => {
    expect(answerTo("Enter", 5000, true)).toBeNull();
    expect(answerTo("Escape", 5000, true)).toBe("no");
  });
  it("ignores a Return that was still meant for the page before", () => {
    expect(answerTo("Enter", 150, false)).toBeNull();
    expect(answerTo("Enter", 700, false)).toBe("yes");
    expect(answerTo("Escape", 150, false)).toBe("no");
  });
});
