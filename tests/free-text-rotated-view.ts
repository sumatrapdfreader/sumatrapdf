// Free text made in a rotated view is upright in that view (#5191): the box is
// placed at the click with its text running left to right on the screen, and
// more lines make it higher downward on the screen.

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { cmdId, makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import {
  enumChildWindows,
  getClassName,
  getClientRect,
  getControlText,
  packCoords,
  sendMessage,
  sendText,
  WM_CHAR,
  WM_COMMAND,
} from "./winapi.ts";
import { findCanvas, killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

type Rect = { x: number; y: number; dx: number; dy: number };

const NAME = "free-text-rotated-view";
const LINES = 14;

async function editState(client: ControlClient): Promise<{ active: boolean; rect: Rect; text: string }> {
  const raw = String((await client.request(ControlCommand.TestMarkupAnnots, []))[1] ?? "");
  const m = /freeTextEdit active=(\d) rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+) text=(.*)/.exec(raw);
  if (!m) {
    throw new Error(`${NAME}: no freeTextEdit line\n${raw}`);
  }
  return { active: m[1] === "1", rect: { x: +m[2]!, y: +m[3]!, dx: +m[4]!, dy: +m[5]! }, text: m[6]!.trim() };
}

async function waitForEdit(client: ControlClient, active: boolean) {
  return pollUntil(
    () => editState(client),
    (s) => s.active === active,
    { error: `${NAME}: in-place edit did not become ${active}` },
  );
}

// screen rect of the selected annotation
async function selectedRect(client: ControlClient): Promise<Rect> {
  const raw = String((await client.request(ControlCommand.TestAnnotEditorLayout, [0, 0]))[1] ?? "");
  const m = / annotRect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(raw);
  if (!m) {
    throw new Error(`${NAME}: no selected annotation: ${raw}`);
  }
  return { x: +m[1]!, y: +m[2]!, dx: +m[3]!, dy: +m[4]! };
}

function findBox(canvas: number, text: string): number {
  let found = 0;
  enumChildWindows(canvas, (hwnd) => {
    if (getClassName(hwnd) === "Edit" && getControlText(hwnd).startsWith(text)) {
      found = hwnd;
    }
    return !found;
  });
  return found;
}

function near(a: number, b: number): boolean {
  return Math.abs(a - b) <= 3;
}

async function testRotation(rotation: number): Promise<void> {
  const dir = tmpPath(`${NAME}-${rotation}`);
  rmSync(dir, { recursive: true, force: true });
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  const pdf = join(dir, "blank.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n",
  );

  const args = ["-appdata", appdata, "-view", "single page", "-zoom", "fit page", pdf];
  const { proc, client, frame } = await launchControlled(args);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    const canvas = findCanvas(frame);
    sendCommandSync(frame, cmdId("CmdToggleEditPDF"));
    for (let i = 0; i < rotation; i += 90) {
      sendCommandSync(frame, cmdId("CmdRotateRight"));
    }
    await client.waitForRenderIdle();

    const rc = getClientRect(canvas);
    const pt = { x: Math.floor(rc.right / 2), y: Math.floor(rc.bottom / 3) };
    sendMessage(frame, WM_COMMAND, cmdId("CmdCreateAnnotFreeText"), packCoords(pt.x, pt.y));
    const edit = await waitForEdit(client, true);
    const created = await selectedRect(client);
    // a box without a preview is 200 x 100
    if (!near(created.dx, created.dy * 2)) {
      throw new Error(`${NAME}: ${rotation}: the box is not upright: ${JSON.stringify(created)}`);
    }
    if (!near(created.x, edit.rect.x) || !near(created.y, edit.rect.y) || !near(created.dx, edit.rect.dx)) {
      throw new Error(`${NAME}: ${rotation}: box ${JSON.stringify(edit.rect)}, annotation ${JSON.stringify(created)}`);
    }

    const box = USE_NG ? frame : findBox(canvas, edit.text.slice(0, 10));
    if (!box) {
      throw new Error(`${NAME}: ${rotation}: edit control not found`);
    }
    const lines = Array.from({ length: LINES }, (_, i) => `line ${i + 1}`);
    sendText(box, lines.join("\r\n"));
    await pollUntil(
      () => editState(client),
      (s) => s.text === lines.join("|"),
    );
    sendMessage(box, WM_CHAR, 0x0a, 0);
    await waitForEdit(client, false);
    await client.waitForRenderIdle();

    const grown = await selectedRect(client);
    if (!near(grown.x, created.x) || !near(grown.y, created.y) || !near(grown.dx, created.dx)) {
      throw new Error(`${NAME}: ${rotation}: the box moved: ${JSON.stringify(created)}, ${JSON.stringify(grown)}`);
    }
    // 14 lines of 12 pt text, 1.2 apart
    const want = (created.dy * LINES * 12 * 1.2) / 100;
    if (Math.abs(grown.dy - want) > 4) {
      throw new Error(`${NAME}: ${rotation}: the box is ${grown.dy} high, want ${want}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  for (const rotation of [0, 90, 180, 270]) {
    await testRotation(rotation);
  }
  console.log(`${NAME}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
