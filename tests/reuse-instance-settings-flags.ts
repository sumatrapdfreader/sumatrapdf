// A launch that hands off to the running instance must not drop the options
// that change settings: `SumatraPDF -reuse-instance -inverse-search "..."` (how
// editors configure inverse search) applies -inverse-search, -bg-color, ... to
// the running instance, which saves them. With no file, it opens no window.
//
// Ported from the gaoqiangks/sumatrapdf fork (1fcb924e62).
//
// Uses a scratch -appdata dir and no -for-testing, because -for-testing doesn't save.

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { EXE, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { FRAME_CLASS, killAndWait, launchControlled } from "./win-automation.ts";
import { enumWindows, getClassName, getWindowPid, isWindowVisible, sendCopyDataW, sleep } from "./winapi.ts";

const kCopyDataDdeW = 0x44646557;
const PDF = resolve("ext/a-zlib/zlib.3.pdf");
const APPDATA = tmpPath("reuse-instance-settings-flags-appdata");
const SETTINGS = join(APPDATA, "SumatraPDF-settings.txt");
const INVERSE = `myeditor.exe -g "%f:%l"`;

function visibleFrames(pid: number): number {
  let n = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && getClassName(hwnd) === FRAME_CLASS && isWindowVisible(hwnd)) {
      n++;
    }
    return true;
  });
  return n;
}

export async function testit(): Promise<void> {
  rmSync(APPDATA, { recursive: true, force: true });
  mkdirSync(APPDATA, { recursive: true });
  writeFileSync(SETTINGS, "UiLanguage = en\nCheckForUpdates = false\nReuseInstance = false\n", "utf8");

  const { proc, client, frame } = await launchControlled(["-appdata", APPDATA, PDF], { saveSettings: true });
  try {
    await client.waitForRenderIdle(30000);

    const launcher = Bun.spawn([
      EXE,
      "-reuse-instance",
      "-appdata",
      APPDATA,
      "-inverse-search",
      INVERSE,
      "-bg-color",
      "#123456",
    ]);
    await launcher.exited;

    // the settings must come from the running instance: the launcher doesn't save
    sendCopyDataW(frame, kCopyDataDdeW, "[CmdDebugSaveSettings]");
    const want = [`InverseSearchCmdLine = ${INVERSE}`, "MainWindowBackground = #123456"];
    await pollUntil(
      () => readFileSync(SETTINGS, "utf8"),
      (s) => want.every((w) => s.includes(w)),
      {
        timeoutMs: 5000 * SLOW_BUILD_FACTOR,
        error: (s) => `reuse-instance-settings-flags: settings lack ${JSON.stringify(want)}:\n${s}`,
      },
    );

    // option-only launch: no [NewWindow]
    await sleep(500);
    const n = visibleFrames(proc.pid);
    if (n !== 1) {
      throw new Error(`reuse-instance-settings-flags: ${n} windows after an option-only launch, want 1`);
    }
  } finally {
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
