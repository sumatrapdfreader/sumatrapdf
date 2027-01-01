// A toolbar button's tooltip must go away when another app is activated. The
// tip hid only on WM_MOUSELEAVE, which Alt+Tab doesn't send, so it stayed on
// top of the other app.
//
// Prompted by the gaoqiangks/sumatrapdf fork (123ed81073), which turned
// toolbar tooltips off by default instead.

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { cmdId, pollUntil, ROOT, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { findChildByClass, killAndWait, launchControlled } from "./win-automation.ts";
import {
  clientToScreen,
  enumWindows,
  getClassName,
  getCursorPos,
  getWindowPid,
  getWindowRect,
  packCoords,
  sendMessage,
  setProcessDpiAware,
  setWindowPos,
  sleep,
  WM_MOUSEMOVE,
} from "./winapi.ts";

const WM_SETCURSOR = 0x20;
const WM_ACTIVATEAPP = 0x1c;
const TTM_GETTOOLCOUNT = 0x040d;

function toolCount(pid: number): number {
  let count = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && getClassName(hwnd) === "tooltips_class32") {
      count += Number(sendMessage(hwnd, TTM_GETTOOLCOUNT, 0, 0));
    }
    return true;
  });
  return count;
}

export async function testit(): Promise<void> {
  if (USE_NG) {
    console.log("SKIP toolbar-tooltip-deactivate: ng draws its tooltips with gpui");
    return;
  }
  setProcessDpiAware();
  const dir = tmpPath("toolbar-tooltip-deactivate");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), "UiLanguage = en\nSearchUIFloating = false\n");

  const pdf = join(ROOT, "tests", "issue-2423.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-window-pos", "1400x900@60x60", pdf]);
  try {
    await client.waitForRenderIdle();
    const bar = findChildByClass(frame, "SUMATRA_VIRT_TOOLBAR");
    if (!bar) {
      throw new Error("toolbar-tooltip-deactivate: toolbar window missing");
    }
    const raw = String((await client.request(ControlCommand.TestToolbarButtons, []))[1]);
    const rect = new RegExp(
      `^idx=\\d+ cmd=${cmdId("CmdFindFirst")} hidden=0 rect=(-?\\d+),(-?\\d+),(-?\\d+),(-?\\d+)`,
      "m",
    ).exec(raw);
    if (!rect) {
      throw new Error(`toolbar-tooltip-deactivate: visible Find button missing:\n${raw}`);
    }
    const x = Math.floor((Number(rect[1]) + Number(rect[3])) / 2);
    const y = Math.floor((Number(rect[2]) + Number(rect[4])) / 2);
    // the tip follows GetCursorPos(): move the window so Find is under the
    // pointer instead of moving the pointer (no interactive desktop here)
    const pt = getCursorPos();
    const at = clientToScreen(bar, x, y);
    const box = getWindowRect(frame);
    setWindowPos(frame, box.left + pt.x - at.x, box.top + pt.y - at.y, box.right - box.left, box.bottom - box.top);
    const now = clientToScreen(bar, x, y);
    if (Math.abs(now.x - pt.x) > 2 || Math.abs(now.y - pt.y) > 2) {
      throw new Error(`toolbar-tooltip-deactivate: Find at ${now.x},${now.y}, not under the pointer ${pt.x},${pt.y}`);
    }

    const before = toolCount(proc.pid!);
    sendMessage(bar, WM_SETCURSOR, bar, packCoords(1, WM_MOUSEMOVE));
    // Deactivation also cancels a tip that hasn't appeared yet.
    sendMessage(frame, WM_ACTIVATEAPP, 0, 0);
    await sleep(250);
    if (toolCount(proc.pid!) !== before) throw new Error("pending tooltip survived deactivation");
    sendMessage(frame, WM_ACTIVATEAPP, 1, 0);
    sendMessage(bar, WM_SETCURSOR, bar, packCoords(1, WM_MOUSEMOVE));
    await pollUntil(
      () => toolCount(proc.pid!),
      (n) => n === before + 1,
      { error: "missing Find tooltip" },
    );
    // another app took over: Windows sends WM_ACTIVATEAPP(FALSE), no WM_MOUSELEAVE
    sendMessage(frame, WM_ACTIVATEAPP, 0, 0);
    const after = toolCount(proc.pid!);
    if (after !== before) {
      throw new Error(`toolbar-tooltip-deactivate: tip still up after switching apps (${after - before} tools)`);
    }
  } finally {
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
