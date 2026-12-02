// Render proprietary/icons/windows-mark.svg into the flat Linux icons under
// proprietary/icons/linux/ (the .deb installs each into hicolor/<size>/apps,
// which is where GNOME and KDE take the launcher and dock icon from).
// Run `bun run icons:linux` after editing the SVG.
//
// The same plate as on Windows, inset a little: GNOME's icon grid leaves a
// margin around the plate, and a full-bleed square looks oversized next to the
// system's own app icons.
import { mkdir } from "node:fs/promises";
import { fileURLToPath } from "node:url";
import { Resvg } from "@resvg/resvg-js";

const SIZES = [32, 64, 128, 256, 512];
const MARGIN = 4; // in the SVG's 64-unit space, per side

const resolve = (rel: string) => fileURLToPath(new URL(rel, import.meta.url));

const source = await Bun.file(resolve("../../proprietary/icons/windows-mark.svg")).text();
const svg = source.replace(
  /viewBox="0 0 64 64" width="64" height="64"/,
  `viewBox="${-MARGIN} ${-MARGIN} ${64 + 2 * MARGIN} ${64 + 2 * MARGIN}" width="64" height="64"`,
);
if (svg === source) throw new Error("windows-mark.svg: unexpected viewBox");

await mkdir(resolve("../../proprietary/icons/linux"), { recursive: true });
for (const size of SIZES) {
  const png = new Resvg(svg, { fitTo: { mode: "width", value: size } }).render().asPng();
  await Bun.write(resolve(`../../proprietary/icons/linux/${size}x${size}.png`), png);
}
console.log(`wrote proprietary/icons/linux (${SIZES.join(", ")}px)`);
