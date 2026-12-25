// `SumatraPDF poster` (mupdf's pdfposter) splits each page into tiles. It used
// to fail on every file with "malformed page tree".
import { existsSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { EXE, makeOnePagePdf, ROOT, runStandalone, tmpPath } from "./util.ts";

const SRC_PDF = join(ROOT, "tests", "issue-1189.pdf");

function run(args: string[]): { code: number; out: string } {
  const p = Bun.spawnSync([EXE, ...args]);
  return { code: p.exitCode ?? -1, out: p.stdout.toString() + p.stderr.toString() };
}

function pageCount(pdf: string): number {
  const r = run(["show", pdf, "pages"]);
  return r.out.split(/\r?\n/).filter((l) => /^page \d+ = /.test(l)).length;
}

export async function testit(): Promise<void> {
  const dir = tmpPath("tool-poster");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const out = join(dir, "poster.pdf");

  const nSrc = pageCount(SRC_PDF);
  const r = run(["poster", "-x", "2", "-y", "2", SRC_PDF, out]);
  if (r.code !== 0 || !existsSync(out)) {
    throw new Error(`tool-poster: poster failed (exit ${r.code}):\n${r.out}`);
  }
  const n = pageCount(out);
  if (n !== nSrc * 4) {
    throw new Error(`tool-poster: ${nSrc} page(s) split 2x2 gave ${n} pages, want ${nSrc * 4}`);
  }

  // a percent overlap is a part of the tile: it used to be 10x too small
  const wide = join(dir, "wide.pdf");
  writeFileSync(wide, makeOnePagePdf({ mediaBox: "[0 0 800 600]" }), "latin1");
  const m = run(["poster", "-x", "2", "-y", "2", "-m", "10%", wide, out]);
  const box = run(["show", out, "pages/1/MediaBox"]).out.trim();
  if (m.code !== 0 || box !== "[ 0 300 440 600 ]") {
    throw new Error(`tool-poster: -m 10% (exit ${m.code}): first tile ${box}, want 440 wide\n${m.out}`);
  }
  console.log(`tool-poster: OK ${nSrc} -> ${n} pages`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
