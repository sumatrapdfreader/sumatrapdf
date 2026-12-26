// https://github.com/sumatrapdfreader/sumatrapdf/discussions/3446 (2023): a
// link with a /FitR destination near the top of the page scrolled so the
// target was at the bottom of the window instead of the top. Already fixed by
// the destination mapping of #5828 / #5944; this keeps it that way.
//
// The fixture is the discussion's sample-hyperjump.pdf: one letter page with
// "First Page" at the top and a link on "Page" to /FitR 100 705 150 740 (top
// down: y 52..87). At each zoom the target's top must land at the window's top.
//
// Run:  bun tests/discussion-3446-fitr.ts [--no-build]   (or via tests/run-almost-all.ts)

import { writeFileSync } from "node:fs";
import { ControlCommand } from "./control.ts";
import { assemblePdf, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { localWindowPosArg } from "./winapi.ts";

function makePdf(): string {
  const content = "BT /F1 15 Tf 72 720 Td (First Page) Tj ET";
  const objs = [
    `<< /Type /Catalog /Pages 2 0 R >>`,
    `<< /Type /Pages /Count 1 /Kids [3 0 R] >>`,
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R ` +
      `/Resources << /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> ` +
      `/Annots [<< /Type /Annot /Subtype /Link /Rect [106.3 716.7 140.1 731.0] /Border [0 0 0] ` +
      `/A << /S /GoTo /D [3 0 R /FitR 100 705 150 740] >> >>] >>`,
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
  ];
  return assemblePdf(objs);
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("discussion-3446-fitr.pdf");
  writeFileSync(pdf, makePdf(), "latin1");

  // The target can only scroll to the top if the page overflows even at 100%.
  const { proc, client } = await launchControlled(["-window-pos", localWindowPosArg(), pdf]);
  try {
    await client.waitForRenderIdle(30000);
    for (const zoom of [100, 150, 200, 400]) {
      // minDelta 0: the target can be in view horizontally without a scroll
      const res = await client.request(ControlCommand.TestScrollToLink, [0, zoom]);
      const out = String(res[1] ?? "").trim();
      const m = /dest_screen=(-?\d+),(-?\d+) viewport=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(out);
      const r = /dest_rect=([-\d.]+),([-\d.]+),([-\d.]+),([-\d.]+)/.exec(out);
      if (res[0] !== 0 || !m || !r) {
        throw new Error(`discussion-3446-fitr: zoom ${zoom}: ${out}`);
      }
      // /FitR 100 705 150 740 in top-down page coordinates
      const want = [100, 52, 50, 35];
      if (want.some((w, i) => Math.abs(+r[i + 1]! - w) > 0.5)) {
        throw new Error(`discussion-3446-fitr: destination rect ${r.slice(1).join(",")}, want ${want.join(",")}`);
      }
      const x = +m[1]!;
      const y = +m[2]!;
      const dx = +m[5]!;
      const dy = +m[6]!;
      // the top of the target at the top of the window, not further down
      if (y < 0 || y > 10 || x < 0 || x >= dx) {
        throw new Error(`discussion-3446-fitr: zoom ${zoom}: target at ${x},${y} in a ${dx}x${dy} window: ${out}`);
      }
    }
  } finally {
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
