// Test for https://github.com/sumatrapdfreader/sumatrapdf/issues/6725
//
// Fixed-layout EPUBs wrap each page's picture in
// <svg width="100%" height="100%" viewBox="0 0 W H">. mupdf drew the svg
// centered on a letter page, then stretched that page to the svg's CSS box, so
// the picture was squashed and had a gap above and below. The svg has to fill
// its box the way preserveAspectRatio says.
//
// Run: bun tests/issue-6725.ts [--no-build]

import { writeFileSync } from "node:fs";
import { EXE, makeZip, runStandalone, tmpPath, type ZipEntry } from "./util.ts";
import { solidPng } from "./svg-image-aspect.ts";

// the svg is 200x250: a red picture in the top half, blue below. want is the
// box of the red part on a page as wide as the svg
const FULL = `width="100%" height="100%" viewBox="0 0 200 250"`;
const CASES: { name: string; pageDy: number; svg: string; css?: string; want: number[] }[] = [
  { name: "page shaped like the svg", pageDy: 250, svg: FULL, want: [0, 0, 200, 125] },
  { name: "shorter page", pageDy: 220, svg: FULL, want: [12, 0, 188, 110] },
  { name: "taller page", pageDy: 290, svg: FULL, want: [0, 20, 200, 145] },
  { name: "xMin", pageDy: 220, svg: `${FULL} preserveAspectRatio="xMinYMid"`, want: [0, 0, 176, 110] },
  { name: "xMax", pageDy: 220, svg: `${FULL} preserveAspectRatio="xMaxYMid meet"`, want: [24, 0, 200, 110] },
  { name: "none", pageDy: 220, svg: `${FULL} preserveAspectRatio="none"`, want: [0, 0, 200, 110] },
  { name: "slice", pageDy: 220, svg: `${FULL} preserveAspectRatio="xMidYMin slice"`, want: [0, 0, 200, 125] },
  {
    name: "sized by CSS",
    pageDy: 220,
    svg: `width="200" height="250" viewBox="0 0 200 250"`,
    css: "svg{width:100%;height:100%}",
    want: [12, 0, 188, 110],
  },
  { name: "only a width", pageDy: 290, svg: `width="100%" viewBox="0 0 200 250"`, want: [0, 0, 200, 125] },
];

const SCRIPT = `
var doc = Document.openDocument(scriptArgs[0]);
for (var i = 0; i < doc.countPages(); i++) {
  var p = doc.loadPage(i).toPixmap(Matrix.identity, ColorSpace.DeviceRGB, false);
  var w = p.getWidth(), h = p.getHeight(), x0 = w, y0 = h, x1 = 0, y1 = 0;
  for (var y = 0; y < h; y++)
    for (var x = 0; x < w; x++)
      if (p.getSample(x, y, 0) > 200 && p.getSample(x, y, 1) < 60) {
        x0 = Math.min(x0, x); y0 = Math.min(y0, y);
        x1 = Math.max(x1, x + 1); y1 = Math.max(y1, y + 1);
      }
  print("page" + i + "=" + [w, h, x0, y0, x1, y1].join(","));
}
`;

function makeEpub(): Buffer {
  const enc = new TextEncoder();
  const page = (c: (typeof CASES)[0]) =>
    `<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml"><head><title>p</title>` +
    `<meta name="viewport" content="width=200, height=${c.pageDy}"/>` +
    `<style>html,body{margin:0;padding:0;font-size:0}${c.css ?? ""}</style></head><body><div>` +
    `<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" version="1.1" ${c.svg}>` +
    `<image width="200" height="125" xlink:href="i.png"/>` +
    `<rect y="125" width="200" height="125" fill="#00f"/></svg></div></body></html>`;
  const items = CASES.map((_, i) => `<item id="c${i}" href="c${i}.xhtml" media-type="application/xhtml+xml"/>`);
  const opf =
    `<?xml version="1.0" encoding="utf-8"?>\n` +
    `<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">` +
    `<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">issue-6725</dc:identifier>` +
    `<dc:title>t</dc:title><dc:language>en</dc:language>` +
    `<meta property="rendition:layout">pre-paginated</meta></metadata>` +
    `<manifest>${items.join("")}<item id="i" href="i.png" media-type="image/png"/></manifest>` +
    `<spine>${CASES.map((_, i) => `<itemref idref="c${i}"/>`).join("")}</spine></package>`;
  const container =
    `<?xml version="1.0"?>\n<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">` +
    `<rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>`;
  const entries: ZipEntry[] = [
    { name: "mimetype", data: enc.encode("application/epub+zip"), store: true },
    { name: "META-INF/container.xml", data: enc.encode(container) },
    { name: "content.opf", data: enc.encode(opf) },
    { name: "i.png", data: solidPng(200, 125, [255, 0, 0]) },
    ...CASES.map((c, i) => ({ name: `c${i}.xhtml`, data: enc.encode(page(c)) })),
  ];
  return makeZip(entries);
}

export async function testit(): Promise<void> {
  const epub = tmpPath("issue-6725.epub");
  writeFileSync(epub, makeEpub());
  const script = tmpPath("issue-6725.js");
  writeFileSync(script, SCRIPT);
  const r = Bun.spawnSync([EXE, "run", script, epub.replaceAll("\\", "/")]);
  const out = r.stdout.toString() + r.stderr.toString();
  const bad: string[] = [];
  CASES.forEach((c, i) => {
    const got = new RegExp(`^page${i}=(\\S+)$`, "m").exec(out)?.[1]?.split(",").map(Number) ?? [];
    const want = [200, c.pageDy, ...c.want];
    if (got.length !== want.length || want.some((v, k) => Math.abs(v - got[k]!) > 1)) {
      bad.push(`${c.name}: page size and red box are ${got}, want ${want}`);
    }
  });
  if (r.exitCode !== 0 || bad.length > 0) {
    throw new Error(`issue-6725: exit ${r.exitCode}\n${bad.join("\n")}\n${out}`);
  }
  console.log("issue-6725: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
