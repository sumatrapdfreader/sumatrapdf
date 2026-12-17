// The Toolbar setting (#6714): changing it in the settings file applies to open
// windows, also between show and overlay. A 3.6 settings file has only the
// ShowToolbar bools: a toolbar hidden (or shown in fullscreen) there stays so.
//
// View > Show > Toolbar is a submenu with the three modes, the current one
// checked; its commands are [CmdSetToolbarMode <mode>].
//
// A pinned toolbar takes room from the canvas, overlay and hide don't.
//
// Run: bun tests/toolbar-mode-settings.ts [--no-build] [-ng]

import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { cmdId, ROOT, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import {
  canvasBox,
  findCanvas,
  killAndWait,
  launchControlled,
  readContextMenuTree,
  readMenuBarTree,
  sendCommandSync,
} from "./win-automation.ts";
import { type MenuItem, sleep } from "./winapi.ts";

const PDF = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
const BASE = "UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\n";
const LEGACY = `${BASE}ShowToolbar = false\nFullscreen [\n\tShowToolbar = true\n]\n`;
const kMinToolbarDy = 20;

// the Toolbar submenu as "Show, Overlay*, Hide", * for a checked item
function toolbarItems(items: MenuItem[]): string {
  for (const it of items) {
    const subs = it.items ?? [];
    if (it.text.replace("&", "") === "Toolbar") {
      return subs.map((s) => s.text + (s.checked ? "*" : "")).join(", ");
    }
    const found = toolbarItems(subs);
    if (found) {
      return found;
    }
  }
  return "";
}

async function toolbarMenu(client: ControlClient, frame: number): Promise<string> {
  if (!USE_NG) {
    return toolbarItems(await readContextMenuTree(findCanvas(frame)));
  }
  // TestMainMenu: path, kind, cmd, disabled, checked, title, accel
  const raw = String((await client.request(ControlCommand.TestMainMenu, []))[1] ?? "");
  const rows = raw.split("\n").map((line) => line.split("\t"));
  const modes = rows.filter((c) => c[1] === "I" && ["Show", "Overlay", "Hide"].includes(c[5] ?? ""));
  return modes.map((c) => c[5] + (c[4] === "1" ? "*" : "")).join(", ");
}

export async function testit(): Promise<void> {
  const dir = writeAppdata("toolbar-mode-settings", LEGACY);
  const settingsPath = join(dir, "SumatraPDF-settings.txt");
  const fails: string[] = [];
  const { proc, client, frame } = await launchControlled(["-appdata", dir, PDF]);
  try {
    await client.waitForRenderIdle();
    const canvas = findCanvas(frame);
    const height = async () => (await canvasBox(client, canvas)).h;

    // the canvas height once it differs from `from` by a toolbar, else the last one seen
    const heightAfter = async (from: number): Promise<number> => {
      const deadline = Date.now() + 4000;
      let h = await height();
      while (Math.abs(h - from) < kMinToolbarDy && Date.now() < deadline) {
        await sleep(50);
        h = await height();
      }
      return h;
    };

    const legacy = await height();
    sendCommandSync(frame, cmdId("CmdToggleFullscreen"));
    const legacyFull = await heightAfter(legacy);
    writeFileSync(settingsPath, `${BASE}Toolbar = hide\nFullscreen [\n\tToolbar = hide\n]\n`);
    const hiddenFull = await heightAfter(legacyFull);
    if (hiddenFull - legacyFull < kMinToolbarDy) {
      fails.push(`Fullscreen.ShowToolbar = true: no toolbar (canvas ${legacyFull}, without toolbar ${hiddenFull})`);
    }
    sendCommandSync(frame, cmdId("CmdToggleFullscreen"));
    const hidden = await heightAfter(hiddenFull);
    if (Math.abs(hidden - legacy) >= kMinToolbarDy) {
      fails.push(`ShowToolbar = false: has a toolbar (canvas ${legacy}, without toolbar ${hidden})`);
    }

    let prev = hidden;
    let prevMode = "hide";
    for (const mode of ["show", "overlay", "show", "hide"]) {
      writeFileSync(settingsPath, `${BASE}Toolbar = ${mode}\n`);
      const h = await heightAfter(prev);
      const pinned = hidden - h >= kMinToolbarDy;
      if (pinned !== (mode === "show")) {
        fails.push(`Toolbar = ${prevMode} -> ${mode}: canvas ${h}, without toolbar ${hidden}`);
      }
      prev = h;
      prevMode = mode;
    }

    const menus: [string, string][] = [
      ["show", "Show*, Overlay, Hide"],
      ["overlay", "Show, Overlay*, Hide"],
      ["hide", "Show, Overlay, Hide*"],
    ];
    for (const [mode, want] of menus) {
      await client.request(ControlCommand.TestInvokeCommand, [`CmdSetToolbarMode ${mode}`]);
      const h = await heightAfter(mode === "hide" ? hidden - kMinToolbarDy * 2 : prev);
      if (hidden - h >= kMinToolbarDy !== (mode === "show")) {
        fails.push(`CmdSetToolbarMode ${mode}: canvas ${h}, without toolbar ${hidden}`);
      }
      prev = h;
      const got = await toolbarMenu(client, frame);
      if (got !== want) {
        fails.push(`CmdSetToolbarMode ${mode}: the menu has '${got}', want '${want}'`);
      }
    }
    if (!USE_NG) {
      // once: it is slow, and turns the menu bar off again the second time
      const got = toolbarItems((await readMenuBarTree(frame)).flat());
      if (got !== menus[2]![1]) {
        fails.push(`the menu bar has '${got}', want '${menus[2]![1]}'`);
      }
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  if (fails.length > 0) {
    throw new Error(`toolbar-mode-settings:\n  ${fails.join("\n  ")}`);
  }
  console.log("toolbar-mode-settings: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
