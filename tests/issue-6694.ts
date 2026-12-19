// #6694: with Scrollbars other than windows and a document open at start, the
// Home tab's search box stayed where it was created, at the canvas's 0,0. Its
// cue text showed clipped in the corner and the drawn box was empty. The edit
// was placed while hidden, and the layout skips hidden children.
//
// Run: bun tests/issue-6694.ts [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { makeBlankPdf, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { findCanvas, killAndWait, launchControlled } from "./win-automation.ts";
import { enumChildWindows, getClassName, getWindowRect, isWindowVisible } from "./winapi.ts";

type Box = { x: number; y: number; dx: number; dy: number };

// the visible Edit children of the canvas, relative to it
function canvasEdits(canvas: number): Box[] {
  const cr = getWindowRect(canvas);
  const res: Box[] = [];
  enumChildWindows(canvas, (h) => {
    if (getClassName(h) === "Edit" && isWindowVisible(h)) {
      const r = getWindowRect(h);
      res.push({ x: r.left - cr.left, y: r.top - cr.top, dx: r.right - r.left, dy: r.bottom - r.top });
    }
    return true;
  });
  return res;
}

async function check(mode: string): Promise<void> {
  const appdata = tmpPath(`issue-6694-${mode}`);
  rmSync(appdata, { recursive: true, force: true });
  mkdirSync(appdata, { recursive: true });
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    [`Scrollbars = ${mode}`, `CheckForUpdates = false`, ``].join("\n"),
  );
  const pdf = join(appdata, "issue-6694.pdf");
  writeFileSync(pdf, makeBlankPdf(2), "latin1");

  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.waitForRenderIdle();
    await client.selectTab(0);
    await client.waitForHomePainted();
    const edits = canvasEdits(findCanvas(frame));
    if (edits.length !== 1) {
      throw new Error(`issue-6694 (${mode}): expected 1 visible search edit, got ${JSON.stringify(edits)}`);
    }
    const e = edits[0];
    // placed in the header's search box: away from the corner and wider than
    // the edit's 57px default size
    if (e.x < 50 || e.y <= 0 || e.dx < 100) {
      throw new Error(`issue-6694 (${mode}): search edit not placed in its box: ${JSON.stringify(e)}`);
    }
    console.log(`issue-6694 (${mode}): search edit at ${e.x},${e.y} ${e.dx}x${e.dy}`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (USE_NG) {
    console.log("SKIP issue-6694: ng's search box is drawn by gpui, not an Edit child window");
    return;
  }
  await check("smart");
  await check("windows");
}

if (import.meta.main) {
  await runStandalone(testit);
}
