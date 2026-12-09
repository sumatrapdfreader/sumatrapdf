// A press on the right edge of the vertical overlay scrollbar must grab the
// scrollbar. Its rightmost pixels used to answer HTTRANSPARENT (to let the
// frame resize there) even where the canvas below doesn't pass them on, so the
// press went to the canvas and panned the page. Maximized, that is the screen
// edge the mouse gets pushed against.
import { resolve } from "node:path";
import { IS_MAC } from "./host.ts";
import { runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import {
  clientToScreen,
  enumWindows,
  findChildWindow,
  getClassName,
  getWindowPid,
  getWindowRect,
  sendMessage,
  showWindow,
  sleep,
} from "./winapi.ts";

const WM_NCHITTEST = 0x84;
const HTTRANSPARENT = -1;
const SW_MAXIMIZE = 3;
const SW_RESTORE = 9;

function hitTest(hwnd: number, x: number, y: number): number {
  const lp = BigInt(((y & 0xffff) << 16) | (x & 0xffff));
  return Number(BigInt.asIntN(64, sendMessage(hwnd, WM_NCHITTEST, 0, lp)));
}

function findVertScrollbar(pid: number): number {
  let found = 0;
  enumWindows((h) => {
    if (getWindowPid(h) === pid && getClassName(h) === "SUMATRA_OVERLAY_SCROLLBAR") {
      const r = getWindowRect(h);
      if (r.bottom - r.top > r.right - r.left) found = h;
    }
    return true;
  });
  return found;
}

export async function testit(): Promise<void> {
  if (IS_MAC || USE_NG) return; // ng's scrollbar is drawn inside the frame
  const appdata = writeAppdata("issue-6684", "Scrollbars = smart\nRestoreSession = false\n");
  const pdf = resolve("ext/a-zlib/zlib.3.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.waitForRenderIdle();
    const sb = findVertScrollbar(proc.pid);
    const canvas = findChildWindow(frame, "SUMATRA_PDF_CANVAS");
    if (!sb || !canvas) throw new Error(`issue-6684: no scrollbar (${sb}) or canvas (${canvas}) window`);
    for (const [name, cmd] of [
      ["maximized", SW_MAXIMIZE],
      ["restored", SW_RESTORE],
    ] as const) {
      showWindow(frame, cmd);
      await sleep(300);
      await client.waitForRenderIdle();
      const c = (await client.layout()).items.canvas.rect;
      for (const off of [1, 2, 3]) {
        const p = clientToScreen(frame, c.x + c.dx - off, c.y + c.dy / 2);
        const sbHit = hitTest(sb, p.x, p.y);
        const canvasHit = hitTest(canvas, p.x, p.y);
        if (sbHit === HTTRANSPARENT && canvasHit !== HTTRANSPARENT) {
          throw new Error(
            `issue-6684: ${name}: ${off}px from the right edge the scrollbar passes the press to the canvas (canvas hit ${canvasHit})`,
          );
        }
      }
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
