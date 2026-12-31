import { describe, expect, it } from "vitest";
import {
  cleanRelativeFolder,
  expandFolderTemplate,
  getMediaFolder,
  leavesProject,
  setMediaFolder,
} from "./mediaFolder";

describe("cleanRelativeFolder", () => {
  it("keeps folders inside the project", () => {
    expect(cleanRelativeFolder("Media")).toBe("Media");
    expect(cleanRelativeFolder("Audio\\Takes/")).toBe("Audio/Takes");
    expect(cleanRelativeFolder("a//b")).toBe("a/b");
  });

  it("refuses anything that could leave it", () => {
    for (const bad of ["", "/Users/x/Media", "\\\\server\\share", "C:\\Media", "../Media", "Media/..", "Media.", "Me|dia"]) {
      expect(cleanRelativeFolder(bad)).toBe("");
    }
  });
});

describe("leavesProject", () => {
  it("catches full paths and ways up", () => {
    for (const out of [
      "/Users/alex/Desktop",
      "  /Volumes/Audio",
      "\\\\server\\share",
      "\\Audio",
      "C:\\Audio",
      "d:/Audio",
      "~",
      "~/Music",
      "..",
      "../Media",
      "Audio/../../Media",
      "Audio\\..\\..",
      "Audio/ .. /x",
      "/$project",
    ]) {
      expect(leavesProject(out), out).toBe(true);
    }
  });

  it("leaves folders inside the project alone", () => {
    for (const inside of ["", "Media", "Audio/Takes/", "$project Media", "$author/$date", "a..b", "Takes ~ old"]) {
      expect(leavesProject(inside), inside).toBe(false);
    }
  });

  it("is asked before the placeholders are filled in", () => {
    // An author nobody set leaves the separator in front, which is no full path.
    const values = { project: "Night/fall", author: "", at: new Date(2026, 0, 2, 3, 4) };
    expect(leavesProject("$author/$project")).toBe(false);
    expect(expandFolderTemplate("$author/$project", values)).toBe("Night-fall");
    // Filled in, a full path would pass for a folder in the project.
    expect(expandFolderTemplate("/Users/alex", values)).toBe("Users/alex");
  });
});

describe("getMediaFolder", () => {
  it("keeps a folder outside the project from being sent", () => {
    setMediaFolder({ mode: "custom", folder: "/Users/alex/Desktop" });
    expect(getMediaFolder()).toEqual({ mode: "custom", folder: "" });
    setMediaFolder({ folder: "Audio/$date" });
    expect(getMediaFolder()).toEqual({ mode: "custom", folder: "Audio/$date" });
  });
});
