// With tabs disabled, opening a file should not also reopen the last document.
import { readFileSync } from "node:fs";
import { basename, join } from "node:path";
import { ROOT, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

const a = join(ROOT, "tests", "issue-1189.pdf");
const b = join(ROOT, "tests", "issue-1809.pdf");
const c = join(ROOT, "tests", "issue-2423.pdf");

async function checkLaunch(useTabs: boolean, files: string[], expected: string[]): Promise<void> {
  const dir = writeAppdata(
    "issue-6800",
    `UseTabs = ${useTabs}
RestoreSession = true
RememberOpenedFiles = true
CheckForUpdates = false
ReuseInstance = false
SessionData [
  [
    TabStates [
      [
        FilePath = ${a}
      ]
    ]
    TabIndex = 1
  ]
]
`,
  );
  const { proc, client } = await launchControlled(["-appdata", dir, ...files], { saveSettings: true });
  try {
    await client.waitForSessionRestored();
    await client.waitForRenderIdle();
    await client.quit();
  } catch (e) {
    await killAndWait(proc);
    throw e;
  }
  if ((await proc.exited) !== 0) {
    throw new Error(`issue-6800: exit code ${proc.exitCode}`);
  }
  // Only SessionData describes open documents. FileStates includes history.
  const text = readFileSync(join(dir, "SumatraPDF-settings.txt"), "utf8");
  const session = /^SessionData \[([\s\S]*?)^\]/m.exec(text)?.[1] ?? "";
  const got = Array.from(session.matchAll(/FilePath = (.+)/g), (m) => basename(m[1]!.trim())).sort();
  const want = expected.map((file) => basename(file)).sort();
  if (got.join() !== want.join()) {
    throw new Error(`issue-6800: UseTabs=${useTabs}, got [${got}], want [${want}]`);
  }
}

export async function testit(): Promise<void> {
  await checkLaunch(false, [b], [b]);
  await checkLaunch(false, [], [a]);
  await checkLaunch(false, [b, c], [b, c]);
  await checkLaunch(true, [b], [a, b]);
}

if (import.meta.main) {
  await runStandalone(testit);
}
