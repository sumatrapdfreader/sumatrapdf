// The pin badge stays visible without hovering. Clicking it must not also
// activate the surrounding thumbnail or list row.
import { strict as assert } from "node:assert";
import { copyFileSync, mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { waitForHome } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { ROOT, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { clickAt, findCanvas, killAndWait, launchControlled } from "./win-automation.ts";
import { captureWindowDCRegionPixels, captureWindowPixels, getCursorPos, setCursorPos, sleep } from "./winapi.ts";

// The fixture is monochrome. Find the red badge in the entries area so the
// click follows the actual layout at any DPI.
export function badge(canvas: number, area: number[]) {
  const [x, y, w, h] = area as [number, number, number, number];
  const shot = USE_NG ? captureWindowPixels(canvas) : null;
  const data = shot ? shot.data : captureWindowDCRegionPixels(canvas, x, y, w, h);
  assert(data);
  let count = 0,
    sx = 0,
    sy = 0;
  for (let row = 0; row < h; row++) {
    let p = 4 * (shot ? (row + y) * shot.w + x : row * w);
    for (let col = 0; col < w; col++, p += 4) {
      const r = data[p + 2]!;
      if (r > 150 && r > data[p + 1]! + 90 && r > data[p]! + 90) {
        count++;
        sx += col;
        sy += row;
      }
    }
  }
  return count < 30 ? null : { x: x + Math.round(sx / count), y: y + Math.round(sy / count) };
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const dir = tmpPath("home-pin");
  mkdirSync(dir, { recursive: true });
  const doc = join(dir, "sample.pdf");
  copyFileSync(join(ROOT, "ext", "a-zlib", "zlib.3.pdf"), doc);
  const cursor = getCursorPos();
  for (const mode of ["thumbnails", "list"] as const) {
    writeFileSync(
      join(dir, "SumatraPDF-settings.txt"),
      `UiLanguage = en
RestoreSession = false
CheckForUpdates = false
RememberOpenedFiles = true
HomePageViewMode = ${mode}
FileStates [
  [
    FilePath = ${doc}
    OpenCount = 1
    IsPinned = true
  ]
]
`,
    );
    const { proc, client, frame } = await launchControlled(["-appdata", dir, "-window-pos", "900x700@40x40"]);
    try {
      setCursorPos(0, 0);
      const canvas = findCanvas(frame);
      const home = await waitForHome(client, (h) => h.entries === 1 && h.thumbsArea[2]! > 0, mode);
      assert.equal(home.listView, mode === "list");
      let pin = null;
      for (let i = 0; i < 30 && !pin; i++) {
        await sleep(50);
        pin = badge(canvas, home.thumbsArea);
      }
      assert(pin, `missing pin in ${mode}`);
      await clickAt(canvas, pin.x, pin.y);
      const after = await client.homeSelection();
      assert(after.ready && after.entries === 1, `pin click opened the document in ${mode}`);
      assert(!badge(canvas, after.thumbsArea), `pin click did not unpin in ${mode}`);
    } finally {
      client.close();
      await killAndWait(proc);
      setCursorPos(cursor.x, cursor.y);
    }
  }
}

if (import.meta.main) await runStandalone(testit);
