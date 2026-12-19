// The home page's file menu has Open Another Copy when that file is open in
// the window already: it opens one more tab of it, where Open Document would
// switch to the open one. For a file that isn't open it isn't offered.
//
// Run: bun tests/open-another-copy.ts [-ng] [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { cmdId, makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const name = "open-another-copy";

// the menu of the home page's first entry, one row per item
async function homeMenu(client: ControlClient, invoke = ""): Promise<string> {
  const res = await client.request(ControlCommand.TestContextMenuAt, [0, 0, invoke]);
  return String(res[1] ?? "");
}

// rows are "idx\tkind\tcmd\tdisabled\tchecked\ttitle\taccel", cmd by name
function hasCmd(rows: string, cmd: string): boolean {
  return rows.split("\n").some((r) => r.split("\t")[2] === cmd);
}

async function tabCount(client: ControlClient): Promise<number> {
  if (USE_NG) {
    // ng has no TestSelectTab
    const s = String((await client.request(ControlCommand.TestUiState, []))[1] ?? "");
    return +(/\btabs=(\d+)/.exec(s)?.[1] ?? -1);
  }
  return (await client.selectTab(-1)).count;
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "doc.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    "CheckForUpdates = false\nRestoreSession = false\nUseTabs = true\nShowStartPage = true\n",
  );
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.waitForRenderIdle();
    sendCommandSync(frame, cmdId("CmdGoToHomePage"));
    let rows = await pollUntil(
      () => homeMenu(client),
      (r) => hasCmd(r, "CmdOpenSelectedDocument"),
      { error: `${name}: no menu for the home page's file` },
    );
    if (!hasCmd(rows, "CmdOpenSelectedDocumentNewCopy")) {
      throw new Error(`${name}: the open file has no Open Another Copy:\n${rows}`);
    }
    const before = await tabCount(client);
    await homeMenu(client, "CmdOpenSelectedDocumentNewCopy");
    await pollUntil(
      () => tabCount(client),
      (n) => n === before + 1,
      { error: `${name}: Open Another Copy didn't add a tab (had ${before})` },
    );
    await client.waitForRenderIdle();
    const cur = String((await client.request(ControlCommand.TestCurrentTab, []))[1] ?? "");
    if (!cur.toLowerCase().includes("doc.pdf")) {
      throw new Error(`${name}: the new tab shows '${cur}'`);
    }

    // close both copies: the file is only in the history now
    for (let i = 0; i < 2; i++) {
      sendCommandSync(frame, cmdId("CmdClose"));
    }
    sendCommandSync(frame, cmdId("CmdGoToHomePage"));
    rows = await pollUntil(
      () => homeMenu(client),
      (r) => hasCmd(r, "CmdOpenSelectedDocument"),
      { error: `${name}: no menu for the closed file` },
    );
    if (hasCmd(rows, "CmdOpenSelectedDocumentNewCopy")) {
      throw new Error(`${name}: a file that isn't open has Open Another Copy:\n${rows}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
