// Run with an EWMH window manager and a 1600x1200 or larger display after
// bun cmd/ng-build.ts -dbg on Linux. An Xvfb display with JWM also works.
import { strict as assert } from "node:assert";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { ControlCommand as C, withControlledSumatra } from "./control.ts";

async function check(scale: number, dpi = 0, mode = "positioned") {
  const dir = mkdtempSync(join(tmpdir(), "sumatra-scale-"));
  try {
    await Bun.write(
      join(dir, "SumatraPDF-settings.txt"),
      `UiScalePercent = ${scale}\nCustomScreenDPI = ${dpi}\nWindowState = 2\nShowToc = false\n`,
    );
    const args = ["-appdata", dir, "-zoom", "100", resolve("ext/a-zlib/zlib.3.pdf")];
    if (mode === "positioned") args.push("-window-pos", "800x600@50x40");
    if (mode === "fullscreen") args.push("-fullscreen");
    await withControlledSumatra(
      resolve("out/linux/dbg/SumatraPDF"),
      async (client) => {
        const layout = async () => {
          await client.waitForRenderIdle();
          return String((await client.request(C.TestLayout, ["get"]))[1]);
        };
        const initial = await layout();
        const capture = await client.request(C.TestCaptureWindow, [join(dir, "frame.png")]);
        assert.equal(Number(/scale=([\d.]+)/.exec(String(capture[1]))?.[1]), scale / 100);
        if (mode === "maximized") {
          assert.match(initial, /maximized=1 fullscreen=0/);
          return;
        }
        if (mode === "fullscreen") {
          assert.match(initial, /fullscreen=1/);
          return;
        }
        assert.match(initial, /window rect=50,40,800,600 maximized=0 fullscreen=0/);
        // Letter paper at 100% is 8.5 by 11 inches. Only explicit DPI is physical.
        const size = (s: string) => {
          const page = /page n=1 shown=1 pos=-?\d+,-?\d+,(\d+),(\d+)/.exec(s);
          assert(page, s);
          return [Number(page[1]), Number(page[2])] as const;
        };
        const logicalDpi = dpi ? Math.round((dpi * 100) / scale) : 96;
        assert.deepEqual(size(initial), [8.5 * logicalDpi, 11 * logicalDpi]);
        for (const cmd of ["CmdZoomFitWidth", "CmdZoomFitPage"]) {
          await client.request(C.TestInvokeCommand, [cmd]);
          const raw = await layout();
          const canvas = /item name=canvas visible=1 rect=-?\d+,-?\d+,(\d+),(\d+)/.exec(raw);
          assert(canvas, raw);
          const [w, h] = size(raw);
          const dx = Number(canvas[1]) - w;
          const dy = Number(canvas[2]) - h;
          assert(dx >= 0 && (cmd === "CmdZoomFitWidth" ? dx < 20 : dy >= 0 && dy < 20), raw);
        }
      },
      args,
      { defaultWindowPos: true },
    );
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

if (import.meta.main && process.platform === "linux") {
  for (const scale of [100, 125, 150]) await check(scale);
  await check(150, 108);
  await check(150, 0, "maximized");
  await check(150, 0, "fullscreen");
}
