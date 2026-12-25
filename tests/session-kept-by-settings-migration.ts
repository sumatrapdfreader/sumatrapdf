// Loading settings that need a migration saves them before the first window
// exists. That save rebuilt the session from no windows, so the first start
// after an upgrade lost the session.
//
// Run: bun tests/session-kept-by-settings-migration.ts [--no-build] [-ng]
import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { makeBlankPdf, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

const name = "session-kept-by-settings-migration";

// Both obsolete keys should be removed during the same startup migration.
function seedSettings(path: string, pdf: string): void {
  writeFileSync(
    path,
    `UiLanguage = en
CheckForUpdates = false
RestoreSession = true
RememberOpenedFiles = true
ReuseInstance = false
UseTabs = true
ShowMenubarWithTabs = false
SidebarOnRight = true
SessionData [
  [
    TabStates [
      [
        FilePath = ${pdf}
        DisplayMode = automatic
        PageNo = 1
        Zoom = fit page
        Rotation = 0
        ScrollPos = -1 -1
        ShowToc = false
      ]
    ]
    TabIndex = 1
    WindowState = 1
    WindowPos = 100 100 800 600
  ]
]
`,
  );
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "session.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  const settings = join(dir, "SumatraPDF-settings.txt");
  seedSettings(settings, pdf);
  const logPath = join(dir, "restore.log");

  const { proc, client } = await launchControlled(["-appdata", dir, "-log-to-file", logPath], { saveSettings: true });
  try {
    await client.waitForRenderIdle(30000);
    await client.quit();
  } catch (e) {
    await killAndWait(proc);
    throw e;
  }
  const exitCode = await proc.exited;
  if (exitCode !== 0) {
    throw new Error(`${name}: exit code ${exitCode}, want 0`);
  }

  const text = readFileSync(settings, "utf8");
  if (
    text.includes("ShowMenubarWithTabs") ||
    text.includes("SidebarOnRight") ||
    !text.includes("SidebarOnOppositeSide = true")
  ) {
    throw new Error(`${name}: the settings were not migrated`);
  }
  const session = text.slice(text.indexOf("SessionData ["));
  if (!session.includes(`FilePath = ${pdf}`)) {
    throw new Error(`${name}: the session was lost`);
  }
  // kept in the file is not enough: the tab must have been reopened
  const log = readFileSync(logPath, "utf8");
  if (!/RestoreTabOnStartup: |RestoreSession: restored 1 tabs/.test(log)) {
    throw new Error(`${name}: the session was not restored`);
  }
  rmSync(dir, { recursive: true, force: true });
}

if (import.meta.main) {
  await runStandalone(testit);
}
