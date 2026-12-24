// The Ink Eraser tool: dragging it removes the ink strokes it crosses, even
// ones a fast drag jumps over between two mouse moves, and the whole drag is
// one undo step. The tool stays on until Esc.

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { cmdId, pollUntil, runStandalone, tmpPath, SLOW_BUILD_FACTOR, USE_NG, makeBlankPdf } from "./util.ts";
import {
  clientToScreen,
  getClientRect,
  MK_LBUTTON,
  packCoords,
  sendMessage,
  setCursorPos,
  sleep,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";
import { findCanvas, killAndWait, launchControlled, ngInput } from "./win-automation.ts";

type Point = { x: number; y: number };

type State = {
  inkActive: boolean;
  eraserActive: boolean;
  notification: boolean;
  cursor: boolean;
  erasing: boolean;
  command: number;
  message: string;
  annotations: number;
  canUndo: boolean;
  raw: string;
};

const kEraserMessage = "Drag over ink strokes to erase them. **Esc** to finish.";

async function state(client: ControlClient, args: (string | number)[] = []): Promise<State> {
  const res = await client.request(ControlCommand.TestMarkupAnnots, args);
  const raw = String(res[1] ?? "");
  const ink = /inkPlacement active=(\d+)/.exec(raw);
  const eraser =
    /eraserPlacement active=(\d+) notification=(\d+) cursor=(\d+) erasing=(\d+) cmd=(\d+) message=(.*)/.exec(raw);
  const count = /annotations=(\d+)/.exec(raw);
  const undo = /undo canUndo=(\d+)/.exec(raw);
  if (res[0] !== 0 || !ink || !eraser || !count || !undo) {
    throw new Error(`ink-eraser: could not read state\n${raw}`);
  }
  return {
    inkActive: ink[1] === "1",
    eraserActive: eraser[1] === "1",
    notification: eraser[2] === "1",
    cursor: eraser[3] === "1",
    erasing: eraser[4] === "1",
    command: +eraser[5]!,
    message: eraser[6]!,
    annotations: +count[1]!,
    canUndo: undo[1] === "1",
    raw,
  };
}

async function waitFor(client: ControlClient, pred: (s: State) => boolean, what: string): Promise<State> {
  const deadline = Date.now() + 5_000 * SLOW_BUILD_FACTOR;
  let s = await state(client);
  while (!pred(s)) {
    if (Date.now() > deadline) {
      throw new Error(`ink-eraser: ${what}\n${s.raw}`);
    }
    await sleep(40);
    s = await state(client);
  }
  return s;
}

function ngMouse(client: ControlClient, kind: string, point: Point, button: number): Promise<void> {
  return ngInput(client, [kind, point.x, point.y, button, 0]);
}

async function mouseDown(client: ControlClient, canvas: number, pt: Point): Promise<void> {
  if (USE_NG) {
    await ngMouse(client, "move", pt, 0);
    await ngMouse(client, "down", pt, 0);
    return;
  }
  const screen = clientToScreen(canvas, pt.x, pt.y);
  setCursorPos(screen.x, screen.y);
  sendMessage(canvas, WM_MOUSEMOVE, 0, packCoords(pt.x, pt.y));
  sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(pt.x, pt.y));
  // let SetCapture's move of the real cursor settle
  await sleep(50);
}

async function mouseDrag(client: ControlClient, canvas: number, pt: Point): Promise<void> {
  if (USE_NG) {
    await ngMouse(client, "move", pt, 1);
    return;
  }
  sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, packCoords(pt.x, pt.y));
}

async function mouseUp(client: ControlClient, canvas: number, pt: Point): Promise<void> {
  if (USE_NG) {
    await ngMouse(client, "up", pt, 0);
  } else {
    sendMessage(canvas, WM_LBUTTONUP, 0, packCoords(pt.x, pt.y));
  }
  await sleep(100);
}

async function hover(client: ControlClient, canvas: number, pt: Point): Promise<void> {
  if (USE_NG) {
    await ngMouse(client, "move", pt, 0);
    return;
  }
  const screen = clientToScreen(canvas, pt.x, pt.y);
  setCursorPos(screen.x, screen.y);
  sendMessage(canvas, WM_MOUSEMOVE, 0, packCoords(pt.x, pt.y));
}

export async function drawStroke(client: ControlClient, canvas: number, points: Point[]): Promise<void> {
  await mouseDown(client, canvas, points[0]!);
  for (let i = 1; i < points.length; i++) {
    await mouseDrag(client, canvas, points[i]!);
  }
  await mouseUp(client, canvas, points[points.length - 1]!);
}

export async function invoke(client: ControlClient, name: string): Promise<void> {
  const res = await client.request(ControlCommand.TestInvokeCommand, [name]);
  if (res[0] !== 0) {
    throw new Error(`ink-eraser: ${name} failed: ${String(res[1] ?? "")}`);
  }
}

