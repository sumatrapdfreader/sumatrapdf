// The native Save As dialog must release the destination folder (#6745).
// TestSaveFileName skips the dialog and would hide the current-directory change.
import { ptr } from "bun:ffi";
import { existsSync, mkdirSync, renameSync } from "node:fs";
import { join } from "node:path";
import { IS_WIN } from "./host";
import { cmdId, pollUntil, ROOT, runStandalone, USE_NG, writeAppdata } from "./util";
import { killAndWait, launchControlled, sendCommand } from "./win-automation";
import {
  enumChildWindows,
  enumWindows,
  getClassName,
  getControlText,
  getWindowPid,
  isWindowVisible,
  postMessage,
  sendMessage,
  wideZ,
  WM_COMMAND,
} from "./winapi";

function findNameEdit(pid: number) {
  let dialog = 0;
  let edit = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) !== pid || !isWindowVisible(hwnd) || getClassName(hwnd) !== "#32770") return true;
    enumChildWindows(hwnd, (child) => {
      if (getClassName(child) === "Edit" && isWindowVisible(child) && getControlText(child).startsWith("zlib.3")) {
        dialog = hwnd;
        edit = child;
        return false;
      }
      return true;
    });
    return !edit;
  });
  return { dialog, edit };
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  const dir = writeAppdata("issue-6745", "");
  const dest = join(dir, "save here");
  mkdirSync(dest);
  const copy = join(dest, "copy.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, join(ROOT, "ext/a-zlib/zlib.3.pdf")]);
  try {
    await client.waitForRenderIdle();
    sendCommand(frame, cmdId("CmdSaveAs"));
    const { dialog, edit } = await pollUntil(
      () => findNameEdit(proc.pid!),
      (v) => !!v.edit,
      {
        error: "Save As filename field did not appear",
      },
    );
    // EM_REPLACESEL notifies the shell of the edit, unlike WM_SETTEXT.
    const path = wideZ(copy);
    sendMessage(edit, 0x00b1, 0, -1); // EM_SETSEL
    sendMessage(edit, 0x00c2, 1, ptr(path));
    postMessage(dialog, WM_COMMAND, 1, 0); // IDOK
    await pollUntil(() => !isWindowVisible(dialog) && existsSync(copy), Boolean, { error: "Save As did not finish" });
    await client.waitForRenderIdle();
    renameSync(dest, join(dir, "renamed"));
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) await runStandalone(testit);
