// ng: gpui keeps a text field focused after it stops being drawn. Ctrl+F on
// the Home tab focuses its search box; switching to a document tab hid the box
// but left it focused, and it swallowed the document's keys: End, the arrows
// and typed letters did nothing. A key now first gives the keyboard back to
// the document when the focused field was drawn and no longer is.
//
// Run: bun tests/hidden-text-field-drops-focus.ts [--no-build] -ng

import { writeFileSync } from "node:fs";
import { type ControlClient, ControlCommand } from "./control.ts";
import { makeBookmarkedPdf } from "./toc-tree-sent-click.ts";
import { cmdId, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, ngKey, sendCommandSync } from "./win-automation.ts";

const name = "hidden-text-field-drops-focus";
const VK_END = 0x23;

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
    const { count } = await client.selectTab(-1);
    if (count < 2) {
      throw new Error(`${name}: want the Home tab and the document, have ${count} tabs`);
    }
    await client.selectTab(0);
    sendCommandSync(frame, cmdId("CmdFindFirst"));
    await pollUntil(
      () => focusState(client),
      (s) => /textFocused=1 textLabel=Search/.test(s),
      { error: (s) => `${name}: Ctrl+F on the Home tab did not focus its search: ${s}` },
    );

    await client.selectTab(count - 1);
    await client.waitForRenderIdle();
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
