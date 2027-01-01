// An EPUB with no table of contents (no nav document, no NCX) gets one from
// the headings of its chapters, when AutoGenerateTOC is on or on demand with
// Generate Table of Contents. An <h3> after an <h1> nests under it.
// An EPUB whose NCX is missing still gets the table of contents of its nav
// document, instead of failing to open.
//
// Run: bun tests/epub-heading-toc.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, runControlCommand } from "./control.ts";
import { cmdId, EXE, makeZip, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";

const name = "epub-heading-toc";

function makeEpub(files: Record<string, string>, opf: string): Buffer {
  const enc = new TextEncoder();
  const container =
    `<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">` +
    `<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>` +
    `</rootfiles></container>`;
  const entries = [
    { name: "mimetype", data: enc.encode("application/epub+zip"), store: true },
    { name: "META-INF/container.xml", data: enc.encode(container) },
    { name: "OEBPS/content.opf", data: enc.encode(opf) },
  ];
  for (const [path, text] of Object.entries(files)) {
    entries.push({ name: `OEBPS/${path}`, data: enc.encode(text) });
  }
  return makeZip(entries);
}

function xhtml(body: string): string {
  return (
    `<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml">` +
    `<head><title>t</title></head><body>${body}</body></html>`
  );
}

const filler = "<p>Some text.</p>".repeat(80);

// no nav document and no NCX: headings only
export function headingsEpub(): Buffer {
  const opf =
    `<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0">` +
    `<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>H</dc:title></metadata><manifest>` +
    `<item id="c1" href="Text/c1.xhtml" media-type="application/xhtml+xml"/>` +
    `<item id="c2" href="Text/c%202.xhtml" media-type="application/xhtml+xml"/>` +
    `</manifest><spine><itemref idref="c1"/><itemref idref="c2"/></spine></package>`;
  return makeEpub(
    {
      "Text/c1.xhtml": xhtml(`<h1>Part One</h1>${filler}<h2 id="s1">Section <b>A</b></h2>${filler}`),
      "Text/c 2.xhtml": xhtml(`<h1>Part Two</h1>${filler}<h3 id="deep">Deep</h3><p>x</p>`),
    },
    opf,
  );
}

// a nav document, and a spine naming an NCX that isn't in the book
function missingNcxEpub(): Buffer {
  const opf =
    `<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0">` +
    `<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>N</dc:title></metadata><manifest>` +
    `<item id="c1" href="c1.xhtml" media-type="application/xhtml+xml"/>` +
    `<item id="c2" href="c2.xhtml" media-type="application/xhtml+xml"/>` +
    `<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>` +
    `<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>` +
    `</manifest><spine toc="ncx"><itemref idref="c1"/><itemref idref="c2"/></spine></package>`;
  const nav = xhtml(
    `<nav xmlns:epub="http://www.idpf.org/2007/ops" epub:type="toc"><ol>` +
      `<li><a href="c1.xhtml">FromNav</a></li></ol></nav>`,
  );
  const c = (t: string) => xhtml(`<h1>${t}</h1><p>x</p>`);
  return makeEpub({ "c1.xhtml": c("One"), "c2.xhtml": c("Two"), "nav.xhtml": nav }, opf);
}

async function getToc(path: string, appdata: string): Promise<string> {
  const [code, raw] = await runControlCommand(EXE, ControlCommand.TestGetToc, [path], ["-appdata", appdata]);
  const out = String(raw ?? "");
  if (code !== 0 && out.includes("no-toc")) {
    return "";
  }
  if (code !== 0) {
    throw new Error(`${name}: TestGetToc failed: ${out.trim()}`);
  }
  return out;
}

// "title|page=N" lines with their indentation, pages dropped
function shape(toc: string): string {
  return toc
    .split("\n")
    .filter((l) => l.trim() !== "")
    .map((l) => l.replace(/\|.*$/, ""))
    .join("\n");
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const headings = join(dir, "headings.epub");
  writeFileSync(headings, headingsEpub());
  const missingNcx = join(dir, "missing-ncx.epub");
  writeFileSync(missingNcx, missingNcxEpub());
  const settings = "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n";
  const off = join(dir, "off");
  const on = join(dir, "on");
  mkdirSync(off, { recursive: true });
  mkdirSync(on, { recursive: true });
  writeFileSync(join(off, "SumatraPDF-settings.txt"), settings);
  writeFileSync(join(on, "SumatraPDF-settings.txt"), settings + "AutoGenerateTOC = true\n");

  // 1. off by default
  const gotOff = await getToc(headings, off);
  if (gotOff.trim() !== "") {
    throw new Error(`${name}: headings scanned with AutoGenerateTOC off:\n${gotOff}`);
  }

  // 2. on: the headings, nested by level, pointing at their chapters
  const got = await getToc(headings, on);
  const want = ["Part One", "  Section A", "Part Two", "  Deep"].join("\n");
  if (shape(got) !== want) {
    throw new Error(`${name}: heading TOC:\nwant:\n${want}\ngot:\n${got}`);
  }
  console.log(`${name}: heading TOC built`);

  // 3. a missing NCX falls back to the nav document
  const gotNav = await getToc(missingNcx, off);
  if (shape(gotNav) !== "FromNav") {
    throw new Error(`${name}: missing NCX didn't fall back to the nav document:\n${gotNav}`);
  }
  // ... in mupdf's engine (chaptered): it used to fail to open the book, which
  // then went to the older ebook engine
  {
    const { proc, client } = await launchControlled(["-appdata", off, missingNcx]);
    try {
      await client.waitForRenderIdle();
      const info = await client.chapterInfo();
      if (!info.hasChapters) {
        throw new Error(`${name}: missing NCX: not opened by mupdf: ${JSON.stringify(info)}`);
      }
    } finally {
      await killAndWait(proc);
    }
  }

  // 4. Generate Table of Contents builds it on demand, setting off
  const { proc, client, frame } = await launchControlled(["-appdata", off, headings]);
  try {
    await client.waitForRenderIdle();
    sendCommand(frame, cmdId("CmdAutoGenerateTOC"));
    await pollUntil(
      async () => String((await client.request(ControlCommand.TestTocRows, []))[1] ?? ""),
      (rows) => rows.includes("Part Two") && rows.includes("Section A"),
      { timeoutMs: 8_000 * SLOW_BUILD_FACTOR, error: (rows) => `${name}: on-demand TOC not shown:\n${rows}` },
    );
    console.log(`${name}: Generate Table of Contents filled the sidebar`);

    // the items go to their headings: Part Two (3rd) is in the second
    // chapter, Deep (4th, with an id) is past Part Two's start
    const at = async (destNo: number, ok: (l: { chapter: number; page: number }) => boolean, what: string) => {
      await client.tocSidebarNav(destNo);
      return pollUntil(
        () => client.chapterInfo(),
        (l) => ok(l),
        { timeoutMs: 5_000 * SLOW_BUILD_FACTOR, error: (l) => `${name}: ${what}: ${JSON.stringify(l)}` },
      );
    };
    const two = await at(3, (l) => l.chapter === 2, "Part Two isn't in chapter 2");
    const deep = await at(4, (l) => l.chapter === 2 && l.page > two.page, "Deep isn't past Part Two");
    await at(1, (l) => l.chapter === 1 && l.page === 1, "Part One isn't page 1");
    console.log(`${name}: Part Two at page ${two.page}, Deep at page ${deep.page}`);
  } finally {
    await killAndWait(proc);
  }
  console.log(`OK ${name}`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
