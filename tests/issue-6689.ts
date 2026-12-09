// Issue #6689: in a dark theme the Settings dialog's checkbox labels were black
// on black on Windows 7 and older Windows 10. darkmodelib paints them only on
// Windows 10 21H2+; elsewhere the themed checkbox ignores our text color.
// SUMATRA_TEST_NO_DARKMODELIB makes the app act as on such an OS.
import { IS_WIN } from "./host.ts";
import { cmdId, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import {
  captureWindowPixels,
  enumChildWindows,
  enumWindows,
  getClassName,
  getDpiForWindow,
  getWindowPid,
  getWindowText,
  isWindowVisible,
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

function findCheckbox(dialog: number, text: string): number {
  let result = 0;
  enumChildWindows(dialog, (hwnd) => {
    if (getClassName(hwnd).toLowerCase() === "button" && getWindowText(hwnd) === text) {
      result = hwnd;
      return false;
    }
    return true;
  });
  return result;
}

// pixels of the label (right of the box) bright enough to read on a dark background
function brightLabelPixels(checkbox: number): number {
  const px = captureWindowPixels(checkbox);
  if (!px) throw new Error("could not capture the checkbox");
  const skip = Math.round((24 * getDpiForWindow(checkbox)) / 96);
  let n = 0;
  for (let y = 0; y < px.h; y++) {
    for (let x = skip; x < px.w; x++) {
      const i = (y * px.w + x) * 4;
      const luma = 0.114 * px.data[i] + 0.587 * px.data[i + 1] + 0.299 * px.data[i + 2];
      if (luma > 140) n++;
    }
  }
  return n;
}

async function labelBrightness(env: Record<string, string>): Promise<number> {
  const appdata = writeAppdata("issue-6689", "UiLanguage = en\nRestoreSession = false\nTheme = Dark\n");
  const { proc, frame } = await launchControlled(["-appdata", appdata], { env: { ...process.env, ...env } as never });
  try {
    sendCommand(frame, cmdId("CmdOptions"));
    const dialog = await pollUntil(() => findDialog(proc.pid!, "Settings"), Boolean, {
      error: "Settings did not open",
    });
    const checkbox = await pollUntil(() => findCheckbox(dialog, "Use &tabs"), Boolean, {
      error: "no Use tabs checkbox",
    });
    // let it paint
    await Bun.sleep(300);
    return brightLabelPixels(checkbox);
  } finally {
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  const failures: string[] = [];
  for (const [name, env] of [
    ["without darkmodelib", { SUMATRA_TEST_NO_DARKMODELIB: "1" }],
    ["with darkmodelib", {}],
  ] as const) {
    const n = await labelBrightness(env);
    console.log(`issue-6689: ${name}: ${n} light label pixels`);
    if (n < 20) failures.push(`${name}: the "Use tabs" label is not light on the dark background (${n} pixels)`);
  }
  if (failures.length) throw new Error(failures.join("\n"));
}

if (import.meta.main) await runStandalone(testit);
