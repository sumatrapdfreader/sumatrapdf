// Debug report `!gPluginMode` in MainWindow::IsDocLoaded (crashes 2026-12-25-01-23-c4d4, 2026-12-25-05-53-563a).
//
// Selecting a tab that isn't loaded yet while Edit Page Content is on: the tab
// bar has already selected the new tab when LoadModelIntoTab leaves content
// edit, and the toolbar update it triggers sees win->ctrl still set to the
// outgoing document while CurrentTab() has none.
//
// Uses a scratch -appdata dir and no -for-testing, so the session is restored.
// Without -for-testing a debug report does not end the process, it only writes
// the report to stderr, so the test checks stderr.

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, takeStderr } from "./win-automation.ts";

const FIRST_PDF = resolve("tests/issue-1189.pdf");
const SECOND_PDF = resolve("tests/issue-3219.pdf");

const APPDATA = tmpPath("switch-tab-during-content-edit-appdata");

function seedSettings(): void {
  rmSync(APPDATA, { recursive: true, force: true });
  mkdirSync(APPDATA, { recursive: true });
  const tabState = (path: string) => `      [
        FilePath = ${path}
        DisplayMode = single page
        PageNo = 1
        Zoom = fit page
        Rotation = 0
        ScrollPos = -1 -1
        ShowToc = false
      ]`;
  const seed = `UiLanguage = en
CheckForUpdates = false
RestoreSession = true
LazyLoading = false
UseTabs = true
RememberOpenedFiles = true
RememberStatePerDocument = true
ReuseInstance = false
SessionData [
  [
    TabStates [
${tabState(FIRST_PDF)}
${tabState(SECOND_PDF)}
    ]
    TabIndex = 2
    WindowState = 1
    WindowPos = 100 100 800 600
  ]
]
`;
  writeFileSync(join(APPDATA, "SumatraPDF-settings.txt"), seed, "utf8");
}

async function currentPath(client: ControlClient): Promise<string> {
  const res = await client.request(ControlCommand.TestCurrentTab, []);
  const raw = String(res[1] ?? "").trim();
  const m = /^path=(.+?) page=/.exec(raw);
  if (res[0] !== 0 || !m) {
    throw new Error(`switch-tab-during-content-edit: could not read current tab: ${raw}`);
  }
  return resolve(m[1]!);
}

async function contentEdit(client: ControlClient, ...args: string[]): Promise<string> {
  const res = await client.request(ControlCommand.TestContentEdit, args);
  const raw = String(res[1] ?? "").trim();
  if (res[0] !== 0) {
    throw new Error(`switch-tab-during-content-edit: content edit ${args.join(" ")} failed: ${raw}`);
  }
  return raw;
}

async function invokeCommand(client: ControlClient, command: string): Promise<void> {
  const [code, detail] = await client.request(ControlCommand.TestInvokeCommand, [command]);
  if (code !== 0) {
    throw new Error(`switch-tab-during-content-edit: ${command} failed: ${detail}`);
  }
}

export async function testit(): Promise<void> {
  seedSettings();
  const { proc, client } = await launchControlled(["-appdata", APPDATA], { saveSettings: true });
  try {
    await client.waitForSessionRestored(30000);
    await client.waitForRenderIdle(30000);

    // the first tab gets its document only when it is selected
    const path = await currentPath(client);
    if (path !== SECOND_PDF) {
      throw new Error(`switch-tab-during-content-edit: selected ${path}, want ${SECOND_PDF}`);
    }

    await contentEdit(client, "mode", "on");
    await pollUntil(
      () => contentEdit(client, "state"),
      (state) => state.includes("on=1"),
      {
        timeoutMs: 5000 * SLOW_BUILD_FACTOR,
        error: (state) => `switch-tab-during-content-edit: content edit did not start: ${state}`,
      },
    );

    await invokeCommand(client, "CmdPrevTab");
    await pollUntil(
      () => currentPath(client),
      (path) => path === FIRST_PDF,
      {
        timeoutMs: 5000 * SLOW_BUILD_FACTOR,
        error: (path) => `switch-tab-during-content-edit: selected ${path}, want ${FIRST_PDF}`,
      },
    );
    await client.waitForRenderIdle(30000);

    await client.quit();
  } catch (e) {
    await killAndWait(proc);
    throw e;
  }
  try {
    const exitCode = await proc.exited;
    const stderr = await takeStderr(proc);
    if (stderr.includes("MainWindow.cpp") || stderr.includes("IsDocLoaded")) {
      throw new Error(`switch-tab-during-content-edit: debug report fired:\n${stderr}`);
    }
    if (exitCode !== 0) {
      throw new Error(`switch-tab-during-content-edit: exit code ${exitCode}, want 0`);
    }
  } finally {
    rmSync(APPDATA, { recursive: true, force: true });
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
