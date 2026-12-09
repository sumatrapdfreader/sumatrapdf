// A tab's tooltip shows the file's size. It was looked up on every hover, on
// the UI thread, which blocks on an offline network share. The size is now
// looked up once per load (and when the unsaved state changes).
//
// ng only: it counts the lookups through -dbg-control.
// Run: bun tests/tab-tooltip-size.ts [--no-build] -ng

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { makePdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

const kHovers = 6;

async function lookups(client: ControlClient): Promise<number> {
  const s = String((await client.request(ControlCommand.TestUiState, ["tipsizes", 0]))[1] ?? "");
  const m = /\blookups=(\d+)/.exec(s);
  if (!m) {
    throw new Error(`tab-tooltip-size: bad tipsizes reply: ${s}`);
  }
  return +m[1]!;
}

// the centers of the tabs, by title
async function tabCenters(client: ControlClient): Promise<Map<string, { x: number; y: number }>> {
  const raw = String((await client.request(ControlCommand.TestTabWidths, []))[1] ?? "");
  const res = new Map<string, { x: number; y: number }>();
  for (const m of raw.matchAll(/^dx=(\d+) text=(.*)\n {2}at x=(-?\d+) y=(-?\d+) dy=(\d+)$/gm)) {
    res.set(m[2]!, { x: +m[3]! + Math.floor(+m[1]! / 2), y: +m[4]! + Math.floor(+m[5]! / 2) });
  }
  return res;
}

export async function testit(): Promise<void> {
  if (!USE_NG) {
    console.log("SKIP tab-tooltip-size: ng only (run with -ng)");
    return;
  }
  const dir = tmpPath("tab-tooltip-size");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdfs = [join(dir, "a.pdf"), join(dir, "b.pdf")];
  for (const p of pdfs) {
    writeFileSync(p, makePdf(2, 601, 0, 0), "latin1");
  }

  const { proc, client } = await launchControlled(pdfs);
  try {
    await client.waitForRenderIdle();
    // a reused process opens the files over DDE, and may have no Home tab:
    // wait for both document tabs by name
    const centers = await pollUntil(
      () => tabCenters(client),
      (m) => m.has("a.pdf") && m.has("b.pdf"),
      { error: (m) => `tab-tooltip-size: want the a.pdf and b.pdf tabs, got ${[...m.keys()].join(", ")}` },
    );
    const tabs = [centers.get("a.pdf")!, centers.get("b.pdf")!];
    const before = await lookups(client);
    for (let i = 0; i < kHovers; i++) {
      const t = tabs[i % 2]!;
      await client.request(ControlCommand.TestInput, ["move", t.x, t.y, 0, 0]);
      await sleep(50);
    }
    const n = (await lookups(client)) - before;
    console.log(`tab-tooltip-size: ${n} size lookups for ${kHovers} tab hovers`);
    // each tab may look its size up once
    if (n > 2) {
      throw new Error(`tab-tooltip-size: ${n} size lookups for ${kHovers} tab hovers, want <= 2`);
    }
    if (n === 0 && before === 0) {
      throw new Error("tab-tooltip-size: hovering the tabs never built a tooltip");
    }
  } finally {
    client.close();
    await killAndWait(proc);
    rmSync(dir, { recursive: true, force: true });
  }
  console.log("tab-tooltip-size: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
