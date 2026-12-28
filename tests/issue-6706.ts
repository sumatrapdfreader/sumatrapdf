// #6706: letters typed into the docked find box also ran their shortcuts
// ("n" turned the page). ShellView::OnCmd passes a key a focused text field
// types on, and the app-level fallback (OnCmdOutsideShell) ran it anyway.
//
// ng only: orig's find box is a win32 combo that keeps its keys.
//
// Run: bun tests/issue-6706.ts -ng

import { copyFileSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { ROOT, cmdId, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, sendCommand, waitFindOpen } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

const VK_N = 0x4e;

async function currentTab(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestCurrentTab, []))[1] ?? "");
}

async function findState(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestFindUiState, []))[1] ?? "");
}

async function typeN(client: ControlClient): Promise<void> {
  for (const args of [
    ["key", VK_N, 0],
    ["char", "n".charCodeAt(0)],
  ]) {
    const res = String((await client.request(ControlCommand.TestInput, args))[1] ?? "");
    if (!res.startsWith("OK")) {
      throw new Error(`issue-6706: ${args[0]}: ${res}`);
    }
  }
}

export async function testit(): Promise<void> {
  if (!USE_NG) {
    console.log("issue-6706: skipped (ng only)");
    return;
  }
  const dir = tmpPath("issue-6706");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "doc.pdf");
  copyFileSync(join(ROOT, "ext", "a-zlib", "zlib.3.pdf"), pdf);
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    "UiLanguage = en\nCheckForUpdates = false\nSearchUIFloating = false\n",
  );
  const { proc, client, frame } = await launchControlled(["-appdata", dir, pdf]);
  try {
    await client.waitForRenderIdle();
    sendCommand(frame, cmdId("CmdFindFirst"));
    await waitFindOpen(client);
    // the bar is open before its box has the keyboard: under load an 'n'
    // typed then went to the document and turned the page
    const focusDeadline = Date.now() + 4000 * SLOW_BUILD_FACTOR;
    while (!/focused=1/.test(await findState(client))) {
      if (Date.now() > focusDeadline) {
        throw new Error(`issue-6706: find box not focused: ${(await findState(client)).trim()}`);
      }
      await sleep(50);
    }
    await typeN(client);
    await typeN(client);
    const deadline = Date.now() + 4000 * SLOW_BUILD_FACTOR;
    let st = await findState(client);
    while (!/text=nn\b/.test(st) && Date.now() < deadline) {
      await sleep(50);
      st = await findState(client);
    }
    if (!/text=nn\b/.test(st)) {
      throw new Error(`issue-6706: find box text: want 'nn', got '${st.trim()}'`);
    }
    // a wrongly run CmdGoToNextPage would have landed by now
    await sleep(300);
    const tab = await currentTab(client);
    if (!/page=1\b/.test(tab)) {
      throw new Error(`issue-6706: typing 'n' in the find box ran a shortcut: ${tab.trim()}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("issue-6706: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
