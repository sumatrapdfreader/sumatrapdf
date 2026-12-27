// Duplicating a tab that shows no file (Read Mode, Favorites) sent a debug
// report: the tab's menu offered it for every tab but Home, and in Read Mode so
// did the shortcut. It must do nothing, and be disabled in the menu.
//
// Run: bun tests/tab-duplicate-no-file.ts [--no-build]

import { strict as assert } from "node:assert";
import { ControlCommand, type ControlClient } from "./control.ts";
import { writeFileSync } from "node:fs";
import { cmdId, makePdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { clientToScreen, getClientRect, getPopupMenuHandle, readMenuTree } from "./winapi.ts";
import {
  findChildByClass,
  killAndWait,
  launchControlled,
  openContextMenu,
  sendCommandSync,
  waitForContextMenu,
} from "./win-automation.ts";

async function duplicateReadMode(client: ControlClient): Promise<void> {
  const invoke = (cmd: string) => client.request(ControlCommand.TestInvokeCommand, [cmd]);
  const tabs = async () => String((await client.request(ControlCommand.TestMarkdownFollowLink, ["", 0]))[1] ?? "");
  await invoke("CmdToggleReadMode");
  // the current tab has a page but no file
  await pollUntil(tabs, (s) => /current=1 pageNo=1/.test(s) && !/current=1 .*\.pdf/.test(s), {
    error: (s) => "Read Mode did not open: " + s,
  });
  await invoke("CmdDuplicateInNewWindow");
  await invoke("CmdDuplicateInNewTab");
  // a debug report ends the app
  await tabs();
  await invoke("CmdClose");
}

async function favoritesTabMenu(client: ControlClient, frame: number): Promise<void> {
  const add = await client.request(ControlCommand.TestFavoriteNav, ["add", 1]);
  assert.equal(add[0], 0, String(add[1] ?? ""));
  sendCommandSync(frame, cmdId("CmdFavoriteShowInTab"));
  // leave only the Favorites tab next to Home
  sendCommandSync(frame, cmdId("CmdPrevTab"));
  sendCommandSync(frame, cmdId("CmdClose"));

  const bar = findChildByClass(frame, "SumatraTabsCtrlClass");
  assert.ok(bar, "no tab bar");
  const cr = getClientRect(bar);
  let menu = 0;
  for (let x = 40; x < cr.right && !menu; x += 80) {
    const pt = clientToScreen(bar, x, Math.floor(cr.bottom / 2));
    openContextMenu(bar, pt.x, pt.y);
    menu = await waitForContextMenu(500);
  }
  assert.ok(menu, "tab menu did not open");
  const items = readMenuTree(getPopupMenuHandle(menu));
  const duplicate = items.find((i) => i.text.replace("&", "") === "Duplicate")?.items ?? [];
  assert.equal(duplicate.length, 2, JSON.stringify(items));
  assert.ok(
    duplicate.every((i) => i.disabled),
    "Duplicate is enabled for a tab with no file: " + JSON.stringify(duplicate),
  );
}

export async function testit(): Promise<void> {
  if (USE_NG) {
    console.log("tab-duplicate-no-file: orig only (ng's tab menu is a gpui popup)");
    return;
  }
  const pdf = tmpPath("tab-duplicate-no-file.pdf");
  writeFileSync(pdf, makePdf(2, 601, 0, 0), "latin1");
  for (const step of [duplicateReadMode, favoritesTabMenu]) {
    const { proc, client, frame } = await launchControlled([pdf]);
    try {
      await client.waitForRenderIdle();
      await step(client, frame);
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
