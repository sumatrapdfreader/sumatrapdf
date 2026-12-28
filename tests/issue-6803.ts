// Hovering over an inactive tab exposes its close button above 64 DIPs.
// Check the actual click target and selection before and after the release.
import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { ControlCommand as C } from "./control.ts";
import { USE_NG, makeTextPdf, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { findChildByClass, killAndWait, launchControlled } from "./win-automation.ts";
import {
  clientToScreen,
  getClientRect,
  getDpiForWindow,
  packCoords,
  raiseProcessWindows,
  sendMessage,
  setCursorPos,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";

async function check(width: number, always: boolean, vertical = false, equalWidth = true) {
  const files = ["first", "second", "current"].map((name) => {
    const path = tmpPath("hover-" + name + ".pdf");
    writeFileSync(path, makeTextPdf(name));
    return path;
  });
  const settings = [
    "UiLanguage = en",
    "RestoreSession = false",
    "CheckForUpdates = false",
    "NoHomeTab = true",
    "TabsEqualWidth = " + equalWidth,
    "TabWidth = " + width,
    "VerticalTabs = " + vertical,
  ];
  if (always) settings.push("TabAlwaysShowCloseOnHover = true");
  const dir = writeAppdata("issue-6803", settings.join("\n"));
  const { proc, client, frame } = await launchControlled(["-appdata", dir, ...files]);
  try {
    await client.waitForRenderIdle();
    // A window covering the tab strip can cause WM_MOUSELEAVE between move and press.
    if (!USE_NG) raiseProcessWindows(proc.pid);
    const tabs = async () => String((await client.request(C.TestTabWidths, []))[1]);
    const current = async () => String((await client.request(C.TestCurrentTab, []))[1]);
    await pollUntil(current, (s) => s.includes("hover-current.pdf"), { error: "last tab not selected" });
    const raw = await tabs();
    const tab = /^dx=(\d+) text=hover-first\.pdf(?:\n  at x=(\d+) y=(\d+) dy=(\d+))?/.exec(raw);
    assert.ok(tab, raw);
    const scale = USE_NG ? 1 : getDpiForWindow(frame) / 96;
    const dx = +tab[1]!;
    if (!vertical) assert.equal(dx, Math.round(width * scale), raw);
    const hwnd = USE_NG ? frame : findChildByClass(frame, "SumatraTabsCtrlClass");
    const x = (USE_NG ? +tab[2]! : 0) + dx - Math.round(12 * scale);
    const y = USE_NG
      ? +tab[3]! + Math.floor(+tab[4]! / 2)
      : Math.floor((vertical ? +tab[4]! : getClientRect(hwnd).bottom) / 2);
    async function mouse(action: "move" | "down" | "up", px = x) {
      if (USE_NG) {
        await client.request(C.TestInput, [action, px, y, 0, 0]);
      } else {
        const pt = clientToScreen(hwnd, px, y);
        setCursorPos(pt.x, pt.y);
        const message = { move: WM_MOUSEMOVE, down: WM_LBUTTONDOWN, up: WM_LBUTTONUP }[action];
        sendMessage(hwnd, message, action === "down" ? 1 : 0, packCoords(px, y));
      }
      await Bun.sleep(100);
    }
    await mouse("move", x - Math.floor(dx / 2));
    assert.equal(await tabs(), raw, "hover moved the tabs");
    await mouse("move");
    await mouse("down");
    const during = await current();
    await mouse("up");
    const closes = vertical || always || width > 64;
    const label = JSON.stringify({ width, always, vertical, equalWidth });
    if (closes) {
      assert.match(during, /hover-current\.pdf/, label + " selected the background tab on press: " + during);
    } else {
      await pollUntil(current, (s) => s.includes("hover-first.pdf"), { error: label + " failed to select" });
      assert.equal(await tabs(), raw, label + " changed the strip");
      // The selected tab still has a close button, even at the threshold.
      await mouse("down");
      await mouse("up");
    }
    await pollUntil(tabs, (s) => !s.includes("hover-first.pdf"), { error: label + " failed to close" });
    if (closes) assert.match(await current(), /hover-current\.pdf/, label);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await check(65, false);
  await check(64, false);
  await check(60, true);
  await check(60, false, true);
  await check(65, false, false, false);
}

if (import.meta.main) await runStandalone(testit);
