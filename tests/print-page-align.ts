// A page smaller than the paper prints centered, at the top or in the top left
// corner: align= in -print-settings, PrinterDefaults.PageAlign (discussion
// #6726: "option to align printed content to the top instead of centering").
//
// Prints a small red page to a PDF and looks where the red ends up.
//
// Run: bun tests/print-page-align.ts [--no-build]

import { readFileSync, rmSync, writeFileSync } from "node:fs";
import { IS_WIN } from "./host.ts";
import { requirePrintToPdf, runPrintToPdf, tempPrintOutput } from "./print-util.ts";
import { assemblePdf, EXE, runStandalone, tmpPath, writeAppdata } from "./util.ts";

const DX = 200;
const DY = 100;

type X = "left" | "center";
type Y = "top" | "center";
const DEF = "[default]";
const CASES: { settings: string; pageAlign?: string; want: [X, Y] }[] = [
  { settings: "shrink", want: ["center", "center"] },
  { settings: "shrink,align=center", pageAlign: "top", want: ["center", "center"] },
  { settings: "shrink,align=top", want: ["center", "top"] },
  { settings: "shrink,align=topleft", want: ["left", "top"] },
  { settings: "shrink", pageAlign: "top", want: ["center", "top"] },
  { settings: "shrink", pageAlign: "topleft", want: ["left", "top"] },
  { settings: "noscale", want: ["left", "top"] },
  { settings: "noscale,center", want: ["center", "top"] },
];

function makeSmallPdf(): string {
  const content = `1 0 0 rg 0 0 ${DX} ${DY} re f`;
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${DX} ${DY}] /Contents 4 0 R >>`,
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
  ]);
}

// size of the printed page and the box of the red on it, in points
function redOnPage(pdf: string): { w: number; h: number; box: number[] } {
  const bmp = tmpPath("print-page-align.bmp");
  rmSync(bmp, { force: true });
  const r = Bun.spawnSync([EXE, "cli", "render", pdf, "-o", bmp, "--dpi", "72"]);
  if (r.exitCode !== 0) {
    throw new Error(`print-page-align: can't render the printed PDF: ${r.stderr.toString()}`);
  }
  const b = readFileSync(bmp);
  const start = b.readUInt32LE(10);
  const w = b.readInt32LE(18);
  const rows = b.readInt32LE(22); // negative: top row first
  const h = Math.abs(rows);
  const bytes = b.readUInt16LE(28) / 8;
  const stride = (w * bytes + 3) & ~3;
  const box = [w, h, 0, 0];
  for (let y = 0; y < h; y++) {
    const row = start + (rows > 0 ? h - 1 - y : y) * stride;
    for (let x = 0; x < w; x++) {
      const i = row + x * bytes;
      if (b[i + 2]! > 180 && b[i + 1]! < 80 && b[i]! < 80) {
        box[0] = Math.min(box[0]!, x);
        box[1] = Math.min(box[1]!, y);
        box[2] = Math.max(box[2]!, x + 1);
        box[3] = Math.max(box[3]!, y + 1);
      }
    }
  }
  return { w, h, box };
}

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    console.log("print-page-align: skipped, CUPS places the page there");
    return;
  }
  requirePrintToPdf();
  const input = tmpPath("print-page-align.pdf");
  writeFileSync(input, makeSmallPdf(), "latin1");
  const bad: string[] = [];
  for (const c of CASES) {
    const name = `${c.settings} PageAlign=${c.pageAlign ?? DEF}`;
    const settings = c.pageAlign ? `PrinterDefaults [\n\tPageAlign = ${c.pageAlign}\n]\n` : "";
    const appdata = writeAppdata(`print-page-align-${c.pageAlign ?? "default"}`, settings);
    const out = tempPrintOutput("page-align");
    try {
      const res = runPrintToPdf(input, out, `portrait,disable-auto-rotation,${c.settings}`, ["-appdata", appdata]);
      if (!res.ok) {
        throw new Error(`print-page-align: ${name}: print failed (exit ${res.exitCode})`);
      }
      const { w, h, box } = redOnPage(out);
      const wantX = c.want[0] === "left" ? 0 : (w - DX) / 2;
      const wantY = c.want[1] === "top" ? 0 : (h - DY) / 2;
      const want = [wantX, wantY, wantX + DX, wantY + DY];
      const ok = want.every((v, i) => Math.abs(v - box[i]!) <= 3);
      console.log(`  ${ok ? "ok" : "BAD"} ${name}: ${box} on ${w}x${h}`);
      if (!ok) {
        bad.push(`${name}: red at ${box} on ${w}x${h}, want ${want}`);
      }
    } finally {
      rmSync(out, { force: true });
    }
  }
  if (bad.length > 0) {
    throw new Error(`print-page-align:\n${bad.join("\n")}`);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
