// The active tab used to paint the unused part of the strip in its own color.
// Check the backgrounds, optional indicator and title after switching away from the last tab.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type LayoutInfo } from "./control.ts";
import { makePdf, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { captureWindowPixels } from "./winapi.ts";

const active = 0xffe6b0;
const inactive = 0x332a40;
const control = 0x161b22;
const strip = 0x224466;

type Theme = { custom: boolean; indicator?: boolean; rtl?: boolean };

function checkPixels(
  frame: number,
  layout: LayoutInfo,
  widths: string,
  selected: number,
  vertical: boolean,
  { custom, indicator, rtl }: Theme,
): string {
  const shot = captureWindowPixels(frame);
  if (!shot) return "no window pixels";
  const { w, data } = shot;
  const scale = USE_NG ? w / layout.items.frame.rect.dx : 1;
  const tabs = layout.items.tabs.rect;
  const dx = Number(/^dx=(\d+)/.exec(widths)?.[1]);
  const dy = vertical ? Number(/dy=(\d+)/.exec(widths)?.[1]) : tabs.dy;
  if (!dx || !dy) return "missing tab dimensions";
  // PrintWindow mirrors the native RTL client. NG reports screen order.
  const fromRight = rtl && USE_NG;
  const rgb = (x: number, y: number) => {
    const col = tabs.x + (fromRight ? tabs.dx - 1 - x : x);
    const i = (Math.floor((tabs.y + y + 0.5) * scale) * w + Math.floor((col + 0.5) * scale)) * 4;
    return (data[i + 2]! << 16) | (data[i + 1]! << 8) | data[i]!;
  };
  // Sample past the + button, including after switching away from the last tab.
  if (!vertical && rgb(3.5 * dx, 0) !== (custom ? strip : control)) return "wrong strip color";
  let hasInactive = false;
  for (let i = 0; i < 3; i++) {
    const pixel = (x: number, y: number) => rgb(x + (vertical ? 0 : i * dx), y + (vertical ? i * dy : 0));
    const bg = pixel(0, 0);
    if ((bg === active) !== (i === selected)) return `wrong background on tab ${i}`;
    if (bg === inactive) hasInactive = true;
    const midX = Math.floor(dx / 2);
    const midY = Math.floor(dy / 2);
    const mark = vertical ? pixel(0, midY) : pixel(midX, 0);
    if ((mark !== bg) !== (!!indicator && i === selected)) return `wrong indicator on tab ${i}`;
    if (i !== selected) continue;
    if (indicator && (mark === 0 || (custom && mark >> 16 >= ((mark >> 8) & 255)))) {
      return "expected a muted line tinted by the title color";
    }
    // The line stops short of both corners and leaves the other three edges clear.
    if (
      pixel(dx - 1, 0) !== bg ||
      pixel(0, dy - 1) !== bg ||
      pixel(dx - 1, midY) !== bg ||
      pixel(midX, dy - 1) !== bg ||
      (vertical ? pixel(midX, 0) : pixel(0, midY)) !== bg
    ) {
      return "unexpected outline";
    }
    // Sample the title away from the close button. With white TextColor,
    // automatic contrast must choose black on the light orange background.
    let ink = 0;
    for (let row = Math.floor(dy / 4); row < dy * 0.75; row++) {
      for (let x = 4; x < dx * 0.65; x++) {
        const c = pixel(x, row);
        const r = c >> 16,
          g = (c >> 8) & 255,
          b = c & 255;
        if (custom ? g > r + 60 && g > b + 40 : Math.max(r, g, b) < 70) ink++;
      }
    }
    if (ink < 3) return `expected ${custom ? "green" : "black"} title, found ${ink} pixels`;
  }
  return hasInactive ? "ok" : "missing inactive tab";
}

async function checkTheme(theme: Theme) {
  const { custom, indicator, rtl } = theme;
  const dir = writeAppdata(
    "issue-6747-" + custom,
    `UiLanguage = ${rtl ? "he" : "en"}
NoHomeTab = true
ShowCaption = true
ShowMenubar = true
${indicator === undefined ? "" : "TabActiveIndicator = " + indicator}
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
    for (const vertical of [false, true]) {
      if (vertical) {
        await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleVerticalTabs on"]);
        await client.waitForRenderIdle();
      }
      for (const selected of [2, 1]) {
        await client.selectTab(selected);
        await pollUntil(
          async () => {
            const layout = await client.layout();
            const widths = String((await client.request(ControlCommand.TestTabWidths, []))[1]);
            return checkPixels(frame, layout, widths, selected, vertical, theme);
          },
          (s) => s === "ok",
          { error: (s) => `issue-6747 (indicator=${indicator} vertical=${vertical} rtl=${rtl} tab=${selected}): ${s}` },
        );
      }
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await checkTheme({ custom: true });
  await checkTheme({ custom: false, indicator: false });
  await checkTheme({ custom: true, indicator: true });
  await checkTheme({ custom: false, indicator: true, rtl: true });
}

if (import.meta.main) await runStandalone(testit);
