// Rotate Page Left / Right in PDF turn the current page in the document, not
// just in the view: its size changes, its annotations stay on it, undo turns it
// back, redo turns it again, and saving keeps it.

import { rmSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makePdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, writeAppdata } from "./util.ts";

async function request(client: ControlClient, cmd: ControlCommand, args: (string | number)[] = []): Promise<string> {
  const [code, output] = await client.request(cmd, args);
  if (code !== 0) {
    throw new Error(`rotate-pdf-page: ${ControlCommand[cmd]} failed: ${String(output ?? "")}`);
  }
  return String(output ?? "");
}

async function invoke(client: ControlClient, name: string): Promise<void> {
  await request(client, ControlCommand.TestInvokeCommand, [name]);
}

async function waitForWidths(client: ControlClient, widths: string, what: string): Promise<void> {
  await pollUntil(
    () => request(client, ControlCommand.TestPageInfo),
    (raw) => raw.includes(` widths=${widths} `),
    { timeoutMs: 8_000 * SLOW_BUILD_FACTOR, error: (raw) => `rotate-pdf-page: ${what}\n${raw}` },
  );
}

// the view lays page 2 out as the document has it: landscape or portrait
async function waitForShape(client: ControlClient, landscape: boolean, what: string): Promise<void> {
  await client.goToLocation(1, 2);
  await pollUntil(
    () => request(client, ControlCommand.TestPageInfo),
    (raw) => {
      const m = / screen=(\d+),(\d+)/.exec(raw);
      return !!m && +m[1]! > 0 && +m[1]! > +m[2]! === landscape;
    },
    { timeoutMs: 8_000 * SLOW_BUILD_FACTOR, error: (raw) => `rotate-pdf-page: ${what}\n${raw}` },
  );
}

// shows page 2, which loads its annotations, and waits for the square on it
async function waitForSquare(client: ControlClient, what: string): Promise<void> {
  await client.goToLocation(1, 2);
  await pollUntil(
    () => request(client, ControlCommand.TestMarkupAnnots),
    (raw) => /type=Square page=2\b/.test(raw),
    { timeoutMs: 8_000 * SLOW_BUILD_FACTOR, error: (raw) => `rotate-pdf-page: ${what}\n${raw}` },
  );
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("rotate-pdf-page.pdf");
  rmSync(pdf, { force: true });
  // 3 pages 300..302 x 792, bookmark to page 2, a square on page 2
  writeFileSync(pdf, makePdf(3, 300, 2, 2), "latin1");
  const appdata = writeAppdata("rotate-pdf-page", "UiLanguage = en\nRestoreSession = false\n");
  const args = ["-appdata", appdata, "-view", "continuous", "-zoom", "fit page"];

  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await waitForWidths(client, "300,301,302", "the document did not open as made");
      await waitForSquare(client, "the square is not on page 2");

      await invoke(client, "CmdRotatePdfPageRight");
      await waitForWidths(client, "300,792,302", "page 2 did not turn");
      await waitForShape(client, true, "the view did not lay the turned page out");
      await waitForSquare(client, "the square left the turned page");

      await invoke(client, "CmdUndo");
      await waitForWidths(client, "300,301,302", "undo did not turn page 2 back");
      await waitForShape(client, false, "the view did not lay page 2 out upright after undo");
      await waitForSquare(client, "the square left page 2 after undo");

      await invoke(client, "CmdRedo");
      await waitForWidths(client, "300,792,302", "redo did not turn page 2");

      // turning left twice is a half turn: upright size again
      await client.goToLocation(1, 2);
      await invoke(client, "CmdRotatePdfPageLeft");
      await waitForWidths(client, "300,301,302", "rotate left did not undo the right turn");
      await invoke(client, "CmdRotatePdfPageLeft");
      await waitForWidths(client, "300,792,302", "a second left turn did not lay page 2 down");

      await invoke(client, "CmdSaveAnnotations");
    },
    [...args, pdf],
  );

  // the saved file has the turned page
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await waitForWidths(client, "300,792,302", "the saved file lost the rotation");
      await waitForSquare(client, "the saved square is not on page 2");
    },
    [...args, pdf],
  );

  console.log("rotate-pdf-page: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
