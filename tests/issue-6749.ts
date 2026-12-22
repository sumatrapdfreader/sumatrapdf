// The overlay's reveal band and toolbar must both stay over the canvas in RTL.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { IS_WIN } from "./host";
import { makePdf, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util";
import { findChildByClass, killAndWait, launchControlled } from "./win-automation";
import {
  canMoveCursor,
  getCursorPos,
  getWindowRect,
  HWND_TOPMOST,
  isWindowVisible,
  setCursorPos,
  setWindowPos,
  SWP_NOMOVE,
  SWP_NOSIZE,
} from "./winapi";

async function checkOverlay(lang: string, bottom: boolean) {
  const position = bottom ? "bottom" : "top";
  const dir = writeAppdata(
    "issue-6749",
    `Toolbar = overlay\nToolbarPosition = ${position}\nShowToc = true\nSidebarDx = 230\n`,
  );
  const pdf = join(dir, "a.pdf");
  writeFileSync(pdf, makePdf(2, 600, bottom ? 1 : 0, 0), "latin1");
  setCursorPos(0, 0);
  const { proc, client, frame } = await launchControlled([
    "-appdata",
    dir,
    "-lang",
    lang,
    "-window-pos",
    "960x480@40x40",
    pdf,
  ]);
  try {
    await client.waitForRenderIdle();
    setWindowPos(frame, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE, HWND_TOPMOST);
    const toolbar = findChildByClass(frame, "SUMATRA_VIRT_TOOLBAR");
    const canvas = getWindowRect(findChildByClass(frame, "SUMATRA_PDF_CANVAS"));
    const waitVisible = (visible: boolean) =>
      pollUntil(
        () => isWindowVisible(toolbar),
        (v) => v === visible,
        { error: `${lang} ${position}: expected toolbar visible=${visible}` },
      );
    await waitVisible(false);
    const x = Math.floor((canvas.left + canvas.right) / 2);
    const initial = getWindowRect(toolbar);
    setCursorPos(x, bottom ? canvas.bottom - (initial.bottom - initial.top) : canvas.top + 3);
    await waitVisible(true);
    const bar = getWindowRect(toolbar);
    if (Math.abs(bar.left + bar.right - canvas.left - canvas.right) > 1) {
      throw new Error(`${lang} ${position}: toolbar not centered over canvas`);
    }
    setCursorPos(0, 0);
    await waitVisible(false);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG || !canMoveCursor()) return;
  const cursor = getCursorPos();
  try {
    for (const lang of ["en", "ar", "he", "ku", "fa"]) {
      await checkOverlay(lang, false);
    }
    await checkOverlay("ar", true);
  } finally {
    setCursorPos(cursor.x, cursor.y);
  }
}

if (import.meta.main) await runStandalone(testit);
