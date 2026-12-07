// A shortcut added to the settings file while SumatraPDF runs must work after
// the reload, without a restart. ng bound its keymap once, at startup, so a
// reloaded Shortcuts section did nothing until the next start.
//
// Run: bun tests/shortcuts-reload.ts [--no-build] [-ng]

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ROOT, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { isIconic, sleep } from "./winapi.ts";
import { findCanvas, killAndWait, launchControlled, pressKey } from "./win-automation.ts";

const kTag = "shortcuts-reload";
// no default binding, and goes through the keymap (a typed character may not)
const VK_F13 = 0x7c;

function settingsText(withShortcut: boolean): string {
  let s = "UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\n";
  if (withShortcut) {
    s += "Shortcuts [\n    [\n        Cmd = CmdMinimizeWindow\n        Key = F13\n    ]\n]\n";
  }
  return s;
}

function loadCount(logPath: string): number {
  try {
    return readFileSync(logPath, "utf8").split("LoadSettings(").length - 1;
  } catch {
    return 0;
  }
}

export async function testit(): Promise<void> {
  const appdata = tmpPath(kTag);
  rmSync(appdata, { recursive: true, force: true });
  mkdirSync(appdata, { recursive: true });
  const settingsPath = join(appdata, "SumatraPDF-settings.txt");
  const logPath = join(appdata, "log.txt");
  writeFileSync(settingsPath, settingsText(false));
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");

  const { proc, client, frame } = await launchControlled(["-appdata", appdata, "-log-to-file", logPath, pdf]);
  try {
    await client.waitForRenderIdle();
    const before = loadCount(logPath);
    writeFileSync(settingsPath, settingsText(true));
    await pollUntil(
      () => loadCount(logPath),
      (n) => n > before,
      { error: `${kTag}: the settings file was never reloaded` },
    );
    // the reload's window updates run after LoadSettings() is logged
    await client.waitForRenderIdle();
    await sleep(200);

    await pressKey(findCanvas(frame), VK_F13);
    await pollUntil(
      () => isIconic(frame),
      (iconic) => iconic,
      { timeoutMs: 5000, error: `${kTag}: F13 added to Shortcuts by a reload didn't run CmdMinimizeWindow` },
    );
  } finally {
    client.close();
    await killAndWait(proc);
    rmSync(appdata, { recursive: true, force: true });
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
