// #6675: stepping through the Annotations list must not put the property row
// (color / note / delete) over the page text under the selected annotation.
// A click on the annotation in the page brings the row back. The list window
// also remembers where the user put it across sessions (AnnotationsWindowPos).
//
// Run: bun tests/issue-6675.ts [--no-build]

import { strict as assert } from "node:assert";
import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { assemblePdf, cmdId, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import {
  enumChildWindows,
  enumWindows,
  findTopWindow,
  getClassName,
  getClientRect,
  getWindowPid,
  getWindowRect,
  getWindowText,
  isWindowVisible,
  postMessage,
  sendMessage,
  setWindowPos,
  sleep,
  VK_RIGHT,
  WM_KEYDOWN,
} from "./winapi.ts";
import {
  clickAt,
  findCanvas,
  killAndWait,
  launchControlled,
  sendCommand,
  sendCommandSync,
  waitForExit,
} from "./win-automation.ts";

const FLOAT_CLASS = "SUMATRA_ANNOT_FILTER_WND";
const VK_DOWN = 0x28;
const WM_EXITSIZEMOVE = 0x0232;

type Rect = { x: number; y: number; dx: number; dy: number };

function makePdf(): string {
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R 5 0 R] >>",
    "<< /Type /Annot /Subtype /Square /P 3 0 R /Rect [72 600 192 700] /C [1 0 0] /BS << /W 2 >> /Contents (red) >>",
    "<< /Type /Annot /Subtype /Square /P 3 0 R /Rect [300 300 420 400] /C [0 0 1] /BS << /W 2 >> >>",
  ]);
}

async function markup(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestMarkupAnnots, []))[1] ?? "");
}

async function waitMarkup(client: ControlClient, what: string, pred: (raw: string) => boolean): Promise<string> {
  const deadline = Date.now() + 5_000 * SLOW_BUILD_FACTOR;
  let raw = "";
  for (;;) {
    raw = await markup(client);
    if (pred(raw)) {
      return raw;
    }
    if (Date.now() > deadline) {
      throw new Error(`issue-6675: ${what}\n${raw}`);
    }
    await sleep(50);
  }
}

function floatRect(raw: string): Rect | null {
  const m = /annotFilter floatVisible=1 floatRect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(raw);
  return m ? { x: +m[1]!, y: +m[2]!, dx: +m[3]!, dy: +m[4]! } : null;
}

function listHwnd(frame: number): number {
  const pid = getWindowPid(frame);
  if (!USE_NG) {
    return findTopWindow(pid, FLOAT_CLASS);
  }
  let found = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && getWindowText(hwnd) === "Annotations") {
      found = hwnd;
      return false;
    }
    return true;
  });
  return found;
}

// Down in the filter box moves the list caret; the page selection follows
// after a debounce, the same as a user stepping through the list.
async function listSelectNext(client: ControlClient, frame: number): Promise<void> {
  if (USE_NG) {
    await client.request(ControlCommand.TestAnnotFilter, ["key", VK_DOWN, 0]);
    return;
  }
  const floatWnd = listHwnd(frame);
  let edit = 0;
  enumChildWindows(floatWnd, (hwnd) => {
    if (getClassName(hwnd) === "Edit" && isWindowVisible(hwnd)) {
      edit = hwnd;
      return false;
    }
    return true;
  });
  if (!edit) {
    throw new Error("issue-6675: Annotations window has no filter edit");
  }
  const rc = getClientRect(edit);
  await clickAt(edit, Math.floor(rc.right / 2), Math.floor(rc.bottom / 2), 200);
  sendMessage(edit, WM_KEYDOWN, VK_DOWN, 0);
}

// the nth (0-based) square in the order the page lists them
function squareScreen(raw: string, n: number): Rect {
  const all = [...raw.matchAll(/type=Square[^\n]*screen=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/g)];
  const m = all[n];
  if (!m) {
    throw new Error(`issue-6675: no square ${n}\n${raw}`);
  }
  return { x: +m[1]!, y: +m[2]!, dx: +m[3]!, dy: +m[4]! };
}

