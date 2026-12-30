// CmdToggleLineWeights, discussion #6567: with line weights off,
// every stroke is drawn one pixel wide on screen, like Acrobat's View >
// Display > Line Weights: on the pixel grid, so a horizontal line is one solid
// row, not two half-gray ones. Exported (and printed) pages keep the real widths.
//
// Run: bun tests/issue-6567.ts [--no-build]

import { writeFileSync } from "node:fs";
import { ControlClient, ControlCommand } from "./control.ts";
import { runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

// one 160pt long horizontal line, 20pt wide: ~3200 dark pixels at 100%
const LINE_DX = 160;
const LINE_WIDTH = 20;
const THICK_MIN = LINE_DX * LINE_WIDTH * 0.8;
// a hairline is a pixel or two tall
const THIN_MAX = LINE_DX * 3;

function buildPdf(y = 100, width = LINE_WIDTH, strokes = 1): Buffer {
  const stream = `0 g 0 G ${width} w 20 ${y} m ${20 + LINE_DX} ${y} l S\n`.repeat(strokes);
  const objs = [
    "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n",
    "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n",
    "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>\nendobj\n",
    `4 0 obj\n<< /Length ${stream.length} >>\nstream\n${stream}\nendstream\nendobj\n`,
  ];
  const header = "%PDF-1.4\n";
  const offsets: number[] = [];
  let pos = header.length;
  for (const o of objs) {
    offsets.push(pos);
    pos += o.length;
  }
  let xref = `xref\n0 ${objs.length + 1}\n0000000000 65535 f \n`;
  for (const off of offsets) {
    xref += `${String(off).padStart(10, "0")} 00000 n \n`;
  }
  const trailer = `trailer\n<< /Size ${objs.length + 1} /Root 1 0 R >>\nstartxref\n${pos}\n%%EOF`;
  return Buffer.from(header + objs.join("") + xref + trailer, "latin1");
}

const VIEW = 1;
const EXPORT = 0;

async function darkPixels(client: ControlClient, pdf: string, target: number, zoom = 100): Promise<number> {
  const res = await client.request(ControlCommand.TestRenderPageColors, [pdf, 1, zoom, target]);
  const raw = String(res[1] ?? "");
  const m = /nonwhite=(\d+)/.exec(raw);
  if (res[0] !== 0 || !m) {
    throw new Error(`issue-6567: render: ${raw.trim()}`);
  }
  return Number(m[1]);
}

// the toggle is posted: poll until the view render agrees
async function waitView(client: ControlClient, pdf: string, ok: (n: number) => boolean, what: string) {
  const deadline = Date.now() + 8000;
  let n = await darkPixels(client, pdf, VIEW);
  while (!ok(n) && Date.now() < deadline) {
    await sleep(50);
    n = await darkPixels(client, pdf, VIEW);
  }
  if (!ok(n)) {
    throw new Error(`issue-6567: ${what}: ${n} dark pixels`);
  }
}

// Discussion #3246. A 19pt stroke on a pixel center gives exactly 1, 3,
// 5, ... 19 solid rows at levels 1 through 10, at 100% zoom.
async function testLineWeightLevels() {
  const appdata = writeAppdata("line-weight-level", "LineWeightLevel = 5\nEngineeringDrawingEnhance = auto");
  const pdf = tmpPath("line-weight-level.pdf");
  writeFileSync(pdf, buildPdf(100.5, 19));
  const { proc, client } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.waitForRenderIdle();
    async function check(level: number, cmd?: string) {
      if (cmd) {
        await client.request(ControlCommand.TestInvokeCommand, [cmd]);
      }
      // Snapping at level 1 adds a square end cap.
      const expected = level === 1 ? LINE_DX + 1 : LINE_DX * (2 * level - 1);
      await waitView(client, pdf, (n) => n === expected, `level ${level} after ${cmd ?? "startup"}`);
    }
    await check(5);
    // At 200%, blend 1px with 38px. The resulting 17.44px covers 18 rows.
    const zoomed = await darkPixels(client, pdf, VIEW, 200);
    if (zoomed !== 2 * LINE_DX * 18) {
      throw new Error(`level 5 at 200%: ${zoomed} nonwhite pixels`);
    }
    if ((await darkPixels(client, pdf, EXPORT)) !== LINE_DX * 19) {
      throw new Error("level 5 affected export");
    }
    await check(1, "CmdToggleLineWeights");
    await check(5, "CmdToggleLineWeights");
    for (let level = 4; level >= 1; level--) {
      await check(level, "CmdDecreaseLineWeight");
    }
    await check(1, "CmdDecreaseLineWeight");
    // Level 1 means off. Toggling restores the last visible stroke width.
    await check(2, "CmdToggleLineWeights");
    await check(1, "CmdToggleLineWeights");
    // Enough fine strokes to trigger CAD detection. Its minimum width at
    // 50% zoom must not spread a snapped hairline into neighboring rows.
    const cad = tmpPath("line-weight-cad.pdf");
    writeFileSync(cad, buildPdf(100.5, 0.1, 50));
    if ((await darkPixels(client, cad, VIEW, 50)) !== LINE_DX / 2 + 1) {
      throw new Error("CAD enhancement widened a level 1 hairline");
    }
    for (let level = 2; level <= 10; level++) {
      await check(level, "CmdIncreaseLineWeight");
    }
    await check(10, "CmdIncreaseLineWeight");
    await check(1, "CmdToggleLineWeights");
    await check(2, "CmdIncreaseLineWeight");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("issue-6567.pdf");
  writeFileSync(pdf, buildPdf());
  const { proc, client } = await launchControlled([pdf]);
  try {
    await client.waitForRenderIdle();
    await waitView(client, pdf, (n) => n >= THICK_MIN, "line weights on: line should be thick");

    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleLineWeights"]);
    await waitView(client, pdf, (n) => n > 0 && n <= THIN_MAX, "line weights off: line should be a hairline");
    // zoomed in 4x: length scales 4x, thickness must stay ~1px (not 4px)
    const zoomedZoom = 400;
    const zoomedThinMax = LINE_DX * (zoomedZoom / 100) * 2.5;
    const zoomed = await darkPixels(client, pdf, VIEW, zoomedZoom);
    if (zoomed <= 0 || zoomed > zoomedThinMax) {
      throw new Error(
        `issue-6567: line weights off at ${zoomedZoom}% must stay 1px thick (<= ${zoomedThinMax}), got ${zoomed} dark pixels`,
      );
    }
    // wherever the line falls between pixels, and at any zoom, it's one solid row
    let i = 0;
    for (const y of [100, 100.25, 100.5, 100.75]) {
      const offPdf = tmpPath(`issue-6567-${++i}.pdf`);
      writeFileSync(offPdf, buildPdf(y));
      for (const zoom of [100, 150, 400]) {
        const res = await client.request(ControlCommand.TestRenderPageColors, [offPdf, 1, zoom, VIEW]);
        const raw = String(res[1] ?? "");
        const box = /box=(\d+),(\d+),(\d+),(\d+)/.exec(raw);
        const gray = Number(/gray=(\d+)/.exec(raw)?.[1] ?? -1);
        const rows = box ? Number(box[4]) - Number(box[2]) : -1;
        if (rows !== 1 || gray !== 0) {
          throw new Error(
            `issue-6567: hairline at y=${y} zoom=${zoom}% is ${rows} rows, ${gray} gray pixels: ${raw.trim()}`,
          );
        }
      }
    }

    const exported = await darkPixels(client, pdf, EXPORT);
    if (exported < THICK_MIN) {
      throw new Error(`issue-6567: export must keep the line width, got ${exported} dark pixels`);
    }

    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleLineWeights"]);
    await waitView(client, pdf, (n) => n >= THICK_MIN, "line weights back on: line should be thick");
  } finally {
    client.close();
    await killAndWait(proc);
  }
  await testLineWeightLevels();
}

if (import.meta.main) {
  await runStandalone(testit);
}
