// #6706: F4 in the find box. orig translates accelerators before the combo sees
// a key, so F4 bound in Shortcuts runs its command; only an unbound F4 drops
// the find history list. ng's combo took F4 first, so the shortcut never ran.
//
// ng only: orig's find box is a win32 combo, and posted keys can't show the
// accelerator ordering there.
//
// Run: bun tests/find-f4-shortcut.ts -ng

import { copyFileSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { ROOT, cmdId, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, ngFind, sendCommand, waitFindOpen } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

const VK_F4 = 0x73;

async function pollFor(what: string, read: () => Promise<string>, want: RegExp): Promise<string> {
  const deadline = Date.now() + 4000 * SLOW_BUILD_FACTOR;
  let last = "";
  for (;;) {
    last = await read();
    if (want.test(last)) {
      return last;
    }
    if (Date.now() > deadline) {
      throw new Error(`find-f4-shortcut: ${what}: want ${want}, got '${last.trim()}'`);
    }
    await sleep(50);
  }
}

async function currentTab(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestCurrentTab, []))[1] ?? "");
}

async function findState(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestFindUiState, ["state"]))[1] ?? "");
}

async function pressF4(client: ControlClient): Promise<void> {
  const res = String((await client.request(ControlCommand.TestInput, ["key", VK_F4, 0]))[1] ?? "");
  if (!res.startsWith("OK")) {
    throw new Error(`find-f4-shortcut: F4: ${res}`);
  }
}

// F4 with the find box focused; bound: the shortcut runs, else the history drops
async function run(dir: string, bound: boolean): Promise<void> {
  const appdata = join(dir, bound ? "bound" : "unbound");
  mkdirSync(appdata, { recursive: true });
  const shortcuts = bound ? "Shortcuts [\n    [\n        Cmd = CmdGoToNextPage\n        Key = F4\n    ]\n]\n" : "";
  writeFileSync(join(appdata, "SumatraPDF-settings.txt"), `UiLanguage = en\nCheckForUpdates = false\n${shortcuts}`);
  const pdf = join(dir, "doc.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.waitForRenderIdle();
    sendCommand(frame, cmdId("CmdFindFirst"));
    await waitFindOpen(client);
    // a search, so the history has a row to drop; it may move the page
    await ngFind(client, "set", "deflate");
    await ngFind(client, "enter");
    await sleep(500);
    const before = Number(/page=(\d+)/.exec(await currentTab(client))?.[1] ?? 0);
    await pressF4(client);
    if (bound) {
      const next = new RegExp(`page=${before + 1}\\b`);
      await pollFor("bound F4 did not run CmdGoToNextPage", () => currentTab(client), next);
      const st = await findState(client);
      if (/historyOpen=1/.test(st)) {
        throw new Error(`find-f4-shortcut: bound F4 also dropped the history: ${st.trim()}`);
      }
    } else {
      await pollFor("unbound F4 did not drop the history", () => findState(client), /historyOpen=1/);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!USE_NG) {
    console.log("find-f4-shortcut: skipped (ng only)");
    return;
  }
  const dir = tmpPath("find-f4-shortcut");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  copyFileSync(join(ROOT, "ext", "a-zlib", "zlib.3.pdf"), join(dir, "doc.pdf"));
  await run(dir, true);
  await run(dir, false);
  console.log("find-f4-shortcut: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
