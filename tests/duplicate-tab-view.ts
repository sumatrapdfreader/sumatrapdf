// Duplicate Tab (CmdDuplicateInNewTab) copies the tab's view, right-to-left
// included: the new tab must not take DisplayR2L from the file history when
// it was toggled in this session.
//
// Run: bun tests/duplicate-tab-view.ts [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { assemblePdf, cmdId, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import { sleep } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

async function waitState(
  client: ControlClient,
  what: string,
  pred: (ui: string, r2l: string) => boolean,
): Promise<string> {
  const deadline = Date.now() + 5_000 * SLOW_BUILD_FACTOR;
  let ui = "";
  let r2l = "";
  for (;;) {
    ui = String((await client.request(ControlCommand.TestTabWidths, []))[1] ?? "");
    r2l = String((await client.request(ControlCommand.TestDisplayMode, ["r2l"]))[1] ?? "");
    if (pred(ui, r2l)) {
      return r2l;
    }
    if (Date.now() > deadline) {
      throw new Error(`duplicate-tab-view: ${what}\n${r2l}\n${ui}`);
    }
    await sleep(50);
  }
}

// TestTabWidths: one "dx=" line per tab
function tabCount(tabs: string): number {
  return (tabs.match(/^dx=/gm) ?? []).length;
}

export async function testit(): Promise<void> {
  if (USE_NG) {
    // ng duplicates through its own path
    return;
  }
  const dir = tmpPath("duplicate-tab-view");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "two-pages.pdf");
  writeFileSync(
    pdf,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    ]),
    "latin1",
  );
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  // history says right-to-left; the session turns it off before duplicating
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
RememberOpenedFiles = true
RememberStatePerDocument = true
FileStates [
    [
        FilePath = ${pdf}
        UseDefaultState = false
        DisplayMode = facing
        DisplayR2L = true
    ]
]
`,
  );

  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    await waitState(client, "history's right-to-left not applied", (_ui, r2l) => /OK r2l=1/.test(r2l));
    sendCommandSync(frame, cmdId("CmdToggleMangaMode"));
    await waitState(client, "Toggle Manga Mode did not turn right-to-left off", (_ui, r2l) => /OK r2l=0/.test(r2l));

    const before = tabCount(String((await client.request(ControlCommand.TestTabWidths, []))[1] ?? ""));
    sendCommandSync(frame, cmdId("CmdDuplicateInNewTab"));
    await waitState(client, "Duplicate Tab did not open a tab", (ui) => tabCount(ui) === before + 1);
    await client.waitForRenderIdle();
    const r2l = await waitState(client, "state never readable", (_ui, r) => /OK r2l=\d/.test(r));
    if (!/OK r2l=0/.test(r2l)) {
      throw new Error(`duplicate-tab-view: the duplicate is right-to-left again (from history)\n${r2l}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("duplicate-tab-view: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
