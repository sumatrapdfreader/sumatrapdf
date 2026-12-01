// Only a primary mouse press and release should activate a dialog button.
import { IS_WIN } from "./host.ts";
import { cmdId, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import {
  enumWindows,
  getClientRect,
  getDpiForWindow,
  getWindowPid,
  getWindowText,
  isWindowVisible,
  MK_LBUTTON,
  MK_MBUTTON,
  MK_RBUTTON,
  packCoords,
  sendMessage,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MBUTTONDOWN,
  WM_MBUTTONUP,
  WM_RBUTTONDOWN,
  WM_RBUTTONUP,
} from "./winapi.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";

function findDialog(pid: number, title: string): number {
  let result = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && isWindowVisible(hwnd) && getWindowText(hwnd) === title) {
      result = hwnd;
      return false;
    }
    return true;
  });
  return result;
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  const appdata = writeAppdata("issue-6633", "UiLanguage = en\nRestoreSession = false\n");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata]);
  try {
    for (const [command, title, button, fromRight] of [
      ["CmdOptions", "Settings", "Cancel", 75],
      ["CmdOptions", "Settings", "OK", 30],
      ["CmdAdvancedSettings", "Advanced Settings", "Save", 30],
      ["CmdChangeLanguage", "Change Language", "OK", 30],
    ] as const) {
      sendCommand(frame, cmdId(command));
      const dialog = await pollUntil(() => findDialog(proc.pid!, title), Boolean, { error: `${title} did not open` });
      const rect = getClientRect(dialog);
      const scale = getDpiForWindow(dialog) / 96;
      const at = packCoords(rect.right - Math.round(fromRight * scale), rect.bottom - Math.round(22 * scale));

      for (const [name, down, up, mask] of [
        ["right", WM_RBUTTONDOWN, WM_RBUTTONUP, MK_RBUTTON],
        ["middle", WM_MBUTTONDOWN, WM_MBUTTONUP, MK_MBUTTON],
      ] as const) {
        sendMessage(dialog, down, mask, at);
        sendMessage(dialog, up, 0, at);
        await Bun.sleep(100);
        if (!isWindowVisible(dialog)) throw new Error(`${name}-click activated ${title} ${button}`);
      }

      sendMessage(dialog, WM_RBUTTONDOWN, MK_RBUTTON, at);
      sendMessage(dialog, WM_LBUTTONUP, MK_RBUTTON, at);
      sendMessage(dialog, WM_RBUTTONUP, 0, at);
      await Bun.sleep(100);
      if (!isWindowVisible(dialog)) throw new Error(`Right press and left release activated ${title} ${button}`);

      sendMessage(dialog, WM_LBUTTONDOWN, MK_LBUTTON, at);
      sendMessage(dialog, WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, at);
      sendMessage(dialog, WM_RBUTTONUP, MK_LBUTTON, at);
      await Bun.sleep(100);
      if (!isWindowVisible(dialog)) throw new Error(`Right release activated ${title} ${button} during a left press`);
      sendMessage(dialog, WM_LBUTTONUP, 0, at);
      await pollUntil(
        () => isWindowVisible(dialog),
        (visible) => !visible,
        {
          error: `Left click did not activate ${title} ${button}`,
        },
      );
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
