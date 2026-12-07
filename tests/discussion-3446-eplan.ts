// https://github.com/sumatrapdfreader/sumatrapdf/discussions/3446: EPLAN
// schematics mark the target of a cross-reference link. The link is a /GoTo to
// the page with /Fit and a /Next JavaScript action "highlight(page, [rect])";
// in Acrobat the document's highlight() blinks a red box there. We don't run
// the script: we parse the call and flash our link-destination mark on the box,
// even with HighlightLinkDestination off (the document asks for it).
//
// Only when the document-level script defines highlight() with addField(), so
// a link calling some other highlight() gets no mark.
//
// Run:  bun tests/discussion-3446-eplan.ts [--no-build]   (or via tests/run-almost-all.ts)

import { writeFileSync } from "node:fs";
import { ControlCommand } from "./control.ts";
import { assemblePdf, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

// EPLAN's script, cut down to what we look for
const DOC_SCRIPT = "function highlight(page, coordinates) { var f = addField('Target', 'button', page, coordinates); }";

// a link on page 1 to page 2, whose script marks [200 300 260 340] on page 2
function makePdf(withDocScript: boolean): string {
  const names = withDocScript ? " /Names << /JavaScript << /Names [(generalScript) 5 0 R] >> >>" : "";
  const link =
    `<< /Type /Annot /Subtype /Link /Rect [100 700 160 720] /Border [0 0 0] ` +
    `/A << /S /GoTo /D [4 0 R /Fit] /Next << /S /JavaScript /JS (highlight(1, [200, 300, 260, 340]);) >> >> >>`;
  const objs = [
    `<< /Type /Catalog /Pages 2 0 R${names} >>`,
    `<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>`,
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [${link}] >>`,
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>`,
    `<< /S /JavaScript /JS (${DOC_SCRIPT}) >>`,
  ];
  return assemblePdf(objs);
}

async function followLinkMark(withDocScript: boolean): Promise<string> {
  const pdf = tmpPath(withDocScript ? "discussion-3446-eplan.pdf" : "discussion-3446-eplan-noscript.pdf");
  writeFileSync(pdf, makePdf(withDocScript), "latin1");
  const { proc, client } = await launchControlled([pdf]);
  try {
    await client.waitForRenderIdle(30000);
    // follows the first link on page 1
    const jump = await client.request(ControlCommand.TestScrollToLink, [0, 100]);
    if (jump[0] !== 0) {
      throw new Error(`discussion-3446-eplan: following the link failed: ${String(jump[1]).trim()}`);
    }
    const res = await client.request(ControlCommand.TestLinkDestHighlight, []);
    return String(res[1] ?? "").trim();
  } finally {
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const out = await followLinkMark(true);
  const m = /show=(\d) page=(\d+) nrects=(\d+) enabled=(\d) rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(out);
  if (!m) {
    throw new Error(`discussion-3446-eplan: no mark after following the link: ${out}`);
  }
  if (m[1] !== "1" || m[2] !== "2" || m[4] !== "0") {
    throw new Error(`discussion-3446-eplan: want a mark shown on page 2 with HighlightLinkDestination off: ${out}`);
  }
  // [200 300 260 340] in PDF space is x 200, y 792-340 = 452, 60x40 top-down
  const got = [+m[5]!, +m[6]!, +m[7]!, +m[8]!];
  const want = [200, 452, 60, 40];
  if (got.some((g, i) => Math.abs(g - want[i]!) > 1)) {
    throw new Error(`discussion-3446-eplan: mark at ${got.join(",")}, want ${want.join(",")}`);
  }

  const noScript = await followLinkMark(false);
  if (!/show=0/.test(noScript)) {
    throw new Error(`discussion-3446-eplan: marked without EPLAN's highlight() in the document: ${noScript}`);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
