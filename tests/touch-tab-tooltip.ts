// A finger tap on a tab switches to it and shows no tooltip. Windows leaves
// the cursor where the finger was, and the mouse messages it makes from the
// tap used to pop up the tab's path tooltip there and keep it up.
//
// Run: bun tests/touch-tab-tooltip.ts [-ng] [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, prepareTouchTarget } from "./win-automation.ts";
import {
  clientToScreen,
  enumChildWindows,
  enumWindows,
  getClassName,
  getDpiForWindow,
  getWindowPid,
  getWindowRect,
  injectTouch,
  isWindowVisible,
  POINTER_FLAG_DOWN,
  POINTER_FLAG_UP,
  setProcessDpiAware,
  sleep,
} from "./winapi.ts";

const name = "touch-tab-tooltip";

type Pt = { x: number; y: number };

async function tap(p: Pt): Promise<void> {
  injectTouch(p.x, p.y, POINTER_FLAG_DOWN);
  await sleep(60);
  injectTouch(p.x, p.y, POINTER_FLAG_UP);
}

async function currentTab(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestCurrentTab, []))[1] ?? "");
}

// the middle of the first document's tab (Home is tab 0), in screen pixels
async function firstDocTab(client: ControlClient, frame: number): Promise<Pt> {
  const raw = String((await client.request(ControlCommand.TestTabWidths, []))[1] ?? "");
  if (USE_NG) {
    // ng: "  at x= y= dy=" under each tab, in frame DIPs
    const ats = [...raw.matchAll(/at x=(-?\d+) y=(-?\d+) dy=(\d+)/g)];
    const dxs = [...raw.matchAll(/^dx=(\d+)/gm)];
    if (ats.length < 2 || dxs.length < 2) {
      throw new Error(`${name}: no tab positions: ${raw}`);
    }
    const scale = getDpiForWindow(frame) / 96;
    const x = (+ats[1]![1]! + +dxs[1]![1]! / 2) * scale;
    const y = (+ats[1]![2]! + +ats[1]![3]! / 2) * scale;
    return clientToScreen(frame, Math.round(x), Math.round(y));
  }
  let tabs = 0;
  enumChildWindows(frame, (h) => {
    if (getClassName(h) === "SumatraTabsCtrlClass") {
      tabs = h;
    }
    return !tabs;
  });
  const dxs = [...raw.matchAll(/^dx=(\d+)/gm)].map((m) => +m[1]!);
  if (!tabs || dxs.length < 2) {
    throw new Error(`${name}: no tab strip: ${raw}`);
  }
  const r = getWindowRect(tabs);
  return { x: r.left + dxs[0]! + Math.round(dxs[1]! / 2), y: Math.round((r.top + r.bottom) / 2) };
}

// the tooltip showing, or about to show, or "" for none
async function tooltip(client: ControlClient, pid: number): Promise<string> {
  if (USE_NG) {
    const ui = String((await client.request(ControlCommand.TestUiState, []))[1] ?? "");
    return /\btip='([^']*)'/.exec(ui)?.[1] ?? "";
  }
  let tip = "";
  enumWindows((h) => {
    if (getWindowPid(h) === pid && isWindowVisible(h) && getClassName(h) === "tooltips_class32") {
      const r = getWindowRect(h);
      tip = `tooltip window at ${r.left},${r.top} ${r.right - r.left}x${r.bottom - r.top}`;
    }
    return !tip;
  });
  return tip;
}

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    return;
  }
  setProcessDpiAware();
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const first = join(dir, "first-document.pdf");
  const second = join(dir, "second-document.pdf");
  writeFileSync(first, makeBlankPdf(), "latin1");
  writeFileSync(second, makeBlankPdf(), "latin1");
  const { proc, client, frame } = await launchControlled([first, second]);
  try {
    await client.waitForRenderIdle();
    // its tap lands on the tab strip's empty end, which in the original app
    // opens a Home tab: the first document is still tab 1. (A tap on the page
    // instead would leave ng touch-scrolling, its later moves never hovering.)
    await prepareTouchTarget(proc.pid!, frame);
    if ((await currentTab(client)).includes("first-document")) {
      throw new Error(`${name}: the first document is current already`);
    }

    await tap(await firstDocTab(client, frame));
    await pollUntil(
      () => currentTab(client),
      (t) => t.includes("first-document"),
      { error: (t) => `${name}: the tap didn't switch tabs: ${t}` },
    );
    // a mouse resting there shows it within half a second
    for (let t = 0; t < 1500; t += 100) {
      const tip = await tooltip(client, proc.pid!);
      if (tip) {
        throw new Error(`${name}: a tooltip came up after the tap: ${tip}`);
      }
      await sleep(100);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
