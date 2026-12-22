// Test for https://github.com/sumatrapdfreader/sumatrapdf/issues/4967
//
// Check the selected pages and their order for last-page and negative ranges.
//
// Run:  bun tests/issue-4967.ts [--no-build]

import { strict as assert } from "node:assert";
import { readFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { tmpdir } from "node:os";
import { EXE, runStandalone, tmpPath } from "./util.ts";
import { pdfPageCount, requirePrintToPdf, runPrintToPdf, tempPrintOutput, writeMultiPagePdf } from "./print-util.ts";

const FIXTURE = join(tmpdir(), "sumatra-issue-4967.pdf");
const PAGES = ["Page 1", "Page 2", "Page 3"];

// Print to PDF can rasterize text. Compare each page to the all-pages print.
function printedPages(settings: string) {
  const out = tempPrintOutput("4967");
  const bmp = tmpPath("issue-4967.bmp");
  try {
    const res = runPrintToPdf(FIXTURE, out, settings);
    if (!res.ok) throw new Error(`${settings}: print failed (exit ${res.exitCode})`);
    return Array.from({ length: pdfPageCount(out) }, (_, i) => {
      const r = Bun.spawnSync([EXE, "cli", "render", out, "-o", bmp, "--dpi", "72", "--pages", String(i + 1)]);
      assert.equal(r.exitCode, 0, r.stderr.toString());
      return Bun.hash(readFileSync(bmp));
    });
  } finally {
    rmSync(bmp, { force: true });
    rmSync(out, { force: true });
  }
}

export async function testit(): Promise<void> {
  requirePrintToPdf();
  writeMultiPagePdf(FIXTURE, PAGES);
  try {
    if (pdfPageCount(FIXTURE) !== PAGES.length) {
      throw new Error(`fixture should have ${PAGES.length} pages`);
    }

    const all = printedPages("");
    assert.equal(all.length, PAGES.length);
    assert.equal(new Set(all).size, PAGES.length, "control pages must be distinct");
    for (const [settings, expected] of [
      ["last", [3]],
      ["-1", [3]],
      // #6751: counting back past the start clamps to page 1.
      ["-20", [1]],
      ["-20--1", [1, 2, 3]],
      ["2--20", [2, 1]],
    ] as const) {
      const pages = printedPages(settings).map((hash) => all.indexOf(hash) + 1);
      assert.deepEqual(pages, expected, settings);
    }
  } finally {
    rmSync(FIXTURE, { force: true });
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
