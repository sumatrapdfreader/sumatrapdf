// #6687: the tooltip of a link in the document stayed on top of other apps
// after Alt+Tab. It's a topmost track-mode tip that only the canvas's
// WM_SETCURSOR hid. Switching apps (WM_ACTIVATEAPP(FALSE)) and the pointer
// leaving the canvas (WM_MOUSELEAVE) must hide it too.
//
// Run: bun tests/issue-6687.ts [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { assemblePdf, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { CANVAS_CLASS, findChildByClass, killAndWait, launchControlled } from "./win-automation.ts";
import {
  clientToScreen,
  enumWindows,
  getClassName,
  getClientRect,
  getCursorPos,
  getWindowPid,
  getWindowRect,
  packCoords,
  sendMessage,
  setProcessDpiAware,
  setWindowPos,
  WM_MOUSEMOVE,
} from "./winapi.ts";

const WM_SETCURSOR = 0x20;
const WM_ACTIVATEAPP = 0x1c;
const WM_MOUSELEAVE = 0x2a3;
const TTM_GETTOOLCOUNT = 0x040d;

// one page that is all link, so the middle of the canvas is on it
function makePdf(): string {
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Annots [4 0 R] >>",
    "<< /Type /Annot /Subtype /Link /Border [0 0 0] /Rect [0 0 400 400] /A << /S /URI /URI (https://example.com/) >> >>",
  ]);
}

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
    console.log("SKIP issue-6687: ng draws its tooltips with gpui");
    return;
  }
  setProcessDpiAware();
  const dir = tmpPath("issue-6687");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), "UiLanguage = en\nDefaultZoom = fit page\n");
  const pdf = join(dir, "link.pdf");
  writeFileSync(pdf, makePdf(), "latin1");

  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-window-pos", "900x700@60x60", pdf]);
  try {
    await client.waitForRenderIdle();
    const canvas = findChildByClass(frame, CANVAS_CLASS);
    if (!canvas) {
      throw new Error("issue-6687: canvas window missing");
    }
    // the tip is shown for the link under GetCursorPos(): move the window so
    // the middle of the canvas is under the pointer (no interactive desktop)
    const cr = getClientRect(canvas);
    const cx = Math.floor((cr.right - cr.left) / 2);
    const cy = Math.floor((cr.bottom - cr.top) / 2);
    const pt = getCursorPos();
    const at = clientToScreen(canvas, cx, cy);
    const box = getWindowRect(frame);
    setWindowPos(frame, box.left + pt.x - at.x, box.top + pt.y - at.y, box.right - box.left, box.bottom - box.top);
    const now = clientToScreen(canvas, cx, cy);
    if (Math.abs(now.x - pt.x) > 2 || Math.abs(now.y - pt.y) > 2) {
      throw new Error(`issue-6687: canvas middle at ${now.x},${now.y}, not under the pointer ${pt.x},${pt.y}`);
    }

    const before = toolCount(proc.pid!);
    const hover = (what: string) => {
      sendMessage(canvas, WM_SETCURSOR, canvas, packCoords(1, WM_MOUSEMOVE));
      const n = toolCount(proc.pid!);
      if (n !== before + 1) {
        throw new Error(`issue-6687: hovering the link ${what} gave ${n - before} tips, want 1`);
      }
    };
    const expectHidden = (what: string) => {
      const n = toolCount(proc.pid!);
      if (n !== before) {
        throw new Error(`issue-6687: link tip still up after ${what} (${n - before} tools)`);
      }
    };

    hover("before switching apps");
    // Alt+Tab: Windows sends WM_ACTIVATEAPP(FALSE), no WM_MOUSELEAVE
    sendMessage(frame, WM_ACTIVATEAPP, 0, 0);
    expectHidden("switching apps");

    hover("before the pointer left");
    sendMessage(canvas, WM_MOUSELEAVE, 0, 0);
    expectHidden("the pointer left the canvas");
  } finally {
    await killAndWait(proc);
  }
  console.log("issue-6687: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
