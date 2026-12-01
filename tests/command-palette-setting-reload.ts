// Applying a "=<name> = <value>" setting from the command palette can reload
// the document (here MarkdownUI.FontSize with a Markdown file open), which
// rebuilds the palette's rows. The palette read the setting's name from the
// freed row to go back to the settings list.
//
// Run: bun tests/command-palette-setting-reload.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient } from "./control.ts";
import { cmdId, runStandalone, tmpPath, USE_NG } from "./util.ts";
import {
  killAndWait,
  launchControlled,
  ngKey,
  paletteSetText,
  paletteState,
  sendCommand,
  waitForPalette,
  type PaletteState,
} from "./win-automation.ts";
import { postMessage, sleep, VK_RETURN, WM_KEYDOWN } from "./winapi.ts";

const kTag = "command-palette-setting-reload";
const kSetting = "MarkdownUI.FontSize";
const kWaitMs = 10000;

async function waitFor(client: ControlClient, what: string, pred: (p: PaletteState) => boolean): Promise<PaletteState> {
  const deadline = Date.now() + kWaitMs;
  for (;;) {
    const p = await paletteState(client);
    if (pred(p)) {
      return p;
    }
    if (Date.now() > deadline) {
      throw new Error(`${kTag}: ${what}; palette is ${JSON.stringify(p)}`);
    }
    await sleep(100);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath(kTag);
  rmSync(dir, { recursive: true, force: true });
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    "UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\nMarkdownUI [\n\tUseFixedPageUI = true\n]\n",
  );
  const md = join(dir, "doc.md");
  writeFileSync(md, "# Title\n\nSome text.\n");

  // saveSettings: applying a value re-reads the settings file
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, md], { saveSettings: true });
  try {
    await client.waitForRenderIdle();
    sendCommand(frame, cmdId("CmdCommandPalette"));
    const handles = await waitForPalette(client, frame);
    for (const size of ["20", "21", "22", "23"]) {
      const query = `=${kSetting} = ${size}`;
      await paletteSetText(client, handles, query);
      await waitFor(client, `'${query}' did not produce one row`, (p) => p.open && p.items === 1 && p.sel === 0);
      if (USE_NG) {
        await ngKey(client, VK_RETURN);
      } else {
        postMessage(handles.edit, WM_KEYDOWN, VK_RETURN, 0);
      }
      const what = `after setting ${size} the palette is not back at ${kSetting}`;
      await waitFor(client, what, (p) => p.open && p.queryLen === 1 && p.selText === kSetting);
    }
  } finally {
    client.close();
    await killAndWait(proc);
    rmSync(dir, { recursive: true, force: true });
  }
  console.log(`${kTag}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
