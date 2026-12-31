import { describe, expect, it } from "vitest";
import { osReason } from "./osReason";

describe("osReason", () => {
  it("says the usual ones in the app's words, by the system's number", () => {
    expect(osReason("Zugriff verweigert (os error 5)", true)).toMatch(/isn’t allowed/);
    expect(osReason("The process cannot access the file. (os error 32)", true)).toMatch(/Another program/);
    expect(osReason("Permission denied (os error 13)", false)).toMatch(/isn’t allowed/);
    expect(osReason("No such file or directory (os error 2)", false)).toMatch(/no longer there/);
    expect(osReason("invalid project folder")).toMatch(/no longer there/);
  });

  it("doesn't mix the systems up", () => {
    expect(osReason("Input/output error (os error 5)", false)).toBe("Input/output error (os error 5)");
  });

  it("takes the system's own sentence out of the Trash's notation", () => {
    const raw = 'Error during a `trash` operation: Unknown { description: "“Song” couldn’t be moved to the \\"Trash\\"." }';
    expect(osReason(raw, false)).toBe("“Song” couldn’t be moved to the \"Trash\".");
  });

  it("passes everything else on as it is", () => {
    expect(osReason("another copy is running")).toBe("another copy is running");
  });
});
