// #6269: A link's mouse-down must keep the Home page About popup open.
// SetFocus on the WS_EX_NOACTIVATE popup used to close it before mouse-up.
//
// Run: bun tests/issue-6269.ts [--no-build]

import { dlopen, FFIType } from "bun:ffi";
import { ControlCommand, type ControlClient, type LayoutRect } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { runStandalone, USE_NG } from "./util.ts";
import {
  clientToScreen,
  ensureModifierKeysUp,
  enumWindows,
  getClassName,
  getForegroundWindow,
  getWindowPid,
  isWindowVisible,
  MK_LBUTTON,
  packCoords,
  sendMessage,
  setCursorPos,
  setForegroundWindow,
  sleep,
  windowFromPoint,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";
import { findCanvas, killAndWait, launchControlled } from "./win-automation.ts";

// Loaded only on Windows: this file is imported by the suite on every host.
const win32 = IS_WIN
  ? {
      user32: dlopen("user32.dll", {
        GetWindowThreadProcessId: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.u32 },
        AttachThreadInput: { args: [FFIType.u32, FFIType.u32, FFIType.bool], returns: FFIType.bool },
        BringWindowToTop: { args: [FFIType.ptr], returns: FFIType.bool },
      }).symbols,
      kernel32: dlopen("kernel32.dll", {
        GetCurrentThreadId: { args: [], returns: FFIType.u32 },
      }).symbols,
    }
  : null;

// SetForegroundWindow alone is ignored when another process is in front.
// The focus bug only shows while the frame is the foreground window.
function forceForeground(hwnd: number): void {
  if (!win32) {
    throw new Error("issue-6269: Win32 only");
  }
  if (getForegroundWindow() === hwnd) {
    return;
  }
  const fg = getForegroundWindow();
  const fgThread = win32.user32.GetWindowThreadProcessId(fg, null);
  const me = win32.kernel32.GetCurrentThreadId();
  win32.user32.AttachThreadInput(me, fgThread, true);
  setForegroundWindow(hwnd);
  win32.user32.BringWindowToTop(hwnd);
  win32.user32.AttachThreadInput(me, fgThread, false);
  if (getForegroundWindow() !== hwnd) {
    throw new Error("issue-6269: could not bring SumatraPDF to the foreground");
  }
}

const kCanvasClass = "SUMATRA_PDF_CANVAS";
const kAboutHoverClass = "SUMATRA_ABOUT_HOVER";
const kHoverAttempts = 5;
const kHoverAttemptMs = 2000;

function centerOf(r: LayoutRect): { x: number; y: number } {
  return { x: r.x + Math.floor(r.dx / 2), y: r.y + Math.floor(r.dy / 2) };
}

// Client rect of a named virtual control. The hover and the click still use the real cursor.
async function waitNamed(client: ControlClient, className: string, name: string): Promise<LayoutRect> {
  const deadline = Date.now() + 3000;
  for (;;) {
    const rows = await client.virtTree(className);
    const hit = rows.find((r) => r.name === name && r.rect.dx > 0 && r.rect.dy > 0);
    if (hit) {
      return hit.rect;
    }
    if (Date.now() > deadline) {
      throw new Error(`issue-6269: no ${name} in ${className}`);
    }
    await sleep(40);
  }
}

function findHover(pid: number): number {
  let found = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && getClassName(hwnd) === "SUMATRA_ABOUT_HOVER" && isWindowVisible(hwnd)) {
      found = hwnd;
      return false;
    }
    return true;
  });
  return found;
}

function postMove(hwnd: number, x: number, y: number): void {
  const screen = clientToScreen(hwnd, x, y);
  setCursorPos(screen.x, screen.y);
  sendMessage(hwnd, WM_MOUSEMOVE, 0, packCoords(x, y));
}