// #6807: browsing the list must not turn a search result into an editable shape.
async function browseOutsideEditMode(pdf: string): Promise<void> {
  const { proc, client, frame } = await launchControlled(["-view", "single page", "-zoom", "fit page", pdf]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    sendCommandSync(frame, cmdId("CmdFindAnnotation"));
    const opened = await waitMarkup(client, "list did not open", (r) => floatRect(r) !== null && r.includes("nAll=2"));
    assert.match(opened, /editToolbar=0/);
    const filtered = await client.request(ControlCommand.TestAnnotFilter, ["set", "red"]);
    assert.match(String(filtered[1]), /floatVisible=1 .*nVisible=1 /);
    await listSelectNext(client, frame);
    const selected = await waitMarkup(client, "no list selection", (r) => /state selected=1 /.test(r));
    assert.match(selected, /editToolbar=0/);
    assert(floatRect(selected), "selecting a search result closed the list");
    sendCommandSync(frame, cmdId("CmdFindAnnotation"));
    const closed = await waitMarkup(client, "list did not close", (r) => !floatRect(r));
    assert.match(closed, /editToolbar=0/);
    postMessage(findCanvas(frame), WM_KEYDOWN, VK_RIGHT, 0);
    await sleep(250);
    assert.deepEqual(squareScreen(await markup(client), 0), squareScreen(closed, 0), "arrow moved a search result");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

async function popupHiddenWhenSelectedFromList(pdf: string): Promise<void> {
  const { proc, client, frame } = await launchControlled(["-view", "single page", "-zoom", "fit page", pdf]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    sendCommandSync(frame, cmdId("CmdToggleEditPDF"));
    await sleep(200);
    sendCommandSync(frame, cmdId("CmdFindAnnotation"));
    await waitMarkup(client, "Annotations window did not open", (r) => floatRect(r) !== null);

    await listSelectNext(client, frame);
    await waitMarkup(client, "Down in the list did not select an annotation", (r) => /state selected=1 /.test(r));
    // give a wrongly shown row time to appear
    await sleep(400 * SLOW_BUILD_FACTOR);
    let raw = await markup(client);
    if (!/annotEditToolbar visible=0/.test(raw)) {
      throw new Error(`issue-6675: property row shown for a list selection\n${raw}`);
    }

    await listSelectNext(client, frame);
    await sleep(400 * SLOW_BUILD_FACTOR);
    raw = await markup(client);
    if (!/state selected=1 /.test(raw) || !/annotEditToolbar visible=0/.test(raw)) {
      throw new Error(`issue-6675: property row shown after stepping to the next annotation\n${raw}`);
    }

    // a click on the selected annotation in the page shows the row again. Two
    // steps down the list (sorted top to bottom) selected the second square.
    // (Clicking a different one first only deselects, as it always has.)
    const s = squareScreen(raw, 1);
    await clickAt(findCanvas(frame), s.x + Math.floor(s.dx / 2), s.y + Math.floor(s.dy / 2));
    await waitMarkup(client, "click on the annotation did not show the property row", (r) =>
      /annotEditToolbar visible=1/.test(r),
    );
    sendCommandSync(frame, cmdId("CmdToggleEditPDF"));
    const off = await waitMarkup(client, "Edit PDF stayed on", (r) => r.includes("editToolbar=0"));
    assert(floatRect(off), "leaving Edit PDF closed the list");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

async function openListRect(client: ControlClient, frame: number): Promise<Rect> {
  sendCommandSync(frame, cmdId("CmdToggleEditPDF"));
  await sleep(200);
  sendCommandSync(frame, cmdId("CmdFindAnnotation"));
  const raw = await waitMarkup(client, "Annotations window did not open", (r) => floatRect(r) !== null);
  return floatRect(raw)!;
}

async function positionKeptAcrossSessions(pdf: string, appdata: string): Promise<void> {
  const args = ["-appdata", appdata, "-view", "single page", "-zoom", "fit page", pdf];
  let moved: Rect;
  {
    const { proc, client, frame } = await launchControlled(args, { saveSettings: true });
    try {
      await client.waitForRenderIdle();
      await client.setNotificationsEnabled(false);
      const first = await openListRect(client, frame);
      const hwnd = listHwnd(frame);
      if (!hwnd) {
        throw new Error("issue-6675: Annotations window not found");
      }
      // where a user might drag it: somewhere other than the default spot
      const fr = getWindowRect(frame);
      const x = fr.left + 40;
      const y = fr.top + 60;
      setWindowPos(hwnd, x, y, first.dx + 30, first.dy - 40);
      // what ends a user's drag / resize
      sendMessage(hwnd, WM_EXITSIZEMOVE, 0, 0);
      const wr = getWindowRect(hwnd);
      moved = { x: wr.left, y: wr.top, dx: wr.right - wr.left, dy: wr.bottom - wr.top };
      sendCommand(frame, cmdId("CmdExit"));
      if (!(await waitForExit(proc))) {
        throw new Error("issue-6675: SumatraPDF didn't exit after CmdExit");
      }
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
  const settings = readFileSync(join(appdata, "SumatraPDF-settings.txt"), "utf-8");
  if (!/AnnotationsWindowPos = /.test(settings)) {
    throw new Error("issue-6675: AnnotationsWindowPos not saved in the settings file");
  }

  const { proc, client, frame } = await launchControlled(args, { saveSettings: true });
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    const again = await openListRect(client, frame);
    if (Math.abs(again.x - moved.x) > 2 || Math.abs(again.y - moved.y) > 2 || Math.abs(again.dx - moved.dx) > 2) {
      throw new Error(
        `issue-6675: list position not restored: moved=${JSON.stringify(moved)} again=${JSON.stringify(again)}`,
      );
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath("issue-6675");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "two-squares.pdf");
  writeFileSync(pdf, makePdf(), "latin1");

  await browseOutsideEditMode(pdf);
  await popupHiddenWhenSelectedFromList(pdf);
  if (IS_MAC) {
    // moving a tool window by hwnd and WM_EXITSIZEMOVE are Windows-only here
    console.log("issue-6675: position check skipped on mac");
  } else {
    const appdata = join(dir, "appdata");
    mkdirSync(appdata, { recursive: true });
    await positionKeptAcrossSessions(pdf, appdata);
  }
  console.log("issue-6675: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
