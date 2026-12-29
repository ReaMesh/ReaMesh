import { describe, expect, it } from "vitest";
import { changedPorts } from "./ctlSocket";

describe("changedPorts", () => {
  it("names a port whose token file is new or was written again", () => {
    expect(changedPorts({}, { "47415": "1" })).toEqual([47415]);
    expect(changedPorts({ "47415": "1", "47416": "5" }, { "47415": "2", "47416": "5" })).toEqual([47415]);
  });

  it("stays quiet when nothing changed or a file went away", () => {
    expect(changedPorts({ "47415": "1" }, { "47415": "1" })).toEqual([]);
    expect(changedPorts({ "47415": "1" }, {})).toEqual([]);
  });
});
