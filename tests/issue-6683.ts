// Top notifications must move below chrome that pops over the canvas (a revealed
// hidden caption, the toolbar pushed below it, the auto-hide overlay toolbar)
// and return to the canvas top once it hides.
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { IS_MAC } from "./host.ts";
import type { ControlClient, LayoutInfo, LayoutItem } from "./control.ts";
import { cmdId, makeBlankPdf, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";
import {
  canMoveCursor,
  clientToScreen,
  enumChildWindows,
  getClassName,
  getParentWindow,
  getWindowRect,
  isWindowVisible,
  setCursorPos,
  sleep,
} from "./winapi.ts";

const kNotifClass = "SumatraWgDefaultWinClass";
const kCanvasClass = "SUMATRA_PDF_CANVAS";

const bottom = (it: LayoutItem) => it.rect.y + it.rect.dy;

// frame-client y of the highest visible notification on the canvas
function topNotifY(frame: number): number | null {
  const origin = clientToScreen(frame, 0, 0);
  let y: number | null = null;
  enumChildWindows(frame, (h) => {
    if (getClassName(h) === kNotifClass && isWindowVisible(h) && getClassName(getParentWindow(h)) === kCanvasClass) {
      const r = getWindowRect(h);
      const ny = r.top - origin.y;
      if (y === null || ny < y) y = ny;
    }
    return true;
  });
  return y;
}

interface Snap {
  layout: LayoutInfo;
  notifY: number | null;
}

async function waitFor(what: string, get: () => Promise<Snap>, ok: (v: Snap) => boolean): Promise<Snap> {
  const deadline = Date.now() + 5_000 * SLOW_BUILD_FACTOR;
  for (;;) {
    const v = await get();
    if (ok(v)) return v;
    if (Date.now() > deadline) {
      const items = v.layout.raw.split("\n").filter((l) => l.startsWith("item "));
      throw new Error(`issue-6683: ${what}\nnotification y=${v.notifY}\n${items.join("\n")}`);
    }
    await sleep(40);
  }
}

async function run(caption: boolean, toolbar: string, covered: (l: LayoutInfo) => number | null) {
  const name = `caption=${caption} toolbar=${toolbar}`;
  const dir = tmpPath(`issue-6683-${caption ? "cap" : "nocap"}-${toolbar}`);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const doc = join(dir, "a.pdf");
  writeFileSync(doc, makeBlankPdf(), "latin1");
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    `UseTabs = true\nShowCaption = ${caption}\nToolbar = ${toolbar}\n` +
      "RestoreSession = false\nNoHomeTab = true\nShowStartPage = false\n",
  );
  setCursorPos(0, 0);
  const { proc, client, frame } = await launchControlled(["-appdata", dir, doc]);
  const snap = async (): Promise<Snap> => ({
    layout: await (client as ControlClient).layout(),
    notifY: topNotifY(frame),
  });
  try {
    await client.waitForRenderIdle();
    sendCommand(frame, cmdId("CmdDebugShowNotif"));
    // the overlay toolbar is revealed on start; it hides once the cursor is away
    const before = await waitFor(
      `${name}: no notification, or the chrome never hid`,
      snap,
      (s) => s.notifY !== null && covered(s.layout) === null,
    );
    const canvas = before.layout.items.canvas.rect;
    const restY = before.notifY!;
    if (restY < canvas.y)
      throw new Error(`issue-6683: ${name}: notification above the canvas (${restY} < ${canvas.y})`);

    const pt = clientToScreen(frame, Math.floor(before.layout.items.frame.rect.dx / 2), caption ? canvas.y + 3 : 3);
    setCursorPos(pt.x, pt.y);
    const up = await waitFor(`${name}: chrome not revealed`, snap, (s) => covered(s.layout) !== null);
    // the notification relayout runs right after the reveal; give it a moment
    const moved = await waitFor(
      `${name}: notification still under the revealed chrome`,
      snap,
      (s) => covered(s.layout) !== null && s.notifY !== null && s.notifY >= covered(s.layout)!,
    );
    console.log(`issue-6683: ${name}: chrome bottom ${covered(up.layout)}, notification ${restY} -> ${moved.notifY}`);

    setCursorPos(0, 0);
    await waitFor(
      `${name}: notification did not return`,
      snap,
      (s) => covered(s.layout) === null && s.notifY === restY,
    );
  } finally {
    setCursorPos(0, 0);
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (IS_MAC || USE_NG) return; // ng draws notifications in the frame
  // the reveal polls the real cursor, so posted mouse messages can't stand in
  if (!canMoveCursor()) {
    console.log("issue-6683: the cursor can't be moved (no interactive desktop), skipping");
    return;
  }
  const overlayToolbar = (l: LayoutInfo) => (l.items.toolbar.visible ? bottom(l.items.toolbar) : null);
  const caption = (l: LayoutInfo) =>
    l.items.captionOverlay?.visible ? Math.max(bottom(l.items.captionOverlay), bottom(l.items.toolbar)) : null;
  const both = (l: LayoutInfo) =>
    l.items.captionOverlay?.visible && l.items.toolbar.visible
      ? Math.max(bottom(l.items.captionOverlay), bottom(l.items.toolbar))
      : null;
  await run(true, "overlay", overlayToolbar);
  await run(false, "show", caption);
  await run(false, "overlay", both);
}

if (import.meta.main) {
  await runStandalone(testit);
}