// A vertical stroke through y, at x
export function verticalStroke(x: number, y: number): Point[] {
  return [
    { x, y: y - 40 },
    { x, y: y - 10 },
    { x, y: y + 10 },
    { x, y: y + 40 },
  ];
}

export async function testit(): Promise<void> {
  const dir = tmpPath("ink-eraser");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "blank.pdf");
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\nAnnotations [\n  InkGroupDelay = 0\n]\n",
  );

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
    const canvas = findCanvas(frame);
    const rect = getClientRect(canvas);
    const c = { x: Math.floor(rect.right / 2), y: Math.floor(rect.bottom / 2) };

    await invoke(client, "CmdToggleEditPDF");
    // the button sits in the annotation row next to Ink
    const eraserId = cmdId("CmdInkEraser");
    await pollUntil(
      async () => String((await client.request(ControlCommand.TestToolbarButtons, []))[1] ?? ""),
      (dump) => new RegExp(`annotation-idx=\\d+ cmd=${eraserId} hidden=0 enabled=1 rect=\\d+`).test(dump),
      { error: "ink-eraser: the Ink Eraser toolbar button is missing" },
    );

    await client.setNotificationsEnabled(false);
    await invoke(client, "CmdCreateAnnotInk");
    await waitFor(client, (s) => s.inkActive, "the ink tool did not start");
    // three strokes 60 px apart and one well below them
    const xs = [c.x - 60, c.x, c.x + 60];
    for (const x of xs) {
      await drawStroke(client, canvas, verticalStroke(x, c.y));
    }
    const far = { x: c.x, y: c.y + 150 };
    await drawStroke(client, canvas, [
      { x: far.x - 40, y: far.y },
      { x: far.x + 40, y: far.y },
    ]);
    let s = await waitFor(client, (s) => s.annotations === 4, "four ink strokes were not committed");
    await state(client, ["cancel-ink", 0, 0]);
    await waitFor(client, (s) => !s.inkActive, "the ink tool did not end");

    await client.setNotificationsEnabled(true);
    await invoke(client, "CmdInkEraser");
    s = await waitFor(client, (s) => s.eraserActive, "the eraser did not start");
    if (!s.notification || s.message !== kEraserMessage || s.command !== eraserId || s.erasing) {
      throw new Error(`ink-eraser: the eraser started in a wrong state\n${s.raw}`);
    }
    // the cursor is set on mouse moves; a toolbar or notification query can take it
    s = await pollUntil(
      async () => {
        await hover(client, canvas, { x: c.x, y: c.y - 100 });
        return state(client);
      },
      (s) => s.cursor,
      { error: "ink-eraser: no eraser cursor over the page" },
    );
    await client.setNotificationsEnabled(false);

    // a press off any stroke erases nothing
    const start = { x: c.x - 120, y: c.y };
    await mouseDown(client, canvas, start);
    s = await state(client);
    if (!s.erasing || s.annotations !== 4) {
      throw new Error(`ink-eraser: a press did not start an erase drag\n${s.raw}`);
    }
    // one jump of 240 px crosses all three strokes: none may be skipped
    const end = { x: c.x + 120, y: c.y };
    await mouseDrag(client, canvas, end);
    await mouseUp(client, canvas, end);
    s = await waitFor(client, (s) => s.annotations === 1, "the drag did not erase the three strokes it crossed");
    if (!s.eraserActive || s.erasing || !s.canUndo) {
      throw new Error(`ink-eraser: the eraser did not stay on after the drag\n${s.raw}`);
    }

    // the whole drag is one undo step
    await invoke(client, "CmdUndo");
    s = await waitFor(client, (s) => s.annotations === 4, "one undo did not bring back all three strokes");
    // undo and redo leave the tool on, so the next drag erases again
    if (!s.eraserActive || s.erasing) {
      throw new Error(`ink-eraser: undo ended the eraser\n${s.raw}`);
    }
    await invoke(client, "CmdRedo");
    s = await waitFor(client, (s) => s.annotations === 1, "redo did not erase the three strokes again");
    if (!s.eraserActive) {
      throw new Error(`ink-eraser: redo ended the eraser\n${s.raw}`);
    }
    await invoke(client, "CmdUndo");
    await waitFor(client, (s) => s.annotations === 4, "the second undo did not bring back all three strokes");
    await mouseDown(client, canvas, start);
    await mouseDrag(client, canvas, end);
    await mouseUp(client, canvas, end);
    s = await waitFor(client, (s) => s.annotations === 1, "a drag after undo did not erase");
    await invoke(client, "CmdUndo");
    s = await waitFor(client, (s) => s.annotations === 4, "undo after the second drag did not bring back the strokes");

    await state(client, ["cancel-ink", 0, 0]);
    s = await waitFor(client, (s) => !s.eraserActive, "Esc did not end the eraser");
    if (s.annotations !== 4 || s.notification) {
      throw new Error(`ink-eraser: ending the eraser changed the document\n${s.raw}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }

  console.log("ink-eraser: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
