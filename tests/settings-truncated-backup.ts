// The settings file is overwritten in place, after the same bytes went to
// SumatraPDF-settings.txt.bak. A write that stops halfway (disk full, power
// loss) leaves the start of the file, cut inside a [ block. Loading that lost
// the rest of the history, and the next save overwrote the good backup too.
//
// A file a person edited and left a ] out of is not such a file: it is kept.
//
// Run: bun tests/settings-truncated-backup.ts [-ng] [--no-build]

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { makeBlankPdf, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, waitForExit } from "./win-automation.ts";

const NAME = "settings-truncated-backup";
const FIRST = "first.pdf";
const LAST = "last.pdf";

function makeSettings(dir: string): string {
  const fileState = (name: string) => `  [
    FilePath = ${join(dir, name)}
    OpenCount = 3
    PageNo = 1
  ]
`;
  return `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
ReuseInstance = false
SmoothScroll = false
FileStates [
${fileState(FIRST)}${fileState(LAST)}]
`;
}

// starts and quits the app with these files, returns the settings it saved
async function runWith(
  label: string,
  makeFiles: (full: string) => { settings: string; backup: string },
): Promise<string> {
  const dir = tmpPath(`${NAME}-${label}`);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  for (const name of [FIRST, LAST]) {
    writeFileSync(join(dir, name), makeBlankPdf(), "latin1");
  }
  const path = join(dir, "SumatraPDF-settings.txt");
  const { settings, backup } = makeFiles(makeSettings(dir));
  writeFileSync(path, settings);
  writeFileSync(`${path}.bak`, backup);
  // -for-testing, the default, doesn't save settings
  const { proc, client } = await launchControlled(["-appdata", dir], { saveSettings: true });
  try {
    await client.quit();
    if (!(await waitForExit(proc))) {
      throw new Error(`${NAME}: ${label}: the app did not exit`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  return readFileSync(path, "utf8");
}

function check(cond: boolean, what: string, saved: string): void {
  if (!cond) {
    throw new Error(`${NAME}: ${what}; saved settings:\n${saved}`);
  }
}

export async function testit(): Promise<void> {
  const cut = await runWith("cut-short", (full) => ({
    settings: full.slice(0, full.indexOf(LAST)),
    backup: full,
  }));
  check(cut.includes(FIRST) && cut.includes(LAST), "the history of the backup should be back", cut);

  const edited = await runWith("hand-edited", (full) => ({
    settings: full.replace("SmoothScroll = false", "SmoothScroll = true").replace(/ {2}\]\n\]\n$/, ""),
    backup: full,
  }));
  check(/^SmoothScroll = true\s*$/m.test(edited), "a hand edit missing a ] should be kept", edited);
}

if (import.meta.main) {
  await runStandalone(testit);
}
