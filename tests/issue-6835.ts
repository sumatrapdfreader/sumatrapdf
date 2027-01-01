// The restart prompt must let the user decline elevation with the title bar
// close button or Escape. Run without -dbg-control so ng uses its native prompt.
import { dlopen } from "bun:ffi";
import { chmodSync, copyFileSync, existsSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { IS_WIN } from "./host.ts";
import { EXE, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, waitForFrame } from "./win-automation.ts";
import {
  findTopWindow,
  getWindowText,
  isWindowEnabled,
  isWindowVisible,
  postMessage,
  SC_CLOSE,
  VK_ESCAPE,
  WM_KEYDOWN,
  WM_SYSCOMMAND,
} from "./winapi.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const shell = dlopen("shell32.dll", { IsUserAnAdmin: { args: [], returns: "i32" } });
  const admin = shell.symbols.IsUserAnAdmin() !== 0;
  shell.close();
  if (admin) return; // already elevated, so the app won't ask to restart

  const dir = writeAppdata("issue-6835", "UiLanguage = en\nRestoreSession = false\nCheckForUpdates = false\n");
  const exe = join(dir, "SumatraPDF.exe");
  copyFileSync(EXE, exe);
  for (const name of ["libsumatrapdf.dll", "clang_rt.asan_dynamic-x86_64.dll"]) {
    const dll = join(dirname(EXE), name);
    if (existsSync(dll)) copyFileSync(dll, join(dir, name));
  }
  const ini = join(dir, "sumatrapdfrestrict.ini");
  writeFileSync(ini, "[Policies]\nDiskAccess = 1\n");
  chmodSync(ini, 0o444);
  try {
    for (const [msg, key, action] of [
      [WM_SYSCOMMAND, SC_CLOSE, "Close"],
      [WM_KEYDOWN, VK_ESCAPE, "Escape"],
    ] as const) {
      const proc = Bun.spawn([exe, "-for-testing", "-appdata", dir, "-configure-restricted-use"], {
        stdout: "ignore",
        stderr: "ignore",
      });
      try {
        const frame = await waitForFrame(proc.pid);
        const dialog = await pollUntil(
          () => findTopWindow(proc.pid, "#32770"),
          (h) => !!h && isWindowVisible(h) && getWindowText(h) === "Configure Restricted Use",
          { error: "Missing restart prompt" },
        );
        postMessage(dialog, msg, key, 0);
        await pollUntil(() => !isWindowVisible(dialog) && isWindowEnabled(frame), Boolean, {
          error: `${action} did not dismiss the restart prompt`,
        });
        if (!isWindowVisible(frame)) throw new Error(`${action} closed the reader`);
      } finally {
        await killAndWait(proc);
      }
    }
  } finally {
    chmodSync(ini, 0o644);
  }
}

if (import.meta.main) await runStandalone(testit);
