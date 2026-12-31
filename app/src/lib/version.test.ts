import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { describe, expect, it } from "vitest";
import { MIN_REAPER } from "./format";
import { PROTO, compareVersions, protoSkew, versionSkew } from "./version";

// App, extension, core and relay release together under one version; the first
// three also under one PROTO.
// These keep the copies from drifting apart.
const repo = fileURLToPath(new URL("../../../", import.meta.url));
const read = (p: string) => readFileSync(repo + p, "utf8");
const protoIn = (p: string) => Number(/const PROTO: u32 = (\d+);/.exec(read(p))?.[1]);
const cargoVersion = (p: string) => /^version = "([^"]+)"/m.exec(read(p))?.[1];

describe("PROTO", () => {
  it("is the same in the core, the app backend and the webview", () => {
    expect(protoIn("rust/src/lib.rs")).toBe(PROTO);
    expect(protoIn("app/src-tauri/src/lib.rs")).toBe(PROTO);
  });
  it("orders other builds against ours", () => {
    expect(protoSkew(PROTO)).toBe("same");
    expect(protoSkew(PROTO + 1)).toBe("newer");
    expect(protoSkew(undefined)).toBe("older");
  });
});

describe("MIN_REAPER", () => {
  it("is the one the extension asks for", () => {
    expect(/kMinReaperVersion = "([\d.]+)"/.exec(read("extension/src/reamesh.cpp"))?.[1]).toBe(MIN_REAPER);
  });
});

describe("version", () => {
  it("is one number across every manifest", () => {
    const v = JSON.parse(read("app/package.json")).version;
    expect(JSON.parse(read("app/src-tauri/tauri.conf.json")).version).toBe(v);
    expect(cargoVersion("app/src-tauri/Cargo.toml")).toBe(v);
    expect(cargoVersion("rust/Cargo.toml")).toBe(v);
    expect(cargoVersion("relay/Cargo.toml")).toBe(v);
    expect(cargoVersion("setup/Cargo.toml")).toBe(v);
    expect(/name = "reamesh-relay"\nversion = "([^"]+)"/.exec(read("relay/Cargo.lock"))?.[1]).toBe(v);
  });
});

describe("versionSkew", () => {
  it("refuses any other build, not just another protocol", () => {
    expect(versionSkew("0.1.0", "0.1.0")).toBe("same");
    expect(versionSkew("0.1.0", "0.1.1")).toBe("older");
    expect(versionSkew("0.2.0", "0.1.9")).toBe("newer");
    expect(versionSkew("0.10.0", "0.9.0")).toBe("newer");
  });
  it("treats an unknown side as matching", () => {
    expect(versionSkew(undefined, "0.1.0")).toBe("same");
    expect(versionSkew("0.1.0", "")).toBe("same");
  });
  it("orders pre-releases before their release", () => {
    expect(compareVersions("0.2.0-beta.1", "0.2.0")).toBe(-1);
    expect(compareVersions("0.2.0-beta.2", "0.2.0-beta.10")).toBe(-1);
    expect(compareVersions("0.2.0-beta.1", "0.1.9")).toBe(1);
  });
});
