// Ctrl+double-click adds the word to the text selection instead of replacing
// it: double-click "beta", Ctrl+double-click "delta" and both are selected
// (copied as two lines). The double-click's first click is a Ctrl+click,
// which starts a rectangle selection and dropped the text selection.
//
// Run: bun tests/ctrl-double-click-add-word.ts [-ng] [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { makeTextPdf, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

const name = "ctrl-double-click-add-word";

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(join(dir, "appdata"), { recursive: true });
  const pdf = join(dir, "words.pdf");
  writeFileSync(pdf, makeTextPdf("alpha beta gamma delta"));
  writeFileSync(
    join(dir, "appdata", "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n",
  );
  const { proc, client } = await launchControlled(["-appdata", join(dir, "appdata"), pdf]);
  try {
    await client.waitForRenderIdle();
    const deadline = Date.now() + 10_000 * SLOW_BUILD_FACTOR;
    let res = await client.request(ControlCommand.TestCtrlDoubleClickWords, ["beta", "delta"]);
    while (res[0] === 2 && Date.now() < deadline) {
      await sleep(100);
      res = await client.request(ControlCommand.TestCtrlDoubleClickWords, ["beta", "delta"]);
    }
    const out = String(res[1] ?? "").trim();
    if (res[0] !== 0 || out !== "ranges=2 text=beta|delta") {
      throw new Error(`${name}: expected both words selected, got (${res[0]}) ${out}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
