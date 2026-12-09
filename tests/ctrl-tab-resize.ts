// The Ctrl+Tab switcher is as tall as its list of tabs. Typing a filter that
// leaves fewer tabs shrinks it, instead of keeping its first height with an
// empty area below the last row.
//
// Run: bun tests/ctrl-tab-resize.ts [--no-build] [-ng]

import { copyFileSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { macWindows } from "./mac-control.ts";
import { IS_MAC } from "./host.ts";
import { cmdId, ROOT, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { getWindowRect, sleep, type Rect } from "./winapi.ts";
import {
  killAndWait,
  launchControlled,
  paletteSetText,
  paletteState,
  sendCommand,
  waitForPalette,
} from "./win-automation.ts";

const name = "ctrl-tab-resize";

// macOS has no palette HWND (waitForPalette returns 1, the frame): the
// switcher is the "palette" tool window
function paletteRect(palette: number): Rect {
  if (IS_MAC) {
    const w = macWindows().find((m) => m.toolName === "palette");
    if (!w) {
      throw new Error(`${name}: no palette tool window`);
    }
    return w.rect;
  }
  return getWindowRect(palette);
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n",
  );
  const files: string[] = [];
  for (const n of ["apple1", "apple2", "apple3", "berry1", "berry2", "berry3"]) {
    const f = join(dir, `${n}.pdf`);
    copyFileSync(join(ROOT, "ext", "a-zlib", "zlib.3.pdf"), f);
    files.push(f);
  }

  const { proc, client, frame } = await launchControlled(["-appdata", appdata, ...files]);
  try {
    await client.waitForRenderIdle();
    sendCommand(frame, cmdId("CmdNextTabSmart"));
    const handles = await waitForPalette(client, frame, 8_000 * SLOW_BUILD_FACTOR);
    if (!handles.palette) {
      throw new Error(`${name}: Ctrl+Tab switcher didn't open`);
    }
    let st = await paletteState(client);
    // the 6 documents and the Home tab
    if (st.items !== 7) {
      throw new Error(`${name}: want 7 tabs, got ${st.items}: ${st.raw}`);
    }
    const before = paletteRect(handles.palette);
    const dyBefore = before.bottom - before.top;

    await paletteSetText(client, handles, "@berry");
    const deadline = Date.now() + 5_000 * SLOW_BUILD_FACTOR;
    let dyAfter = dyBefore;
    for (;;) {
      st = await paletteState(client);
      const r = paletteRect(handles.palette);
      dyAfter = r.bottom - r.top;
      if (st.items === 3 && dyAfter < dyBefore) {
        if (r.top !== before.top) {
          throw new Error(`${name}: the switcher moved: top ${before.top} -> ${r.top}`);
        }
        break;
      }
      if (Date.now() > deadline) {
        throw new Error(`${name}: filtered to ${st.items} tabs, height ${dyBefore} -> ${dyAfter}`);
      }
      await sleep(50);
    }
    console.log(`${name}: 7 -> 3 tabs, height ${dyBefore} -> ${dyAfter}`);
  } finally {
    await killAndWait(proc);
  }
  console.log(`OK ${name}`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
