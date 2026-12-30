// The Open Tabs grid numbers document tabs in strip order, even when two
// entries have the same path. Filtering must still select the exact tab.
// Run: bun tests/tab-overview.ts [--no-build] [-ng]

import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { cmdId, pollUntil, ROOT, runStandalone, writeAppdata } from "./util.ts";
import { postMessage, VK_ESCAPE, VK_HOME, VK_RETURN, VK_RIGHT, WM_KEYDOWN } from "./winapi.ts";
import {
  killAndWait,
  launchControlled,
  paletteSetText,
  paletteState,
  sendCommand,
  waitForPalette,
} from "./win-automation.ts";

export async function testit(): Promise<void> {
  const appdata = writeAppdata("tab-overview", "RememberOpenedFiles = false\nRestoreSession = false\n");
  const a = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const b = join(ROOT, "tests", "issue-1189.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, a, b]);
  async function expectTab(idx: number) {
    await pollUntil(
      () => client.selectTab(),
      (t) => t.count === 4 && t.idx === idx,
      { error: (t) => `expected tab ${idx} of 4, got ${t.idx} of ${t.count}` },
    );
  }
  async function grid(rendered: number, page?: number) {
    await pollUntil(
      () => paletteState(client),
      (s) => s.open && s.thumb === 1 && s.rendered === rendered && (page == null || page === s.page),
      { error: (s) => `expected ${rendered} previews with selection ${page}: ${s.raw}` },
    );
  }
  async function close(hwnd: number, key: number) {
    postMessage(hwnd, WM_KEYDOWN, key, 0);
    await pollUntil(
      () => paletteState(client),
      (s) => !s.open,
      { error: (s) => `palette still open: ${s.raw}` },
    );
  }

  try {
    await client.waitForRenderIdle();
    await client.request(ControlCommand.TestInvokeCommand, ["CmdDuplicateInNewTab"]);
    await expectTab(3);
    await client.waitForRenderIdle();
    // Home, zlib, issue-1189, issue-1189. No history or cached covers needed.
    await client.selectTab(0);
    sendCommand(frame, cmdId("CmdTabOverview"));
    let h = await waitForPalette(client, frame);
    await grid(3);
    await paletteSetText(client, h, "@@1189");
    await grid(2);
    postMessage(h.palette, WM_KEYDOWN, VK_HOME, 0);
    postMessage(h.palette, WM_KEYDOWN, VK_RIGHT, 0);
    await grid(2, 2);
    await close(h.palette, VK_RETURN);
    await expectTab(3);

    sendCommand(frame, cmdId("CmdNavigateTabs"));
    h = await waitForPalette(client, frame);
    await paletteSetText(client, h, "@@missing");
    await grid(0);
    await paletteSetText(client, h, "@@2");
    await grid(1, 1);
    await close(h.palette, VK_RETURN);
    await expectTab(2);

    sendCommand(frame, cmdId("CmdTabOverview"));
    h = await waitForPalette(client, frame);
    await grid(3);
    await paletteSetText(client, h, "&");
    await grid(1);
    await paletteSetText(client, h, "@@zlib");
    await grid(1);
    await close(h.palette, VK_ESCAPE);
    await expectTab(2);
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("tab-overview: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