// one enter, then keep the real cursor on the title until the hover timer fires.
// a move on every poll restarts that timer, so the popup never opens. Only an
// enter arms it, and the frame losing activation kills it: re-enter.
async function showByHover(
  client: ControlClient,
  frame: number,
  canvas: number,
  pid: number,
): Promise<{ hover: number; from: { x: number; y: number } }> {
  for (let attempt = 0; attempt < kHoverAttempts; attempt++) {
    forceForeground(frame);
    const logo = centerOf(await waitNamed(client, kCanvasClass, "homeLogo"));
    const screen = clientToScreen(canvas, logo.x, logo.y);
    postMove(canvas, 0, 0);
    postMove(canvas, logo.x, logo.y);
    const deadline = Date.now() + kHoverAttemptMs;
    while (Date.now() < deadline) {
      setCursorPos(screen.x, screen.y);
      const hover = findHover(pid);
      if (hover) {
        return { hover, from: screen };
      }
      await sleep(40);
    }
  }
  throw new Error("issue-6269: About popup did not appear on hover");
}

function screenAt(hwnd: number, x: number, y: number): { x: number; y: number } {
  const origin = clientToScreen(hwnd, 0, 0);
  return { x: origin.x + x, y: origin.y + y };
}

// step the pointer from the title onto the link. A jump plus an immediate move
// closes the popup; a real move does not.
async function walkTo(hover: number, from: { x: number; y: number }, to: { x: number; y: number }): Promise<void> {
  const steps = 8;
  for (let i = 1; i <= steps; i++) {
    const x = Math.round(from.x + ((to.x - from.x) * i) / steps);
    const y = Math.round(from.y + ((to.y - from.y) * i) / steps);
    setCursorPos(x, y);
    await sleep(15);
    const hwnd = windowFromPoint(x, y);
    if (!hwnd) {
      throw new Error("issue-6269: no window under the pointer on the way to the link");
    }
    const origin = clientToScreen(hwnd, 0, 0);
    sendMessage(hwnd, WM_MOUSEMOVE, 0, packCoords(x - origin.x, y - origin.y));
    if (!isWindowVisible(hover)) {
      throw new Error("issue-6269: About popup closed while moving onto the link");
    }
  }
}

// mouse-down, a gap, then mouse-up. The popup used to close inside the down,
// so the up never reached the button.
async function clickReportLink(
  client: ControlClient,
  hover: number,
  from: { x: number; y: number },
  name: string,
  title: string,
): Promise<void> {
  const { x, y } = centerOf(await waitNamed(client, kAboutHoverClass, name));
  await walkTo(hover, from, screenAt(hover, x, y));
  const lp = packCoords(x, y);
  sendMessage(hover, WM_LBUTTONDOWN, MK_LBUTTON, lp);
  if (!isWindowVisible(hover)) {
    throw new Error(`issue-6269: About popup closed on ${title} mouse-down`);
  }
  await sleep(120);
  if (!isWindowVisible(hover)) {
    throw new Error(`issue-6269: About popup closed between ${title} mouse-down and mouse-up`);
  }
  sendMessage(hover, WM_LBUTTONUP, 0, lp);
  const deadline = Date.now() + 3000;
  for (;;) {
    const [, state] = await client.request(ControlCommand.TestIssueReport, ["state"]);
    if (typeof state === "string" && state.startsWith(title + "\n")) {
      await client.request(ControlCommand.TestIssueReport, ["close"]);
      return;
    }
    if (Date.now() > deadline) {
      throw new Error(`issue-6269: ${title} did not open its dialog`);
    }
    await sleep(40);
  }
}

export async function testit(): Promise<void> {
  // ng draws About as a gpui hover card. There is no WS_EX_NOACTIVATE popup
  // whose SetFocus closes it on mouse-down.
  if (!IS_WIN || USE_NG) {
    console.log("SKIP issue-6269: About hover is a Win32 no-activate popup");
    return;
  }
  const { proc, client, frame } = await launchControlled([]);
  try {
    const canvas = findCanvas(frame);
    const { hover, from } = await showByHover(client, frame, canvas, proc.pid!);
    await clickReportLink(client, hover, from, "aboutReportBug", "Report Bug");

    // Click the title to put the frame in front before trying the other link.
    const logo = centerOf(await waitNamed(client, kCanvasClass, "homeLogo"));
    postMove(canvas, logo.x, logo.y);
    const lp = packCoords(logo.x, logo.y);
    sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, lp);
    sendMessage(canvas, WM_LBUTTONUP, 0, lp);
    forceForeground(frame);
    const again = await showByHover(client, frame, canvas, proc.pid!);
    await clickReportLink(client, again.hover, again.from, "aboutRequestFeature", "Request Feature");
  } finally {
    await ensureModifierKeysUp();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
