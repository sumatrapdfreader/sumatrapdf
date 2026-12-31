// #6828: only adjacent inactive tabs share a short vertical separator.
// Inspect the leading edge of each tab before and after a selection change.
import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type LayoutInfo } from "./control.ts";
import { makeBlankPdf, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { captureWindowPixels } from "./winapi.ts";

function checkStrip(frame: number, layout: LayoutInfo, width: number, rtl: boolean, selected: number): string {
  const shot = captureWindowPixels(frame);
  if (!shot) return "no pixels";
  const strip = layout.items.tabs.rect;
  // GPUI reports logical coordinates even when the capture is in device pixels.
  const scale = USE_NG ? shot.w / layout.items.frame.rect.dx : 1;
  // PrintWindow mirrors the native RTL client. In ng the pixels follow screen order.
  const fromRight = rtl && USE_NG;
  const start = fromRight ? strip.x + strip.dx - 1 : strip.x;
  const dir = fromRight ? -1 : 1;
  for (let i = 0; i < 4; i++) {
    if (i === selected) continue;
    const x = Math.floor((start + dir * i * width + 0.5) * scale);
    const edge = (fraction: number) => {
      const row = Math.floor((strip.y + strip.dy * fraction) * scale);
      const offset = (row * shot.w + x) * 4;
      return shot.data[offset]! | (shot.data[offset + 1]! << 8) | (shot.data[offset + 2]! << 16);
    };
    const bg = edge(0.05);
    const mid = edge(0.5);
    const want = i > 0 && i - 1 !== selected;
    if (edge(0.95) !== bg || edge(0.25) !== mid || edge(0.75) !== mid || (mid !== bg) !== want) {
      return `tab ${i} at x=${x}, selected=${selected}, expected separator=${want}, top=${bg.toString(16)}, middle=${mid.toString(16)}`;
    }
  }
  return "ok";
}

async function check(rtl: boolean) {
  const dir = writeAppdata(
    "issue-6828",
    `UiLanguage = ${rtl ? "he" : "en"}
Theme = ${rtl ? "Dark" : "Light"}
NoHomeTab = true
UseTabs = true
ShowCaption = true
ShowMenubar = true
TabsEqualWidth = true
TabWidth = ${rtl ? 60 : 120}
RestoreSession = false
CheckForUpdates = false`,
  );
  const files = ["One", "Two", "Three", "Four"].map((name) => {
    const path = join(dir, name + ".pdf");
    writeFileSync(path, makeBlankPdf(), "latin1");
    return path;
  });
  const { proc, client, frame } = await launchControlled(["-appdata", dir, ...files]);
  try {
    await client.waitForRenderIdle();
    const widths = async () => String((await client.request(ControlCommand.TestTabWidths, []))[1]);
    const initial = await widths();
    const width = Number(/^dx=(\d+)/.exec(initial)?.[1]);
    assert.ok(width > 0, initial);
    for (const selected of [3, 1]) {
      if (selected === 1) await client.selectTab(selected);
      const layout = await client.layout();
      await pollUntil(
        () => checkStrip(frame, layout, width, rtl, selected),
        (s) => s === "ok",
        { error: (s) => `rtl=${rtl}: ${s}` },
      );
      assert.equal(await widths(), initial, "moving the separator changed tab positions");
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await check(false);
  await check(true);
}

if (import.meta.main) await runStandalone(testit);
