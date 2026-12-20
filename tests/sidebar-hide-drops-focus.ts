// ng: Esc in the bookmarks tree puts the keyboard in its search field (as
// orig does). Hiding Bookmarks then left that field focused though it was no
// longer drawn, and it swallowed the document's keys: End, the arrows and Home
// did nothing. Hiding a panel must give the keyboard back to the document, as
// orig's SetSidebarVisibility does. Found through selection-font-bbox failing
// after issue-1841 in the suite's shared process.
//
// Run: bun tests/sidebar-hide-drops-focus.ts [--no-build] -ng

import { writeFileSync } from "node:fs";
import { ControlClient, ControlCommand } from "./control.ts";
import { makeBookmarkedPdf } from "./toc-tree-sent-click.ts";
import { cmdId, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, ngKey, sendCommandSync } from "./win-automation.ts";

const name = "sidebar-hide-drops-focus";
const VK_END = 0x23;
const VK_ESCAPE = 0x1b;

// "focusId=<n> textFocused=<0|1> textLabel=<label> ..." from ng's dump
async function focusState(client: ControlClient): Promise<string> {
  const raw = String((await client.request(ControlCommand.TestSelectTextKeyboard, []))[1] ?? "");
  return /focusId=.*/.exec(raw)?.[0] ?? raw;
}

export async function testit(): Promise<void> {
  if (!USE_NG) {
    console.log(`SKIP ${name}: ng only (run with -ng)`);
    return;
  }
  const pdfPath = tmpPath(`${name}.pdf`);
  writeFileSync(pdfPath, makeBookmarkedPdf());

  const { proc, client, frame } = await launchControlled(["-view", "single page", "-zoom", "fitpage", pdfPath]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    const focused = await client.request(ControlCommand.TestUiState, ["focus"]);
    if (String(focused[1] ?? "") !== "ok") {
      throw new Error(`${name}: bookmarks tree not focused (${String(focused[1] ?? "")})`);
    }
    await ngKey(client, VK_ESCAPE);
    await pollUntil(
      () => focusState(client),
      (s) => /textFocused=1 textLabel=Search Bookmarks/.test(s),
      { error: (s) => `${name}: Esc in the tree did not focus the search field: ${s}` },
    );

    sendCommandSync(frame, cmdId("CmdToggleBookmarks"));
    const after = await focusState(client);
    if (!/textFocused=0/.test(after)) {
      throw new Error(`${name}: the hidden search field kept the keyboard: ${after}`);
    }
    // End reaches the document: it goes to the last page
    const { pageCount } = await client.chapterInfo();
    await ngKey(client, VK_END);
    await pollUntil(
      async () => (await client.chapterInfo()).page,
      (page) => page === pageCount,
      { error: (page) => `${name}: End left the document on page ${page}, want ${pageCount}` },
    );
    console.log(`${name}: OK`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
