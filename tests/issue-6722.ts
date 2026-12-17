// #6722: F3 bound in Shortcuts to another command. Both find UIs handled F3
// themselves, as Find Next, before the shortcut could run: the compact bar of
// orig and the floating window of both apps.
//
// Run: bun tests/issue-6722.ts [--no-build] [-ng]

import { writeFileSync } from "node:fs";
import { type ControlClient, ControlCommand } from "./control.ts";
import { makeLinesPdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, ngFind, pressKey } from "./win-automation.ts";
import { enumChildWindows, enumWindows, getClassName, getWindowPid, isWindowVisible } from "./winapi.ts";

const name = "issue-6722";
const VK_F3 = 0x72;

// the page the found match is on; a page has one
async function waitHitPage(client: ControlClient, want: number, what: string): Promise<void> {
  await pollUntil(
    () => ngFind(client, "state"),
    (st) => new RegExp(`hitPage=${want} busy=0`).test(st),
    { timeoutMs: 5000 * SLOW_BUILD_FACTOR, error: (st) => `${name}: ${what}: want hitPage=${want}, got ${st.trim()}` },
  );
}

// orig: the visible find edit, in a popup of its own
function findEditHwnd(pid: number, frame: number): number {
  let edit = 0;
  enumWindows((top) => {
    if (top === frame || getWindowPid(top) !== pid || !isWindowVisible(top)) {
      return true;
    }
    enumChildWindows(top, (hwnd) => {
      if (!edit && getClassName(hwnd) === "Edit" && isWindowVisible(hwnd)) {
        edit = hwnd;
      }
      return true;
    });
    return true;
  });
  return edit;
}

async function pressF3(pid: number, client: ControlClient, frame: number, floating: boolean): Promise<void> {
  if (!USE_NG) {
    const edit = findEditHwnd(pid, frame);
    if (!edit) {
      throw new Error(`${name}: no find edit`);
    }
    await pressKey(edit, VK_F3);
    return;
  }
  const res = floating
    ? await client.request(ControlCommand.TestToolWindow, ["input", "find", "key", VK_F3, 0, 0, 0])
    : await client.request(ControlCommand.TestInput, ["key", VK_F3, 0]);
  if (!String(res[1] ?? "").startsWith("OK")) {
    throw new Error(`${name}: F3: ${String(res[1] ?? "")}`);
  }
}

async function run(pdf: string, floating: boolean, bound: boolean): Promise<void> {
  const what = `${floating ? "floating" : "compact"} ${bound ? "bound" : "default"} F3`;
  const shortcuts = bound ? "Shortcuts [\n\t[\n\t\tCmd = CmdFindPrev\n\t\tKey = F3\n\t]\n]\n" : "";
  const appdata = writeAppdata(
    `${name}-${floating}-${bound}`,
    `UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\nSearchUIFloating = ${floating}\n${shortcuts}`,
  );
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, "-search", "word", pdf]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    await waitHitPage(client, 1, `${what}: the search`);
    const ui = floating ? /floating=1/ : /compact=1/;
    const st = await ngFind(client, "state");
    if (!ui.test(st)) {
      throw new Error(`${name}: ${what}: wrong find UI: ${st.trim()}`);
    }
    await pressF3(proc.pid!, client, frame, floating);
    // the match before the first one is the last
    await waitHitPage(client, bound ? 4 : 2, what);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const pdf = tmpPath(`${name}.pdf`);
  writeFileSync(pdf, makeLinesPdf(["word", "word", "word", "word"]));
  const failed: string[] = [];
  for (const floating of [true, false]) {
    for (const bound of [true, false]) {
      await run(pdf, floating, bound).catch((e) => failed.push(String(e.message)));
    }
  }
  if (failed.length) {
    throw new Error(failed.join("\n"));
  }
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
