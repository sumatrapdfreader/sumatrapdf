// #6827: a tab's path tooltip should stay outside the strip no matter where
// the pointer entered. Duplicate tabs must move it even with identical text.
import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { isDeepStrictEqual } from "node:util";
import { ControlCommand as C } from "./control.ts";
import { USE_NG, makeBlankPdf, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { findChildByClass, killAndWait, launchControlled } from "./win-automation.ts";
import * as w from "./winapi.ts";

const WM_SETCURSOR = 0x20;

export function visibleTooltip(pid: number) {
  let tip = 0;
  w.enumWindows((h) => {
    if (w.getWindowPid(h) === pid && w.isWindowVisible(h) && w.getClassName(h) === "tooltips_class32") tip = h;
    return !tip;
  });
  return tip;
}

// On first show the tooltip corrects its position using the real bubble size.
export async function waitForTooltipRect(pid: number) {
  const hwnd = await pollUntil(() => visibleTooltip(pid), Boolean, { error: "missing tooltip" });
  let prev: ReturnType<typeof w.getWindowRect> | undefined;
  return pollUntil(
    () => w.getWindowRect(hwnd),
    (r) => {
      const stable = r.right > r.left && isDeepStrictEqual(prev, r);
      prev = r;
      return stable;
    },
    { error: "tooltip did not settle" },
  );
}

async function check(vertical: boolean, rtl: boolean) {
  const dir = writeAppdata(
    "issue-6827",
    `UiLanguage = ${rtl ? "he" : "en"}
ShowCaption = true
ShowMenubar = true
UseTabs = true
TabWidth = 120
NoHomeTab = true
VerticalTabs = ${vertical}
VerticalTabsWidth = 150
RestoreSession = false
CheckForUpdates = false`,
  );
  const file = join(
    dir,
    "A long document title with several words and a subtitle from the same collection and references to other documents in the library.pdf",
  );
  writeFileSync(file, makeBlankPdf(), "latin1");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-window-pos", "980x700@100x80", file], {
    env: { ...process.env, SUMATRA_DPI_OVERRIDE: "250" },
  });
  try {
    await client.waitForRenderIdle();
    await client.request(C.TestInvokeCommand, ["CmdDuplicateInNewTab"]);
    await client.waitForRenderIdle();
    const raw = String((await client.request(C.TestTabWidths, []))[1]);
    if (USE_NG) {
      // GPUI draws tips in a separate layer. Check the placement requested
      // for that layer and that a long path wraps inside the window.
      const tab = /at x=(\d+) y=(\d+)/.exec(raw);
      assert.ok(tab, raw);
      await client.request(C.TestInput, ["move", Number(tab[1]) + 12, Number(tab[2]) + 2, 0, 0]);
      // gpui::Placement values for Bottom, Left and Right.
      const side = vertical ? (rtl ? 2 : 3) : 1;
      const ui = await pollUntil(
        async () => String((await client.request(C.TestUiState, []))[1]),
        (s) => s.includes("tipPlacement=" + side),
        { error: (s) => "wrong tab tooltip placement: " + s },
      );
      const text = /tip='([^']+)'/.exec(ui)?.[1] ?? "";
      assert.ok(text.includes("\n") && text.replaceAll("\n", "").includes(file), text);
      return;
    }
    const tabs = findChildByClass(frame, "SumatraTabsCtrlClass");
    assert.ok(tabs);
    let strip = w.getWindowRect(tabs);
    const width = Number(/^dx=(\d+)/.exec(raw)?.[1]);
    const height = vertical ? Number(/dy=(\d+)/.exec(raw)?.[1]) : strip.bottom - strip.top;
    assert.ok(width > 0 && height > 0, raw);
    const hover = async (idx: number, x: number, y: number) => {
      const left = rtl ? strip.right - width : strip.left;
      const col = vertical ? 0 : rtl ? -idx : idx;
      w.setCursorPos(left + col * width + x, strip.top + (vertical ? idx * height : 0) + y);
      w.sendMessage(tabs, WM_SETCURSOR, tabs, w.packCoords(1, w.WM_MOUSEMOVE));
      assert.equal(visibleTooltip(proc.pid!), 0, "tab tooltip appeared immediately");
      const tip = await waitForTooltipRect(proc.pid!);
      const info = JSON.stringify({ vertical, rtl, strip, tip });
      if (vertical) assert.ok(tip.left >= strip.right || tip.right <= strip.left, info);
      else assert.ok(tip.top >= strip.bottom || tip.bottom <= strip.top, info);
      return tip;
    };
    const first = await hover(0, 20, 2);
    const second = await hover(1, width - 20, height - 2);
    assert.deepEqual(await hover(0, width - 20, height - 2), first, "the entry point moved the tooltip");
    if (vertical) {
      assert.equal(second.top - first.top, height, "same path in two tabs must move the tooltip");
    } else {
      assert.ok(first.top >= strip.bottom, "prefer below when there is room");
      // Leave no room below the strip. Clamping alone would cover the tab.
      const box = w.getWindowRect(frame);
      const bottom = w.getWorkArea().bottom;
      w.sendMessage(tabs, w.WM_MOUSELEAVE, 0, 0);
      w.setWindowPos(frame, box.left, box.top + bottom - strip.bottom - 2, box.right - box.left, box.bottom - box.top);
      strip = w.getWindowRect(tabs);
      const above = await hover(0, 20, 2);
      assert.ok(above.bottom <= strip.top, JSON.stringify({ above, strip }));
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!USE_NG && !w.hasInteractiveDesktop()) return;
  w.setProcessDpiAware();
  const old = USE_NG ? null : w.getCursorPos();
  try {
    if (old) w.setCursorPos(560, 480);
    for (const vertical of [false, true]) for (const rtl of [false, true]) await check(vertical, rtl);
  } finally {
    if (old) w.setCursorPos(old.x, old.y);
  }
}

if (import.meta.main) await runStandalone(testit);
