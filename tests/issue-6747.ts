// The active tab used to paint the unused part of the strip in its own color.
// Check the backgrounds, active outline and title after switching away from the last tab.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { makePdf, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { captureWindowPixels } from "./winapi.ts";

const active = 0xffe6b0;
const inactive = 0x332a40;
const control = 0x161b22;
const strip = 0x224466;

function checkPixels(frame: number, custom: boolean, last: boolean): string {
  const shot = captureWindowPixels(frame);
  if (!shot) return "no window pixels";
  const { w, h, data } = shot;
  const rgb = (x: number, y: number) => {
    const i = (y * w + x) * 4;
    return (data[i + 2]! << 16) | (data[i + 1]! << 8) | data[i]!;
  };
  // Find the solid top edge of the active tab without assuming a title bar
  // height, DPI or position of the Home tab.
  for (let y = 0; y < h / 3; y++) {
    let left = 0;
    while (left < w && rgb(left, y) !== active) left++;
    let right = left;
    while (right < w && rgb(right, y) === active) right++;
    if (right - left < 40) continue;
    const bar = custom ? strip : control;
    // Sample beyond the + button so its hover color doesn't affect the test.
    // The following document tab, if any, can also be hovered.
    const after = right + Math.floor((right - left) / 2);
    if (after >= w || (rgb(after, y) === bar) !== last) continue;
    let hasInactive = false;
    let hasStrip = false;
    for (let x = 0; x < w; x++) {
      if (rgb(x, y) === inactive) hasInactive = true;
      if (x >= after && rgb(x, y) === bar) hasStrip = true;
    }
    if (!hasInactive || !hasStrip) continue;
    // The active tab has a continuous frame inside the tab, distinct from
    // both the inactive tabs and the unused strip.
    let bottom = y;
    while (bottom < h && rgb(left + 2, bottom) === active) bottom++;
    const midX = Math.floor((left + right) / 2);
    const midY = Math.floor((y + bottom) / 2);
    const edge = rgb(left - 1, midY);
    if (
      edge === inactive ||
      edge === bar ||
      edge === active ||
      rgb(right, midY) !== edge ||
      rgb(midX, y - 1) !== edge ||
      rgb(midX, bottom) !== edge
    ) {
      return "missing active tab outline";
    }
    // Sample the title away from the close button. With white TextColor,
    // automatic contrast must choose black on the light orange background.
    let ink = 0;
    for (let row = y; row < bottom; row++) {
      for (let x = left + 4; x < left + (right - left) * 0.65; x++) {
        const c = rgb(x, row);
        const r = c >> 16,
          g = (c >> 8) & 255,
          b = c & 255;
        if (custom ? g > r + 60 && g > b + 40 : Math.max(r, g, b) < 70) ink++;
      }
    }
    return ink >= 3 ? "ok" : `expected ${custom ? "green" : "black"} title at ${left},${y}, found ${ink} pixels`;
  }
  return `missing ${last ? "last" : "middle"} active tab or wrong strip color`;
}

async function checkTheme(custom: boolean) {
  const dir = writeAppdata(
    "issue-6747-" + custom,
    `UiLanguage = en
RestoreSession = false
UseTabs = true
TabsEqualWidth = true
TabWidth = 140
Theme = Tab test
Themes [
  [
    Name = Tab test
    TextColor = #ffffff
    BackgroundColor = #0d1117
    ControlBackgroundColor = #161b22
    ActiveTabBackgroundColor = #ffe6b0
    InactiveTabBackgroundColor = #332a40
    ${custom ? "TabBarBackgroundColor = #224466\n    ActiveTabTextColor = #00a020" : ""}
    LinkColor = #6799bb
    ColorizeControls = true
  ]
]`,
  );
  const files = ["First", "Middle", "Last"].map((name) => {
    const path = join(dir, name + ".pdf");
    writeFileSync(path, makePdf(2, 600, 0, 0), "latin1");
    return path;
  });
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-window-pos", "1200x650@40x40", ...files]);
  try {
    await client.waitForRenderIdle();
    for (const last of [true, false]) {
      if (!last) await client.request(ControlCommand.TestInvokeCommand, ["CmdPrevTab"]);
      await pollUntil(
        async () => checkPixels(frame, custom, last),
        (s) => s === "ok",
        {
          error: (s) => `issue-6747 (custom=${custom}): ${s}`,
        },
      );
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await checkTheme(true);
  await checkTheme(false);
}

if (import.meta.main) await runStandalone(testit);
