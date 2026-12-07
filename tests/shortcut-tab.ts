// Tab bound in Shortcuts must run its command, not move the keyboard focus.
// ng cycled the focus (document, toolbar page box, sidebar) before looking at
// the keymap, so a Tab shortcut never ran; orig checks shortcuts first.
//
// Run: bun tests/shortcut-tab.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ROOT, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { isIconic } from "./winapi.ts";
import { findCanvas, killAndWait, launchControlled, pressTab } from "./win-automation.ts";

const kTag = "shortcut-tab";

const kSettings = `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
Shortcuts [
    [
        Cmd = CmdMinimizeWindow
        Key = Tab
    ]
]
`;

export async function testit(): Promise<void> {
  const appdata = tmpPath(kTag);
  rmSync(appdata, { recursive: true, force: true });
  mkdirSync(appdata, { recursive: true });
  writeFileSync(join(appdata, "SumatraPDF-settings.txt"), kSettings);
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");

  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.waitForRenderIdle();
    await pressTab(findCanvas(frame));
    await pollUntil(
      () => isIconic(frame),
      (iconic) => iconic,
      { timeoutMs: 5000, error: `${kTag}: Tab bound to CmdMinimizeWindow didn't run it` },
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
