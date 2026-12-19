// ThumbnailsType lastread: the home page thumbnail is of the page the document
// was left at, made again when the document is closed. full keeps page 1.
//
// A 3 page PDF: page 1 is white with small text, page 3 a big black rectangle.
// Open it, go to page 3, close the tab, wait for the thumbnail png to be
// rewritten and check how dark it is.
//
// Run: bun tests/thumbnail-last-read.ts [--no-build]

import { existsSync, mkdirSync, rmSync, statSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { assemblePdf, cmdId, loadPng, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { sleep } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

// mirrors GetThumbnailPathTemp: md5 of the path, lowercase hex, .png
function thumbnailName(docPath: string): string {
  return `${new Bun.CryptoHasher("md5").update(docPath).digest("hex")}.png`;
}

function stream(content: string): string {
  return `<< /Length ${content.length} >>\nstream\n${content}\nendstream`;
}

function makePdf(): string {
  const contents = [
    "BT /F1 12 Tf 72 720 Td (page one) Tj ET",
    "BT /F1 12 Tf 72 720 Td (page two) Tj ET",
    "0 g 20 20 572 752 re f",
  ];
  const objs = ["<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Count 3 /Kids [3 0 R 4 0 R 5 0 R] >>"];
  for (let i = 0; i < 3; i++) {
    objs.push(
      `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents ${6 + i} 0 R /Resources << /Font << /F1 9 0 R >> >> >>`,
    );
  }
  for (const c of contents) {
    objs.push(stream(c));
  }
  objs.push("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
  return assemblePdf(objs);
}

// 0 (black) to 255 (white)
function meanBrightness(path: string): number {
  const img = loadPng(path);
  let sum = 0;
  const n = img.w * img.h;
  for (let i = 0; i < n; i++) {
    const o = i * img.nComp;
    sum += (img.data[o]! + img.data[o + 1]! + img.data[o + 2]!) / 3;
  }
  return sum / n;
}

async function waitFor(pred: () => boolean, what: string): Promise<void> {
  const deadline = Date.now() + 20_000 * SLOW_BUILD_FACTOR;
  while (!pred()) {
    if (Date.now() > deadline) {
      throw new Error(`thumbnail-last-read: ${what}`);
    }
    await sleep(100);
  }
}

// opens the pdf, goes to page 3, closes the tab; the brightness of the
// thumbnail before and after
async function run(type: string): Promise<{ before: number; after: number }> {
  const root = tmpPath(`thumbnail-last-read-${type}`);
  rmSync(root, { recursive: true, force: true });
  const appData = join(root, "appdata");
  mkdirSync(appData, { recursive: true });
  writeFileSync(
    join(appData, "SumatraPDF-settings.txt"),
    [
      "UiLanguage = en",
      "CheckForUpdates = false",
      "RememberOpenedFiles = true",
      "ShowStartPage = true",
      "UseTabs = true",
      "RestoreSession = false",
      `ThumbnailsType = ${type}`,
      "",
    ].join("\n"),
  );
  const pdf = join(root, "doc.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  const thumb = join(appData, "sumatrapdfcache", thumbnailName(pdf));

  const { proc, client, frame } = await launchControlled(["-appdata", appData, pdf]);
  try {
    await client.waitForRenderIdle();
    await waitFor(() => existsSync(thumb), `thumbnail not written: ${thumb}`);
    await sleep(500);
    const before = meanBrightness(thumb);
    const mtime = statSync(thumb).mtimeMs;
    await client.goToLocation(1, 3);
    await sleep(300);
    sendCommandSync(frame, cmdId("CmdClose"));
    if (type === "lastread") {
      await waitFor(() => statSync(thumb).mtimeMs !== mtime, "thumbnail not rewritten when the document was closed");
      await sleep(500);
    } else {
      await sleep(2000);
    }
    return { before, after: meanBrightness(thumb) };
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const last = await run("lastread");
  console.log(`lastread: before ${last.before.toFixed(1)} after ${last.after.toFixed(1)}`);
  if (!(last.before > 200) || !(last.after < 120)) {
    throw new Error(`thumbnail-last-read: lastread did not switch to page 3: ${JSON.stringify(last)}`);
  }
  const full = await run("full");
  console.log(`full: before ${full.before.toFixed(1)} after ${full.after.toFixed(1)}`);
  if (!(full.before > 200) || !(full.after > 200)) {
    throw new Error(`thumbnail-last-read: full changed the thumbnail: ${JSON.stringify(full)}`);
  }
  console.log("thumbnail-last-read: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
