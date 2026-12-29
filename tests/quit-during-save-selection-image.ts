// Quitting right after Save in "Save Selection As Image" must not cut the image
// short: it is written on a thread, which the app used to leave behind.
//
// Run: bun tests/quit-during-save-selection-image.ts [--no-build]

import { existsSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { cmdId, EXE, makeTextPdf, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { sendCommand, waitForFrame } from "./win-automation.ts";
import {
  enumWindows,
  findChildWindow,
  getClassName,
  getWindowPid,
  getWindowText,
  isWindowVisible,
  MK_LBUTTON,
  packCoords,
  sendMessage,
  sendText,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";

const NAME = "quit-during-save-selection-image";
const WORD = "selected";
// big enough that writing the PNG outlasts the way out
const DPI = "9600";
const SETTINGS = ["UiLanguage = en", "RestoreSession = false", "CheckForUpdates = false"].join("\n");

function findDialog(pid: number): number {
  let found = 0;
  enumWindows((h) => {
    if (getWindowPid(h) === pid && isWindowVisible(h) && getWindowText(h) === "Save Selection As Image") {
      found = h;
    }
    return found === 0;
  });
  return found;
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) {
    console.log(`SKIP ${NAME}: drives the original app's dialog`);
    return;
  }
  const pdf = tmpPath(`${NAME}.pdf`);
  const png = tmpPath(`${NAME}-sel.png`);
  writeFileSync(pdf, makeTextPdf(WORD));
  rmSync(png, { force: true });

  const appdata = writeAppdata(NAME, SETTINGS);
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      const frame = await waitForFrame(proc.pid!);
      await pollUntil(
        async () => String((await client.request(ControlCommand.TestDrawRectSelection, [WORD]))[1] ?? ""),
        (raw) => !raw.includes("NOTREADY"),
        { error: (raw) => `${NAME}: no rectangular selection: ${raw}` },
      );
      sendCommand(frame, cmdId("CmdSaveSelectionAsImage"));
      const dlg = await pollUntil(
        () => findDialog(proc.pid!),
        (h) => h !== 0,
        { error: `${NAME}: the dialog did not open` },
      );
      sendText(findChildWindow(findChildWindow(dlg, "ComboBox"), "Edit"), DPI);
      const save = (await client.virtTree(getClassName(dlg))).find((n) => n.text === "Save");
      if (!save) {
        throw new Error(`${NAME}: no Save button`);
      }
      const r = save.rect;
      const lp = packCoords(r.x + Math.floor(r.dx / 2), r.y + Math.floor(r.dy / 2));
      sendMessage(dlg, WM_MOUSEMOVE, 0, lp);
      sendMessage(dlg, WM_LBUTTONDOWN, MK_LBUTTON, lp);
      // returns once the image is rendered and its thread started
      sendMessage(dlg, WM_LBUTTONUP, 0, lp);
    },
    ["-appdata", appdata, pdf],
  );

  if (!existsSync(png)) {
    throw new Error(`${NAME}: no image was written`);
  }
  const data = readFileSync(png);
  if (data.subarray(-8, -4).toString("latin1") !== "IEND") {
    throw new Error(`${NAME}: the image is cut short (${data.length} bytes)`);
  }
  console.log(`${NAME}: ${data.readUInt32BE(16)}x${data.readUInt32BE(20)}, ${data.length} bytes`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
