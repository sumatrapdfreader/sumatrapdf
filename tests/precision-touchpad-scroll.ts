// Drives the classic Windows touchpad canvas path with device-pixel deltas.
import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { EXE, makeBlankPdf, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { localWindowPosArg } from "./winapi.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  const pdf = tmpPath("precision-touchpad-scroll.pdf");
  writeFileSync(pdf, makeBlankPdf(3), "latin1");
  const appdata = writeAppdata("precision-touchpad-scroll", "ShowToc = false\nMouseWheelTurnsPage = false\n");
  for (const view of ["continuous", "single page"]) {
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        const update = async (dx: number, dy: number, expected: string) => {
          const [code, actual] = await client.request(ControlCommand.TestScrollState, ["touchpad", dx, dy]);
          if (code !== 0 || String(actual).trim() !== expected) {
            throw new Error(`${view} touchpad delta ${dx},${dy}: expected ${expected}, got ${actual}`);
          }
        };
        if (view === "continuous") {
          await update(3, 5, "OK dx=3 dy=5");
          await update(4, 7, "OK dx=4 dy=7");
          await update(-4, -7, "OK dx=-4 dy=-7");
        } else {
          await update(3, 5, "OK dx=0 dy=0");
        }
      },
      ["-appdata", appdata, "-window-pos", localWindowPosArg(), "-view", view, "-zoom", "200%", pdf],
    );
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
