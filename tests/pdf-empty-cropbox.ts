// A page whose /CropBox has no area ([0 0 0 0]) or misses the paper shows the whole
// /MediaBox. It was a blank US Letter page.
//
// Run: bun tests/pdf-empty-cropbox.ts [--no-build]

import { spawnSync } from "node:child_process";
import { writeFileSync } from "node:fs";
import { assemblePdf, EXE, loadPng, pngPixel, runStandalone, tmpPath } from "./util.ts";

const name = "pdf-empty-cropbox";

function makePdf(cropBox: string): string {
  const content = "1 0 0 rg 50 50 200 100 re f";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] /CropBox ${cropBox} /Contents 4 0 R >>`,
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
  ]);
}

export async function testit(): Promise<void> {
  const errors: string[] = [];
  // crop box, page size, a point in the red rectangle from the top left
  const cases: [string, number, number, number, number][] = [
    ["[0 0 300 400]", 300, 400, 150, 300],
    ["[0 0 0 0]", 300, 400, 150, 300],
    ["[10 10 10 390]", 300, 400, 150, 300],
    ["[1000 1000 1200 1200]", 300, 400, 150, 300],
    ["[50 50 150 100]", 100, 50, 50, 25],
  ];
  for (const [cropBox, w, h, x, y] of cases) {
    const pdf = tmpPath(`${name}.pdf`);
    const png = tmpPath(`${name}.png`);
    writeFileSync(pdf, makePdf(cropBox), "latin1");
    const res = spawnSync(EXE, ["draw", "-r", "72", "-o", png, pdf, "1"], { encoding: "utf8", timeout: 30_000 });
    if (res.status !== 0) {
      throw new Error(`${name}: ${cropBox}: draw failed (${res.status}): ${res.stderr || res.stdout}`);
    }
    const img = loadPng(png);
    if (img.w !== w || img.h !== h) {
      errors.push(`${cropBox}: page is ${img.w}x${img.h}, want ${w}x${h}`);
    } else if (String(pngPixel(img, x, y)) !== "255,0,0") {
      errors.push(`${cropBox}: pixel at ${x},${y} is ${pngPixel(img, x, y)}, want red`);
    }
  }
  if (errors.length > 0) {
    throw new Error(`${name}:\n${errors.join("\n")}`);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
