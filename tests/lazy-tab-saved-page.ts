// With LazyLoading, a restored tab loads its document when it is selected. It
// must open at the page saved in the session: the state was dropped when the
// tab was created, so the document opened at page 1 (or at the page the file
// history had, the same one for a file open in two tabs).
//
// Run: bun tests/lazy-tab-saved-page.ts [-ng] [--no-build]

import { join } from "node:path";
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { ControlCommand, type ControlClient } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

const NAME = "lazy-tab-saved-page";
const PAGE_COUNT = 12;
const FIRST_PAGE = 3;
const SECOND_PAGE = 7;
const READY_MS = 30000;

function makePdf(): string {
  const objs = ["<< /Type /Catalog /Pages 2 0 R >>", ""];
  const kids: string[] = [];
  for (let i = 0; i < PAGE_COUNT; i++) {
    kids.push(`${objs.length + 1} 0 R`);
    objs.push("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>");
  }
  objs[1] = `<< /Type /Pages /Kids [${kids.join(" ")}] /Count ${PAGE_COUNT} >>`;
  return assemblePdf(objs);
}

function tabState(pdf: string, page: number): string {
  return `      [
        FilePath = ${pdf}
        DisplayMode = single page
        PageNo = ${page}
        Zoom = fit page
        Rotation = 0
        ScrollPos = -1 -1
        ShowToc = false
      ]
`;
}

async function expectPage(client: ControlClient, label: string, pdf: string, page: number): Promise<void> {
  const want = `path=${pdf} page=${page}`;
  await pollUntil(
    async () => String((await client.request(ControlCommand.TestCurrentTab, []))[1] ?? ""),
    (s) => s === want || s.startsWith(`${want} `),
    { error: (s) => `${NAME}: ${label}: want '${want}', got '${s}'` },
  );
}

async function checkRestore(label: string, sameFile: boolean): Promise<void> {
  const dir = tmpPath(`${NAME}-${label}`);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const first = join(dir, "first.pdf");
  const second = sameFile ? first : join(dir, "second.pdf");
  writeFileSync(first, makePdf(), "latin1");
  writeFileSync(second, makePdf(), "latin1");
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    `UiLanguage = en
CheckForUpdates = false
RestoreSession = true
RememberOpenedFiles = true
ReuseInstance = false
UseTabs = true
LazyLoading = true
SessionData [
  [
    TabStates [
${tabState(first, FIRST_PAGE)}${tabState(second, SECOND_PAGE)}    ]
    TabIndex = 2
    WindowState = 1
    WindowPos = 100 100 800 600
  ]
]
`,
  );
  // -for-testing, the default, doesn't restore the session
  const { proc, client } = await launchControlled(["-appdata", dir], { saveSettings: true });
  try {
    await client.waitForSessionRestored(READY_MS);
    // tab 0 is Home; the selected tab loads at startup, the other when selected
    await expectPage(client, `${label}, selected tab`, second, SECOND_PAGE);
    await client.selectTab(1);
    await expectPage(client, `${label}, background tab`, first, FIRST_PAGE);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await checkRestore("two-files", false);
  await checkRestore("same-file", true);
}

if (import.meta.main) {
  await runStandalone(testit);
}
