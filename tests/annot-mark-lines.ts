// The selection marker of a highlight (underline, ...) hugs its text lines,
// the outline of their union, instead of boxing its bounding rect. Three lines
// from the middle of one to the middle of another make a staircase of 8 sides.
//
// Run: bun tests/annot-mark-lines.ts [--no-build] [-ng]

import { copyFileSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { cmdId, pollUntil, ROOT, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { postChar, postMessage, sleep, VK_DOWN, VK_RIGHT, WM_KEYDOWN, WM_KEYUP } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const kWaitMs = 5_000 * SLOW_BUILD_FACTOR;

function fail(msg: string): never {
  throw new Error(`annot-mark-lines: ${msg}`);
}

async function invoke(client: ControlClient, cmd: string): Promise<void> {
  const res = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
  if (res[0] !== 0) {
    fail(`${cmd}: ${String(res[1] ?? "")}`);
  }
}

async function editState(client: ControlClient, action = "state", text = ""): Promise<string> {
  return String((await client.request(ControlCommand.TestCommentEdit, [action, text]))[1] ?? "");
}

async function waitEditState(client: ControlClient, re: RegExp, why: string): Promise<string> {
  return pollUntil(
    () => editState(client),
    (s) => re.test(s),
    { timeoutMs: kWaitMs, error: (s) => `annot-mark-lines: ${why}: ${s}` },
  );
}

function pressKey(frame: number, vk: number, n: number): void {
  for (let i = 0; i < n; i++) {
    postMessage(frame, WM_KEYDOWN, vk, 0);
    postMessage(frame, WM_KEYUP, vk, 0);
  }
}

async function selectLinesWithKeyboard(client: ControlClient, frame: number): Promise<void> {
  const deadline = Date.now() + 4_000 * SLOW_BUILD_FACTOR;
  const waitFor = async (re: RegExp) => {
    let dump = "";
    while (Date.now() < deadline) {
      dump = String((await client.request(ControlCommand.TestSelectTextKeyboard, []))[1] ?? "");
      if (re.test(dump)) {
        return;
      }
      await sleep(25);
    }
    fail(`keyboard selection did not reach ${re}\n${dump}`);
  };
  const cur = String((await client.request(ControlCommand.TestSelectTextKeyboard, []))[1] ?? "");
  if (/active=1/.test(cur)) {
    sendCommandSync(frame, cmdId("CmdSelectTextViaKeyboard"));
  }
  sendCommandSync(frame, cmdId("CmdSelectTextViaKeyboard"));
  await waitFor(/active=1/);
  // into the first paragraph under DESCRIPTION, a few characters in
  pressKey(frame, VK_DOWN, 6);
  pressKey(frame, VK_RIGHT, 5);
  await sleep(100);
  await postChar(frame, "v");
  await waitFor(/visual=1/);
  // to the same spot two lines down: a part line, a whole one, a part line
  pressKey(frame, VK_DOWN, 2);
  await sleep(200);
  // leave caret mode so the keys and the caret don't get in the way
  sendCommandSync(frame, cmdId("CmdSelectTextViaKeyboard"));
}

type Rect = { x: number; y: number; dx: number; dy: number };

function parseRects(s: string, key: string): Rect[] {
  return [...s.matchAll(new RegExp(`^${key}=(-?\\d+),(-?\\d+),(-?\\d+),(-?\\d+)$`, "gm"))].map((m) => ({
    x: +m[1]!,
    y: +m[2]!,
    dx: +m[3]!,
    dy: +m[4]!,
  }));
}

export async function testit(): Promise<void> {
  const dir = tmpPath("annot-mark-lines");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    ["UiLanguage = en", "RestoreSession = false", "ShowStartPage = false", "CheckForUpdates = false", ""].join("\n"),
  );
  const pdf = join(dir, "zlib.pdf");
  copyFileSync(join(ROOT, "ext", "a-zlib", "zlib.3.pdf"), pdf);

  const { proc, client, frame } = await launchControlled([
    "-appdata",
    appdata,
    "-view",
    "single page",
    "-zoom",
    "fit page",
    pdf,
  ]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);

    // in Edit PDF the commented highlight stays selected
    await invoke(client, "CmdToggleEditPDF");
    await waitEditState(client, /editPdf=1/, "Edit PDF did not turn on");
    await selectLinesWithKeyboard(client, frame);
    await invoke(client, "CmdAddComment");
    await waitEditState(client, /editing=1 editPdf=1 leave=0/, "the comment editor did not open");
    await editState(client, "accept", "two lines");
    await waitEditState(client, /editing=0 editPdf=1 leave=0 selected=1/, "the highlight is not selected");

    const raw = await pollUntil(
      async () => String((await client.request(ControlCommand.TestAnnotMark, ["selected"]))[1] ?? ""),
      (s) => /rects=\d+ outline=\d/.test(s),
      { timeoutMs: kWaitMs, error: (s) => `annot-mark-lines: no marker: ${s}` },
    );
    const m = /rects=(\d+) outline=(\d) segs=(\d+)/.exec(raw)!;
    const nRects = +m[1]!;
    const outline = m[2] === "1";
    const nSegs = +m[3]!;
    if (nRects < 2 || !outline) {
      fail(`a two-line highlight's marker is not an outline of its lines\n${raw}`);
    }
    // the lines close up into one staircase: the part line's top, the whole
    // line's left and right, the last part line's bottom, and the steps
    if (nRects !== 3 || nSegs !== 8) {
      fail(`the outline is not one 8-sided shape around 3 lines\n${raw}`);
    }
    // the outline stays on the lines: inside their bounds
    const rects = parseRects(raw, "rect");
    const segs = parseRects(raw, "seg");
    const x0 = Math.min(...rects.map((r) => r.x));
    const y0 = Math.min(...rects.map((r) => r.y));
    const x1 = Math.max(...rects.map((r) => r.x + r.dx));
    const y1 = Math.max(...rects.map((r) => r.y + r.dy));
    for (const sg of segs) {
      if (sg.x < x0 || sg.y < y0 || sg.x + sg.dx > x1 || sg.y + sg.dy > y1 || (sg.dx !== 0 && sg.dy !== 0)) {
        fail(`segment ${JSON.stringify(sg)} is off the lines\n${raw}`);
      }
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("annot-mark-lines: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
