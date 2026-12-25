// Wheel zoom can use its own percentage while the keyboard still follows ZoomLevels.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { makeBlankPdf, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { findChildByClass, killAndWait, launchControlled } from "./win-automation.ts";
import { sendMessage } from "./winapi.ts";

async function check(increment: number, wheel: number, deltas: number | number[], expected: number, right = false) {
  const dir = writeAppdata(
    "issue-6757",
    `ZoomLevels = 100 200 214 400\nZoomIncrement = ${increment}\nZoomWheelIncrement = ${wheel}\nShowToc = false\n`,
  );
  const pdf = join(dir, "test.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  const { proc, client, frame } = await launchControlled([
    "-appdata",
    dir,
    "-window-pos",
    "800x600@40x40",
    "-zoom",
    "200",
    pdf,
  ]);
  try {
    const zoom = async () => Number(/zoomR=([\d.]+)/.exec(await client.waitForRenderIdle())?.[1]);
    const start = await zoom();
    const expectZoom = (target: number) =>
      pollUntil(
        async () => ((await zoom()) * 200) / start,
        (actual) => Math.abs(actual - target) < 0.2,
        {
          error: (actual) =>
            `ZoomIncrement=${increment}, wheel=${wheel}, delta=${deltas}: expected ${target}, got ${actual}`,
        },
      );
    for (const delta of [deltas].flat()) {
      if (USE_NG) {
        if (right) await client.request(ControlCommand.TestInput, ["down", 350, 250, 1, 0]);
        await client.request(ControlCommand.TestInput, ["wheel", 350, 250, delta, right ? 0 : 1]);
        if (right) await client.request(ControlCommand.TestInput, ["up", 350, 250, 1, 0]);
      } else {
        const canvas = findChildByClass(frame, "SUMATRA_PDF_CANVAS");
        const keys = right ? 2 : 8; // MK_RBUTTON or MK_CONTROL
        sendMessage(canvas, 0x020a, (delta & 0xffff) * 65536 + keys, 0);
      }
    }
    await expectZoom(expected);
    if (wheel === 5 && increment === 0) {
      await client.request(ControlCommand.TestInvokeCommand, ["CmdZoomIn"]);
      await expectZoom(214);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await check(0, 0, 120, 214);
  // a precision wheel's small deltas add up to one level per notch; they were one level each
  await check(0, 0, [30, 30, 30, 30, 30], 214);
  await check(0, 0, [-60, 30, 30, 30, 30], 214);
  await check(0, 0, 240, 400);
  await check(5, 0, 120, 220);
  await check(0, 5, 120, 210);
  await check(20, 2.5, -120, 200 / 1.025, true);
  await check(20, 2.5, 240, 210);
  await check(0, -5, 120, 214);
  await check(20, 5, 3, 206);
}

if (import.meta.main) await runStandalone(testit);
