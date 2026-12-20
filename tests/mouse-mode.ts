// MouseMode (issue #6697): what a left drag and a double-click over text do in
// each mode. default and select select text, hand pans, zoom zooms to the
// dragged rectangle. A double-click selects a word in default and select only;
// in zoom it is two clicks, each zooming in a step.
//
// Run: bun tests/mouse-mode.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { assemblePdf, cmdId, EXE, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { ensureModifierKeysUp, findCanvas, sendCommandSync, waitForFrame } from "./win-automation.ts";
import {
  clientToScreen,
  getClientRect,
  getCurrentCursor,
  getCursorPos,
  hasInteractiveDesktop,
  MK_LBUTTON,
  packCoords,
  raiseProcessWindows,
  sendMessage,
  setCursorPos,
  sleep,
  WM_LBUTTONDBLCLK,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";

const WINDOW_POS = ["-window-pos", "900x700@40x40"];
const kDragDy = 200;
const kDragDx = 150;
const SETTINGS_HEAD = `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
RememberOpenedFiles = false
RememberStatePerDocument = false
ShowToc = false
ShowFavorites = false
DefaultDisplayMode = continuous
DefaultZoom = fit width
`;

// three pages covered in lines of text, so the canvas center is over text
function makePdf(): string {
  const words = "Lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor";
  let content = "BT /F1 28 Tf 28 TL 80 770 Td\n";
  for (let i = 0; i < 28; i++) {
    content += `(${words}) Tj T*\n`;
  }
  content += "ET";
  const page = (contentsRef: number) =>
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> /Contents ${contentsRef} 0 R >>`;
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [5 0 R 6 0 R 7 0 R] /Count 3 >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
    page(4),
    page(4),
    page(4),
  ]);
}

async function scrollY(client: ControlClient): Promise<number> {
  const deadline = Date.now() + 20_000;
  for (;;) {
    const res = await client.request(ControlCommand.TestScrollState, []);
    const raw = String(res[1] ?? "");
    const m = /^OK page=(\d+) x=[-\d.e]+ y=([-\d.e]+)/.exec(raw);
    if (res[0] === 0 && m) {
      // page units across pages: a page is 792 tall
      return (+m[1]! - 1) * 792 + +m[2]!;
    }
    if (res[0] !== 2 || Date.now() > deadline) {
      throw new Error(`mouse-mode: TestScrollState failed: ${raw}`);
    }
    await sleep(100);
  }
}

async function selectedText(client: ControlClient): Promise<string> {
  const raw = String((await client.request(ControlCommand.TestSelectionVars, ["${selection}"]))[1] ?? "");
  return /^expanded=(.*)$/m.exec(raw)?.[1] ?? "";
}

async function canvasCenter(pid: number): Promise<{ canvas: number; x: number; y: number }> {
  const frame = await waitForFrame(pid);
  const canvas = frame ? findCanvas(frame) : 0;
  if (!canvas) {
    throw new Error("mouse-mode: no canvas");
  }
  await ensureModifierKeysUp();
  const rc = getClientRect(canvas);
  return { canvas, x: Math.floor((rc.right - rc.left) / 2), y: Math.floor((rc.bottom - rc.top) / 2) };
}

// #6732: compare handles within one process, since custom cursors belong to the app.
async function checkPanCursor(pid: number, mode: string): Promise<void> {
  const { canvas, x, y } = await canvasCenter(pid);
  raiseProcessWindows(pid);
  const old = getCursorPos();
  async function hover(px: number) {
    const pos = clientToScreen(canvas, px, y);
    setCursorPos(pos.x, pos.y);
    sendMessage(canvas, WM_MOUSEMOVE, 0, packCoords(px, y));
    await sleep(200 * SLOW_BUILD_FACTOR);
    return getCurrentCursor();
  }
  try {
    const text = await hover(x);
    const margin = Math.floor(x / 8);
    const open = await hover(margin);
    const pt = packCoords(margin, y);
    sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, pt);
    await sleep(150 * SLOW_BUILD_FACTOR);
    const closed = getCurrentCursor();
    sendMessage(canvas, WM_LBUTTONUP, 0, pt);
    await sleep(150 * SLOW_BUILD_FACTOR);
    const released = getCurrentCursor();
    const frame = await waitForFrame(pid);
    sendCommandSync(frame, cmdId("CmdZoomFitPageAndSinglePage"));
    await sleep(200 * SLOW_BUILD_FACTOR);
    const fitted = await hover(x);
    sendCommandSync(frame, cmdId("CmdZoomFitWidthAndContinuous"));
    await sleep(200 * SLOW_BUILD_FACTOR);
    if (fitted === open) {
      throw new Error(mode + ": open hand on a page that fits");
    }
    if (!open || !closed || open === closed || released !== open || (mode === "hand") !== (text === open)) {
      throw new Error(`${mode}: text=${text} hover=${open} pressed=${closed} released=${released}`);
    }
  } finally {
    setCursorPos(old.x, old.y);
  }
}

// left drag from the canvas center up by kDragDy and left by kDragDx pixels
async function dragUp(pid: number): Promise<void> {
  const { canvas, x, y } = await canvasCenter(pid);
  sendMessage(canvas, WM_MOUSEMOVE, 0, packCoords(x, y));
  await sleep(1000);
  sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(x, y));
  for (let i = 1; i <= 10; i++) {
    sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, packCoords(x - (i * kDragDx) / 10, y - (i * kDragDy) / 10));
  }
  sendMessage(canvas, WM_LBUTTONUP, 0, packCoords(x - kDragDx, y - kDragDy));
}

async function doubleClick(pid: number): Promise<void> {
  const { canvas, x, y } = await canvasCenter(pid);
  sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(x, y));
  sendMessage(canvas, WM_LBUTTONUP, 0, packCoords(x, y));
  sendMessage(canvas, WM_LBUTTONDBLCLK, MK_LBUTTON, packCoords(x, y));
  sendMessage(canvas, WM_LBUTTONUP, 0, packCoords(x, y));
}

interface Result {
  moved: number;
  dragSelection: string;
  dblClickSelection: string;
  // zoom before the drag, after it and after the double-click
  zooms: number[];
}

async function zoom(client: ControlClient): Promise<number> {
  const info = await client.waitForRenderIdle();
  const m = /zoomR=([\d.]+)/.exec(info);
  if (!m) {
    throw new Error(`mouse-mode: no zoom in '${info}'`);
  }
  return +m[1]!;
}

async function runMode(mode: string, pdf: string): Promise<Result> {
  const dir = tmpPath(`mouse-mode-${mode}`);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), `${SETTINGS_HEAD}MouseMode = ${mode}\n`);
  const res: Result = { moved: 0, dragSelection: "", dblClickSelection: "", zooms: [] };
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      await client.setNotificationsEnabled(false);
      res.zooms.push(await zoom(client));
      if ((mode === "default" || mode === "hand") && process.platform === "win32" && hasInteractiveDesktop()) {
        await checkPanCursor(proc.pid!, mode);
      }
      const before = await scrollY(client);
      await dragUp(proc.pid!);
      await sleep(300 * SLOW_BUILD_FACTOR);
      res.zooms.push(await zoom(client));
      res.moved = (await scrollY(client)) - before;
      res.dragSelection = await selectedText(client);
      // a click clears what the drag left, then the double-click
      await doubleClick(proc.pid!);
      await sleep(300 * SLOW_BUILD_FACTOR);
      res.dblClickSelection = await selectedText(client);
      res.zooms.push(await zoom(client));
    },
    [...WINDOW_POS, "-appdata", dir, pdf],
  );
  return res;
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("mouse-mode.pdf");
  writeFileSync(pdf, makePdf(), "latin1");

  const fails: string[] = [];
  for (const mode of ["default", "select", "hand", "zoom"]) {
    const r = await runMode(mode, pdf);
    console.log(
      `mouse-mode: ${mode}: moved ${r.moved.toFixed(1)}, drag selected ${r.dragSelection.length} chars, ` +
        `double-click selected '${r.dblClickSelection.slice(0, 40)}', zoom ${r.zooms.join(" -> ")}`,
    );
    const [z0, z1, z2] = r.zooms as [number, number, number];
    if (mode === "zoom") {
      // a 150 x 200 rectangle in a 900 x 700 window: about 3x
      if (z1 < z0 * 2) {
        fails.push(`zoom: a drag should zoom to the rectangle, zoom went ${z0} -> ${z1}`);
      }
      if (z2 <= z1) {
        fails.push(`zoom: clicks should zoom in, zoom went ${z1} -> ${z2}`);
      }
    } else if (z0 !== z1 || z1 !== z2) {
      fails.push(`${mode}: zoom changed ${r.zooms.join(" -> ")}`);
    }
    // zooming scrolls too: only the other modes say anything about panning
    const pans = mode === "hand";
    if (mode !== "zoom" && pans !== r.moved > 0) {
      fails.push(`${mode}: a drag over text ${pans ? "should pan" : "panned"} (moved ${r.moved})`);
    }
    const selects = mode === "default" || mode === "select";
    if (selects !== r.dragSelection.length > 0) {
      fails.push(`${mode}: a drag over text ${selects ? "should select" : "selected"} '${r.dragSelection}'`);
    }
    if (selects !== r.dblClickSelection.length > 0) {
      fails.push(`${mode}: a double-click ${selects ? "should select a word" : "selected"} '${r.dblClickSelection}'`);
    }
  }
  if (fails.length > 0) {
    throw new Error(`mouse-mode:\n  ${fails.join("\n  ")}`);
  }
  console.log("mouse-mode: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
