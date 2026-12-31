import { beforeEach, describe, expect, it, vi } from "vitest";

const backend = vi.hoisted(() => ({ stored: [] as string[], broken: false }));
vi.mock("@tauri-apps/api/event", () => ({ listen: async () => () => {} }));
vi.mock("@tauri-apps/api/core", () => ({
  invoke: async (cmd: string, args?: { codes: string[] }) => {
    if (cmd === "get_relays") return backend.stored;
    if (cmd !== "set_relays") return undefined;
    if (backend.broken) throw "No space left on device";
    backend.stored = args!.codes;
  },
}));

import { MAX_RELAYS } from "./relay";
import { relayName, setRelayListed, getHiddenRelays } from "./relayLists";
import { addRelay, getRelays, noteRelayInfo, removeRelay, restoreRelay } from "./relays";

const peer = (n: number) => `12D3KooW${String.fromCharCode(65 + n).repeat(44)}`;
const code = (n: number) => `reamesh://relay/${peer(n)}?k=${"ab".repeat(32)}&a=203.0.113.${n + 1}&t=4001&q=4001&n=Relay${n}`;
const names = () => getRelays().map((r) => r.label);

beforeEach(async () => {
  backend.broken = false;
  getRelays();
  // The first read of the stored list, answered before anything changes it.
  await new Promise((r) => setTimeout(r));
  for (const r of [...getRelays()]) await removeRelay(r.peer);
  localStorage.clear();
  for (let i = 0; i < 3; i++) expect(await addRelay(code(i))).toBe(true);
});

describe("removing a relay", () => {
  it("can be taken back: same code, same place", async () => {
    const before = [...backend.stored];
    const gone = await removeRelay(peer(1));
    expect(names()).toEqual(["Relay0", "Relay2"]);
    expect(await restoreRelay(gone!)).toBe(true);
    expect(backend.stored).toEqual(before);
  });

  it("brings back its name and its place on the lists", async () => {
    noteRelayInfo({ [peer(1)]: { name: "Bandraum" } });
    setRelayListed(peer(1), false);
    const gone = await removeRelay(peer(1));
    await restoreRelay(gone!);
    expect(relayName(getRelays()[1])).toBe("Bandraum");
    expect(getHiddenRelays()).toEqual([peer(1)]);
  });

  it("does nothing for one that is gone already", async () => {
    await removeRelay(peer(1));
    expect(await removeRelay(peer(1))).toBeNull();
    expect(names()).toEqual(["Relay0", "Relay2"]);
  });

  it("isn't taken back twice, nor into a full list", async () => {
    const gone = (await removeRelay(peer(1)))!;
    await restoreRelay(gone);
    expect(await restoreRelay(gone)).toBe(true);
    expect(names()).toEqual(["Relay0", "Relay1", "Relay2"]);
    await removeRelay(peer(1));
    for (let i = 3; getRelays().length < MAX_RELAYS; i++) await addRelay(code(i));
    expect(await restoreRelay(gone)).toBe(false);
    expect(getRelays()).toHaveLength(MAX_RELAYS);
  });

  it("keeps the list as it was when it can't be stored", async () => {
    backend.broken = true;
    await expect(removeRelay(peer(1))).rejects.toBe("No space left on device");
    expect(names()).toEqual(["Relay0", "Relay1", "Relay2"]);
  });
});
