// Fit Width must never need a horizontal scrollbar. A page's pixel width rounds
// up, so a zoom that came out a hair too big made the page 1px wider than the
// window at some window widths.
//
// Run: bun tests/fit-width-no-hscroll.ts [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { withControlledSumatra } from "./control.ts";
import { findCanvas, waitForFrame } from "./win-automation.ts";
import { assemblePdf, EXE, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { getWindowLong, GWL_STYLE, setWindowPos } from "./winapi.ts";

const WS_HSCROLL = 0x00100000;
const WS_VSCROLL = 0x00200000;

export async function testit(): Promise<void> {
  // ng draws its own scrollbars; DocumentLayout_ut.cpp covers the shared layout
  if (process.platform !== "win32" || USE_NG) return;
  const dir = tmpPath("fit-width-no-hscroll");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "letter.pdf");
  const page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>";
  writeFileSync(
    pdf,
    assemblePdf(["<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>", page, page]),
    "latin1",
  );
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), "RestoreSession = false\nScrollbars = windows\n");

  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      const frame = await waitForFrame(proc.pid!);
      const canvas = findCanvas(frame);
      if (!canvas) {
        throw new Error("fit-width-no-hscroll: no canvas");
      }
      const bad: number[] = [];
      let sawVScroll = false;
      for (let dx = 700; dx < 860; dx++) {
        setWindowPos(frame, 20, 20, dx, 600);
        await client.waitForRenderIdle();
        const style = getWindowLong(canvas, GWL_STYLE);
        sawVScroll ||= (style & WS_VSCROLL) !== 0;
        if (style & WS_HSCROLL) {
          bad.push(dx);
        }
      }
      // proves the document was laid out and the style bits are the ones read
      if (!sawVScroll) {
        throw new Error("fit-width-no-hscroll: no vertical scrollbar at any width");
      }
      if (bad.length > 0) {
        throw new Error(`fit-width-no-hscroll: horizontal scrollbar at window widths ${bad.join(", ")}`);
      }
    },
    ["-appdata", dir, "-view", "continuous", "-zoom", "fit width", pdf],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
