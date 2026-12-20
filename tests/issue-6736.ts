// The Settings dialog must show the menu toolbar when enabling tabs. F9
// must leave the other mode's saved preference alone.
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { IS_WIN } from "./host.ts";
import { cmdId, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommand, waitForExit } from "./win-automation.ts";
import {
  enumChildWindows,
  enumWindows,
  getClientRect,
  getDpiForWindow,
  getWindowLong,
  getWindowPid,
  getWindowText,
  isWindowVisible,
  MK_LBUTTON,
  packCoords,
  sendMessage,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
} from "./winapi.ts";

function findChild(parent: number, match: (hwnd: number) => boolean): number {
  let result = 0;
  enumChildWindows(parent, (hwnd) => {
    if (!match(hwnd)) return true;
    result = hwnd;
    return false;
  });
  return result;
}

async function enableTabs(frame: number, pid: number) {
  sendCommand(frame, cmdId("CmdOptions"));
  const dialog = await pollUntil(
    () => {
      let result = 0;
      enumWindows((hwnd) => {
        if (getWindowPid(hwnd) !== pid || !isWindowVisible(hwnd) || getWindowText(hwnd) !== "Settings") return true;
        result = hwnd;
        return false;
      });
      return result;
    },
    Boolean,
    { error: "Settings did not open" },
  );
  const checkbox = await pollUntil(() => findChild(dialog, (hwnd) => getWindowText(hwnd) === "Use &tabs"), Boolean);
  sendMessage(checkbox, 0x00f5, 0, 0); // BM_CLICK
  const rect = getClientRect(dialog);
  const scale = getDpiForWindow(dialog) / 96;
  const ok = packCoords(rect.right - Math.round(30 * scale), rect.bottom - Math.round(22 * scale));
  sendMessage(dialog, WM_LBUTTONDOWN, MK_LBUTTON, ok);
  sendMessage(dialog, WM_LBUTTONUP, 0, ok);
  await pollUntil(
    () =>
      findChild(frame, (hwnd) => {
        // GWL_ID, IDC_MENUBAR. A hidden rebar still reserves layout space.
        return getWindowLong(hwnd, -12) === 1016 && isWindowVisible(hwnd) && getClientRect(hwnd).right > 0;
      }),
    Boolean,
    { error: "Menu toolbar hidden after enabling tabs" },
  );
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  for (const tabs of [true, false]) {
    const dir = writeAppdata(
      "issue-6736",
      "UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\nUseTabs = false\nShowMenubar = true\nShowMenubarWithTabs = true\n",
    );
    const { proc, client, frame } = await launchControlled(["-appdata", dir], { saveSettings: true });
    try {
      if (tabs) await enableTabs(frame, proc.pid!);
      sendCommand(frame, cmdId("CmdToggleMenuBar"));
      sendCommand(frame, cmdId("CmdExit"));
      if (!(await waitForExit(proc))) throw new Error("SumatraPDF did not exit");
      const settings = readFileSync(join(dir, "SumatraPDF-settings.txt"), "utf8").split(/\r?\n/);
      for (const line of [`UseTabs = ${tabs}`, `ShowMenubar = ${tabs}`, `ShowMenubarWithTabs = ${!tabs}`]) {
        if (!settings.includes(line)) throw new Error(`Expected ${line} after F9`);
      }
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
}

if (import.meta.main) await runStandalone(testit);
