// Time process launch through the first full-resolution paint, then each
// view change through the last visible tile. Run on a quiet desktop with
// a release build. Example (PowerShell):
//   $env:DECODE_FILES = 'book.djvu;photo.heic;photo.jxl'
//   bun tests/ad-hoc-decoder-perf.ts -exe out/rel64/SumatraPDF.exe
import { existsSync } from "node:fs";
import { basename, resolve } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, runStandalone } from "./util.ts";

export async function testit(): Promise<void> {
  const files = process.env.DECODE_FILES?.split(";").filter(Boolean) ?? [];
  if (!files.length) {
    throw new Error("Set DECODE_FILES to a semicolon-separated list of documents");
  }
  for (const file of files) {
    const path = resolve(file);
    if (!existsSync(path)) {
      throw new Error("Missing file " + path);
    }
    const views = ["ZoomFitWidth", "Zoom50", "Zoom100", "Zoom200"];
    if (/\.djvu?$/i.test(file)) {
      views.push("Zoom400");
    }
    views.push(
      "RotateRight",
      "ZoomFitPage",
      "RotateLeft",
      "ZoomFitWidthAndContinuous",
      "Zoom100",
      "ZoomFitPageAndSinglePage",
    );
    const times = Array.from({ length: views.length + 1 }, () => [] as number[]);
    for (let run = 0; run < 5; run++) {
      let start = performance.now();
      await withControlledSumatra(
        EXE,
        async (client) => {
          for (let i = 0; i <= views.length; i++) {
            if (i > 0) {
              start = performance.now();
              const r = await client.request(ControlCommand.TestInvokeCommand, ["Cmd" + views[i - 1]]);
              if (r[0] !== 0) {
                throw new Error(String(r[1]));
              }
            }
            const info = await client.waitForRenderIdle(30000);
            const elapsed = performance.now() - start;
            if (!info.includes("ready=1")) {
              throw new Error(info);
            }
            times[i]!.push(Math.round(elapsed));
          }
        },
        ["-window-pos", "1280x900@20x20", "-view", "single page", "-zoom", "fit page", path],
      );
    }
    console.log(basename(file), "median ms (5 runs)");
    for (const [i, samples] of times.entries()) {
      const median = [...samples].sort((a, b) => a - b)[2];
      console.log(i ? views[i - 1] : "OpenFitPage", median, samples.join(" "));
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
