import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { makePdf, waitFor } from "./issue-6252.ts";
import { runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { findCanvas, killAndWait, launchControlled } from "./win-automation.ts";
import { getClientRect, getDpiForWindow } from "./winapi.ts";

async function measure(width: number, height: number) {
  const settings = [
    "CitationHoverDelay = 100",
    "CitationHoverMaxWidth = " + width,
    "CitationHoverMaxHeight = " + height,
  ];
  const dir = writeAppdata("citation-size", settings.join("\n"));
  const doc = join(dir, "doc.pdf");
  // An explicit link zoom fills the available area. Keep PDF offsets unchanged.
  writeFileSync(doc, makePdf().replace("/XYZ 72 600 null", "/XYZ 72 600 2.00"), "latin1");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, doc]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    const rc = getClientRect(findCanvas(frame));
    const x = Math.floor(rc.right / 2);
    const y = Math.floor(rc.bottom / 3);
    const [code, msg] = await client.request(ControlCommand.TestRefHover, ["show", x, y]);
    assert.equal(code, 0, String(msg));
    await waitFor(client, "preview did not open", (p) => p.visible && p.page === 2);
    const [, state] = await client.request(ControlCommand.TestRefHover, []);
    const m = /popup=(\d+),(\d+)/.exec(String(state));
    assert.ok(m, String(state));
    const scale = USE_NG ? 1 : getDpiForWindow(frame) / 96;
    return { w: +m[1]! / scale, h: +m[2]! / scale };
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const auto = await measure(0, 0);
  const small = await measure(144, 96);
  assert.ok(small.w > 0 && small.w <= 145 && small.h > 0 && small.h <= 97, JSON.stringify(small));
  assert.ok(auto.w > small.w && auto.h > small.h, JSON.stringify({ auto, small }));
}

if (import.meta.main) await runStandalone(testit);
