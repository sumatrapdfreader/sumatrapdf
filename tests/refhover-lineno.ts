// The citation hover popup in a review draft with margin line numbers (latex
// lineno): the numbers share the entry's baseline and used to win the
// nearest-line start pick, so the popup spanned several entries at full page
// width instead of the one cited entry. StripMarginLineNumberGlyphs removes
// the number column before detection.
//
// A test's cursor can't hold a hover, so TestRefHover opens the popup.

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control";
import { assemblePdf, runStandalone, tmpPath } from "./util";
import { sleep } from "./winapi";
import { killAndWait, launchControlled } from "./win-automation";

// Page 1: a body line whose whole page links to entry [10] on page 2.
// Page 2: a bibliography with a lineno-style margin number beside every line
// (values increase down the page) and three bracket entries.
function makePdf(): string {
  const lineH = 14;
  const topY = 700;
  const lines: string[] = [];
  // 30 margin numbers at x=60: span 420pt of the page, right beside the
  // entries, like a draft compiled with the lineno package
  for (let i = 0; i < 30; i++) {
    lines.push(`BT /F1 10 Tf 60 ${topY - i * lineH} Td (${101 + i}) Tj ET`);
  }
  const entries = [
    "[10] Author, A.: A model transformation tool.",
    "Science of Computer Programming (2008)",
    "[11] Writer, B.: A simple profile in YAML",
    "version 1.3. OASIS standard (2020)",
    "[12] Thinker, C.: Program development by",
    "stepwise refinement. CACM (1971)",
    "[13] Maker, D.: Meaningful modeling about",
    "the semantics of semantics. (2004)",
  ];
  for (let i = 0; i < entries.length; i++) {
    const x = entries[i]!.startsWith("[") ? 90 : 110;
    lines.push(`BT /F1 10 Tf ${x} ${topY - i * lineH} Td (${entries[i]!.replace(/([()\\])/g, "\\$1")}) Tj ET`);
  }
  const content2 = lines.join("\n");
  const content1 = "BT /F1 24 Tf 72 700 Td (See reference [10]) Tj ET";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> " +
      "/Contents 6 0 R /Annots [8 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 7 0 R >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${content1.length} >>\nstream\n${content1}\nendstream`,
    `<< /Length ${content2.length} >>\nstream\n${content2}\nendstream`,
    // XYZ dest a few points above the entry's first line, as LaTeX links do
    "<< /Type /Annot /Subtype /Link /Rect [0 0 612 792] /Border [0 0 0] /Dest [4 0 R /XYZ 85 716 null] >>",
  ]);
}

export async function testit(): Promise<void> {
  const dir = tmpPath("refhover-lineno");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "doc.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    ["UiLanguage = en", "CheckForUpdates = false", "RestoreSession = false", "CitationHoverDelay = 100", ""].join("\n"),
  );

  const { proc, client } = await launchControlled(["-appdata", dir, pdf], { saveSettings: true });
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);

    // the whole page is the link; the popup region must cover entry [10] only
    const res = await client.request(ControlCommand.TestRefHover, ["showat", 300, 400, 1]);
    if (res[0] !== 0) {
      throw new Error(`refhover-lineno: could not show the popup: ${res[1]}`);
    }
    const deadline = Date.now() + 8000;
    let raw = "";
    for (;;) {
      raw = String((await client.request(ControlCommand.TestRefHover, []))[1] ?? "");
      if (/visible=1/.test(raw)) {
        break;
      }
      if (Date.now() > deadline) {
        throw new Error(`refhover-lineno: popup did not open: ${raw}`);
      }
      await sleep(50);
    }
    const w = +(/ w=(-?\d+)/.exec(raw)?.[1] ?? -1);
    const h = +(/ h=(-?\d+)/.exec(raw)?.[1] ?? -1);
    // entry [10] is two 14pt lines (plus padding); with the line numbers
    // mistaken for the entry start the region grew to 5+ entries and full
    // page width (w=612 h>100)
    if (h <= 0 || h > 60) {
      throw new Error(`refhover-lineno: popup region spans more than one entry: ${raw}`);
    }
    if (w <= 0 || w > 550) {
      throw new Error(`refhover-lineno: popup region is full page width: ${raw}`);
    }
    console.log(`refhover-lineno: OK (${raw.trim()})`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
