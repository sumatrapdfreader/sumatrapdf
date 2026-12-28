// An illustration opens over the page. Zoom and dismissal must leave the page in place.
import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { makeEpub } from "./epub-first-page-image.ts";
import { USE_NG, cmdId, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import {
  canvasBox,
  clickAt,
  findCanvas,
  killAndWait,
  launchControlled,
  ngInput,
  sendCommand,
} from "./win-automation.ts";
import { clientToScreen, packCoords, sendMessage, WM_MOUSEWHEEL } from "./winapi.ts";

export async function testit(): Promise<void> {
  const epub = tmpPath("preview.epub");
  writeFileSync(epub, makeEpub());
  const dir = writeAppdata("preview", "DefaultDisplayMode = single page\nDefaultZoom = fit page\n");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, epub]);
  try {
    await client.waitForRenderIdle();
    const canvas = USE_NG ? 0 : findCanvas(frame);
    const box = await canvasBox(client, canvas);
    const x = box.x + (box.w >> 1);
    const y = box.y + (box.h >> 1);
    const click = () => (USE_NG ? ngInput(client, ["click", x, y, 0, 0]) : clickAt(canvas, x, y, 60));
    const preview = async () => /epubPreview=(-?\d+),(-?\d+),(\d+),(\d+)/.exec((await client.layout()).raw);
    const page = async () => (await client.layout()).raw.match(/^page n=1 .*/m)?.[0];
    const before = await page();
    await click();
    const fit = await preview();
    assert.ok(fit, "click did not open the EPUB image");
    assert.ok(Math.abs(+fit[3]! / +fit[4]! - 2 / 3) < 0.01);
    if (USE_NG) {
      await ngInput(client, ["wheel", x, y, 120, 0]);
    } else {
      const pt = clientToScreen(canvas, x, y);
      sendMessage(canvas, WM_MOUSEWHEEL, 120 << 16, packCoords(pt.x, pt.y));
    }
    const enlarged = await preview();
    assert.ok(enlarged && +enlarged[3]! > +fit[3]!, "wheel did not enlarge the preview");
    await click();
    assert.equal(await preview(), null);
    await click();
    assert.ok(await preview());
    sendCommand(frame, cmdId("CmdDefaultEsc"));
    await Bun.sleep(100);
    assert.equal(await preview(), null);
    assert.equal(await page(), before);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) await runStandalone(testit);
