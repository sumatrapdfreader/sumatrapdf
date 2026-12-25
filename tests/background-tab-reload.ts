// File changes reload the active tab and reload a background tab when selected.
// The toolbar's page field shows the current page after a reload.
//
// Run: bun tests/background-tab-reload.ts [--no-build] [-ng]

import { copyFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { cmdId, makePdf, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { findCanvas, killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";
import { findVisibleChildWindow, getControlText, getScrollInfo, sleep } from "./winapi.ts";

async function currentTab(client: ControlClient): Promise<string> {
  const res = await client.request(ControlCommand.TestCurrentTab, []);
  return String(res[1] ?? "");
}

async function cmd(client: ControlClient, name: string): Promise<void> {
  await client.request(ControlCommand.TestInvokeCommand, [name]);
}

async function waitForLastPage(client: ControlClient, path: string, page: number): Promise<void> {
  const deadline = Date.now() + 5000;
  for (;;) {
    await cmd(client, "CmdGoToLastPage");
    const tab = (await currentTab(client)).trimEnd();
    if (tab.includes(path) && tab.endsWith(` page=${page}`)) {
      return;
    }
    if (Date.now() > deadline) {
      throw new Error(`background-tab-reload: expected ${path} to reload to ${page} pages (${tab})`);
    }
    await sleep(100);
  }
}

async function checkToolbarPage(client: ControlClient, frame: number, expected: number): Promise<void> {
  await client.waitForRenderIdle();
  const { page } = await client.chapterInfo();
  const toolbar = findVisibleChildWindow(frame, "SUMATRA_VIRT_TOOLBAR");
  const edit = toolbar && findVisibleChildWindow(toolbar, "Edit");
  const text = edit ? getControlText(edit) : "missing";
  if (page !== expected || text !== String(page)) {
    throw new Error(`background-tab-reload: expected page ${expected}, got page=${page} toolbar=${text}`);
  }
}

// b.pdf is on its last page, 6, and was replaced with a 9 page file
async function checkToolbarAfterReload(client: ControlClient, frame: number): Promise<void> {
  // going to a page would fix a stale page field, so only watch the reload
  await pollUntil(
    () => client.chapterInfo(),
    (state) => state.pageCount === 9,
    { error: "background-tab-reload: b.pdf did not reload" },
  );
  await checkToolbarPage(client, frame, 6);

  // the top quarter shows the end of page 7, which the saved scroll position
  // is relative to, but page 8 fills most of the window
  const scroll = getScrollInfo(findCanvas(frame));
  const target = Math.round(((scroll.max + 1) * 7) / 9 - scroll.page / 4);
  await client.request(ControlCommand.TestScrollState, ["touchpad", 0, target - scroll.pos]);
  const [, state] = await client.request(ControlCommand.TestScrollState, []);
  if (!/page=7 .*visible=2/.test(String(state))) {
    throw new Error(`background-tab-reload: expected the break between pages 7 and 8, got ${state}`);
  }
  await checkToolbarPage(client, frame, 8);
  sendCommandSync(frame, cmdId("CmdReloadDocument"));
  await checkToolbarPage(client, frame, 8);
}

export async function testit(): Promise<void> {
  const dir = writeAppdata(
    "background-tab-reload",
    `ReloadModifiedDocuments = true
ShowToolbar = true
ShowToc = false
DefaultDisplayMode = continuous
DefaultZoom = fit width
`,
  );
  const pdfA = join(dir, "a.pdf");
  const pdfB = join(dir, "b.pdf");
  writeFileSync(pdfA, makePdf(1, 400, 0, 0), "latin1");
  writeFileSync(pdfB, makePdf(6, 400, 0, 0), "latin1");

  const { proc, client, frame } = await launchControlled(["-appdata", dir, pdfA, pdfB]);
  try {
    await client.waitForRenderIdle();
    if (!(await currentTab(client)).includes("b.pdf")) {
      throw new Error(`background-tab-reload: b.pdf is not current: ${await currentTab(client)}`);
    }

    await waitForLastPage(client, "b.pdf", 6);
    const replacement = join(dir, "replacement.pdf");
    writeFileSync(replacement, makePdf(9, 400, 0, 0), "latin1");
    copyFileSync(replacement, pdfB);
    // ng and macOS have no native page field to read
    if (IS_WIN && !USE_NG) {
      await checkToolbarAfterReload(client, frame);
    }
    await waitForLastPage(client, "b.pdf", 9);

    // a.pdf grows to 3 pages while b.pdf is shown; let the watcher see it
    writeFileSync(pdfA, makePdf(3, 400, 0, 0), "latin1");
    await sleep(1500);

    await cmd(client, "CmdPrevTab");
    await waitForLastPage(client, "a.pdf", 3);
  } finally {
    client.close();
    await killAndWait(proc);
    rmSync(dir, { recursive: true, force: true });
  }
  console.log("background-tab-reload: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
