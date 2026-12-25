// discussion #6543: FixedPageUI.WindowBgCol colors the canvas around the pages
// of every fixed-page document (DjVu, XPS), not only PDF. It also does in the
// first paint of a reloaded document.
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { withControlledSumatra } from "./control";
import { IS_WIN } from "./host";
import { makeTextPdf } from "./issue-4684";
import { assemblePdf, EXE, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util";
import { findCanvas, FRAME_CLASS } from "./win-automation";
import {
  captureWindowDCRegionPixels,
  captureWindowPixels,
  getWindowRect,
  setProcessDpiAware,
  sleep,
  waitForTopWindow,
} from "./winapi";

const kDjvu = join(import.meta.dir, "issue-6312.djvu");
// nothing in the UI is magenta, so every such pixel is canvas background
const kSettings = `ReloadModifiedDocuments = true
DefaultZoom = fit page
FixedPageUI [
    WindowMargin = 16 16 16 16
    WindowBgCol = #ff00ff
]
`;

function countMagenta(frame: number): number {
  const px = captureWindowPixels(frame);
  if (!px) throw new Error("discussion-6543: can't capture the window");
  let n = 0;
  for (let i = 0; i < px.data.length; i += 4) {
    // BGRA
    if (px.data[i] === 0xff && px.data[i + 1] === 0 && px.data[i + 2] === 0xff) n++;
  }
  return n;
}

// The page and the canvas beside it have to come from the same paint:
// PrintWindow and waitForRenderIdle would ask for another one, which hides a
// canvas left in the wrong color.
async function checkReload(frame: number, pdf: string): Promise<void> {
  const canvas = findCanvas(frame);
  const r = getWindowRect(canvas);
  const w = r.right - r.left;
  const y = Math.floor((r.bottom - r.top) / 2);
  const fill = "0 0 1 rg 0 0 612 792 re f";
  const bluePage = assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R >>",
    `<< /Length ${fill.length} >>\nstream\n${fill}\nendstream`,
  ]);
  writeFileSync(pdf, bluePage, "latin1");
  const mid = Math.floor(w / 2) * 4;
  const row = await pollUntil(
    () => captureWindowDCRegionPixels(canvas, 0, y, w, 1),
    (px) => !!px && px[mid] === 255 && px[mid + 1] === 0 && px[mid + 2] === 0,
    { error: "discussion-6543: the reloaded page did not turn blue" },
  );
  // inside WindowMargin; ng's canvas is the frame, which starts with a border
  const bgr = row?.slice(8 * 4, 8 * 4 + 3).join(",");
  if (bgr !== "255,0,255") {
    throw new Error(`discussion-6543: canvas isn't WindowBgCol after a reload (BGR ${bgr})`);
  }
}

export async function testit(): Promise<void> {
  if (IS_WIN) {
    setProcessDpiAware();
  }
  const dir = tmpPath("discussion-6543");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), kSettings);

  const pdf = join(dir, "doc.pdf");
  writeFileSync(pdf, makeTextPdf());
  for (const doc of [kDjvu, pdf]) {
    await checkCanvas(dir, doc);
  }
}

async function checkCanvas(dir: string, doc: string): Promise<void> {
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      const frame = await waitForTopWindow(proc.pid!, FRAME_CLASS);
      if (!frame) throw new Error("discussion-6543: no frame window");
      await client.setNotificationsEnabled(false);
      const deadline = Date.now() + 5000 * SLOW_BUILD_FACTOR;
      let n = 0;
      while (Date.now() < deadline) {
        await client.waitForRenderIdle();
        n = countMagenta(frame);
        if (n > 1000) {
          if (IS_WIN && doc.endsWith(".pdf")) {
            await checkReload(frame, doc);
          }
          return;
        }
        await sleep(100);
      }
      throw new Error(`discussion-6543: ${doc}: canvas isn't FixedPageUI.WindowBgCol (${n} magenta pixels)`);
    },
    ["-appdata", dir, doc],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
