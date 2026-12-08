// Issue #6677: a page-tall EPUB image with vertical-align: middle (or
// text-top) was drawn halfway down the page and ran onto the next one. The
// line was measured as if the image sat on the baseline, so it was too short
// for where the image was placed. And the body's bottom margin after a
// page-filling image made a blank page of its own.
//
// Run: bun tests/issue-6677.ts [--no-build]

import { writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makePng, makeZip, runStandalone, tmpPath, type ZipEntry } from "./util.ts";

const name = "issue-6677";
// one chapter per case; the image is red, the text blue
const chapters = [
  `<div><img style="vertical-align:middle" src="tall.png"/></div>`,
  `<div><img style="vertical-align:text-top" src="tall.png"/></div>`,
  `<p style="color:#00f">before <img style="vertical-align:middle; width:20pt" src="tall.png"/> after</p>`,
];

function makeEpub(): Buffer {
  const enc = new TextEncoder();
  const container =
    `<?xml version="1.0"?>\n<container version="1.0" ` +
    `xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>` +
    `<rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>` +
    `</rootfiles></container>`;
  const items = chapters.map((_, i) => `<item id="c${i}" href="c${i}.xhtml" media-type="application/xhtml+xml"/>`);
  const refs = chapters.map((_, i) => `<itemref idref="c${i}"/>`);
  const opf =
    `<?xml version="1.0" encoding="utf-8"?>\n` +
    `<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">` +
    `<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">` +
    `<dc:identifier id="id">${name}</dc:identifier>` +
    `<dc:title>${name}</dc:title><dc:language>en</dc:language></metadata>` +
    `<manifest>${items.join("")}<item id="i" href="tall.png" media-type="image/png"/></manifest>` +
    `<spine>${refs.join("")}</spine></package>`;
  const xhtml = (body: string) =>
    `<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml">` +
    `<head><title>t</title></head><body>${body}</body></html>`;
  const entries: ZipEntry[] = [
    { name: "mimetype", data: enc.encode("application/epub+zip"), store: true },
    { name: "META-INF/container.xml", data: enc.encode(container) },
    { name: "OEBPS/content.opf", data: enc.encode(opf) },
    { name: "OEBPS/tall.png", data: makePng(600, 900, [255, 0, 0]) },
    ...chapters.map((body, i) => ({ name: `OEBPS/c${i}.xhtml`, data: enc.encode(xhtml(body)) })),
  ];
  return makeZip(entries);
}

type Render = {
  red: number;
  blue: number;
  pageDy: number;
  pages: number;
  boxTop: number;
  boxBottom: number;
  raw: string;
};

// Each render loads the file anew, with chapter layout deferred: page N is the first page of chapter N.
async function renderChapter(client: ControlClient, epub: string, chapterNo: number): Promise<Render> {
  const res = await client.request(ControlCommand.TestRenderPageColors, [epub, chapterNo, 100]);
  const raw = String(res[1] ?? "").trim();
  console.log(`${name}: chapter ${chapterNo}: ${raw}`);
  if (res[0] !== 0) {
    throw new Error(`${name}: chapter ${chapterNo}: render failed: ${raw}`);
  }
  const box = (/box=([\d,]+)/.exec(raw)?.[1] ?? "").split(",").map(Number);
  return {
    red: Number(/red=(\d+)/.exec(raw)?.[1] ?? 0),
    blue: Number(/blue=(\d+)/.exec(raw)?.[1] ?? 0),
    pageDy: Number(/size=\d+x(\d+)/.exec(raw)?.[1] ?? 0),
    pages: Number(/pages=(\d+)/.exec(raw)?.[1] ?? 0),
    boxTop: box[1] ?? 0,
    boxBottom: box[3] ?? 0,
    raw,
  };
}

export async function testit(): Promise<void> {
  const epub = tmpPath(`${name}.epub`);
  writeFileSync(epub, makeEpub());

  await withControlledSumatra(EXE, async (client) => {
    for (const [chapterNo, align] of [
      [1, "middle"],
      [2, "text-top"],
    ] as const) {
      const r = await renderChapter(client, epub, chapterNo);
      if (r.red === 0) {
        throw new Error(`${name}: ${align}: the image is not on the first page: ${r.raw}`);
      }
      // only the page margin above it, not half a page
      if (r.boxTop > r.pageDy * 0.15) {
        throw new Error(`${name}: ${align}: the image is shifted down the page: ${r.raw}`);
      }
      if (r.boxBottom >= r.pageDy) {
        throw new Error(`${name}: ${align}: the image runs off the page: ${r.raw}`);
      }
    }

    // a small image in a line of text stays in that line, by the text
    const c3 = await renderChapter(client, epub, 3);
    if (c3.red === 0 || c3.blue === 0 || c3.boxBottom > c3.pageDy * 0.3) {
      throw new Error(`${name}: inline middle image not beside its text: ${c3.raw}`);
    }

    // one page per chapter: the body's bottom margin after a page-filling
    // image is not a blank page of its own
    if (c3.pages !== chapters.length) {
      throw new Error(`${name}: expected ${chapters.length} pages, a blank page after an image? ${c3.raw}`);
    }
  });
}

if (import.meta.main) {
  await runStandalone(testit);
}
