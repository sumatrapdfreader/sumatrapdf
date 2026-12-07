// While a pen draws (Ink, Ink Eraser), the window under it turns off Windows'
// pen gestures: holding the pen still must not open the context menu, and a
// flick must not scroll. Windows asks with WM_TABLET_QUERYSYSTEMGESTURESTATUS.

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { makeBlankPdf, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { getClientRect, packCoords, sendMessage } from "./winapi.ts";
import { findCanvas, killAndWait, launchControlled } from "./win-automation.ts";

const WM_TABLET_QUERYSYSTEMGESTURESTATUS = 0x02cc;
// press and hold, tap feedback, barrel feedback and flicks
const kDrawing = 0x00010019n;

async function placement(client: ControlClient, re: RegExp): Promise<boolean> {
  const res = await client.request(ControlCommand.TestMarkupAnnots, []);
  return re.test(String(res[1] ?? ""));
}

async function invoke(client: ControlClient, name: string): Promise<void> {
  const res = await client.request(ControlCommand.TestInvokeCommand, [name]);
  if (res[0] !== 0) {
    throw new Error(`pen-draw-gestures: ${name} failed: ${String(res[1] ?? "")}`);
  }
}

export async function testit(): Promise<void> {
  if (IS_MAC) {
    console.log("pen-draw-gestures: SKIP (Windows pen gestures)");
    return;
  }
  const dir = tmpPath("pen-draw-gestures");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "blank.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");

  const { proc, client, frame } = await launchControlled([pdf]);
  try {
    await client.waitForRenderIdle();
    const canvas = findCanvas(frame);
    const rect = getClientRect(canvas);
    const pt = packCoords(Math.floor(rect.right / 2), Math.floor(rect.bottom / 2));
    const query = () => sendMessage(canvas, WM_TABLET_QUERYSYSTEMGESTURESTATUS, 0, pt);

    if (query() !== 0n) {
      throw new Error(`pen-draw-gestures: gestures are off without a drawing tool (${query()})`);
    }
    await invoke(client, "CmdToggleEditPDF");
    const tools: [string, RegExp][] = [
      ["CmdCreateAnnotInk", /inkPlacement active=1/],
      ["CmdInkEraser", /eraserPlacement active=1/],
    ];
    for (const [cmd, active] of tools) {
      await invoke(client, cmd);
      await pollUntil(
        () => placement(client, active),
        (on) => on,
        { error: `pen-draw-gestures: ${cmd} did not start` },
      );
      const got = query();
      if (got !== kDrawing) {
        throw new Error(`pen-draw-gestures: ${cmd} left pen gestures on (0x${got.toString(16)})`);
      }
      await client.request(ControlCommand.TestMarkupAnnots, ["cancel-ink", 0, 0]);
      await pollUntil(
        () => placement(client, active),
        (on) => !on,
        { error: `pen-draw-gestures: ${cmd} did not end` },
      );
      if (query() !== 0n) {
        throw new Error(`pen-draw-gestures: pen gestures stayed off after ${cmd} ended`);
      }
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("pen-draw-gestures: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
