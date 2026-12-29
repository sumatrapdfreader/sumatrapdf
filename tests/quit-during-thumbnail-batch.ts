// Quitting while the home page thumbnails are made again must stop the batch.
// The app used to stay around, without a window, until it was done with all files.
//
// Run: bun tests/quit-during-thumbnail-batch.ts [--no-build]

import { copyFileSync, mkdirSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { withControlledSumatra } from "./control.ts";
import { EXE, pollUntil, ROOT, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { waitForFrame } from "./win-automation.ts";
import { isWindowVisible, sleep } from "./winapi.ts";

const NAME = "quit-during-thumbnail-batch";
const FILES = 400;

export async function testit(): Promise<void> {
  const root = tmpPath(NAME);
  rmSync(root, { recursive: true, force: true });
  const appData = join(root, "appdata");
  mkdirSync(appData, { recursive: true });
  const files: string[] = [];
  for (let i = 0; i < FILES; i++) {
    const path = join(root, `book${i}.fb2`);
    copyFileSync(join(ROOT, "tests", "issue-5792.fb2"), path);
    files.push(path);
  }
  const settingsPath = join(appData, "SumatraPDF-settings.txt");
  const writeSettings = (thumbnailsType: string) => {
    const states = files.flatMap((f) => ["\t[", `\t\tFilePath = ${f}`, "\t\tOpenCount = 2", "\t]"]);
    const lines = [
      "UiLanguage = en",
      "CheckForUpdates = false",
      "RememberOpenedFiles = true",
      "ShowStartPage = true",
      "RestoreSession = false",
      `ThumbnailsType = ${thumbnailsType}`,
      "FileStates [",
      ...states,
      "]",
      "",
    ];
    writeFileSync(settingsPath, lines.join("\n"));
  };
  writeSettings("full");

  const cacheDir = join(appData, "sumatrapdfcache");
  const countThumbnails = () => {
    try {
      return readdirSync(cacheDir).filter((f) => f.endsWith(".png")).length;
    } catch {
      return 0;
    }
  };
  let made = 0;
  let madeAtClose = 0;
  let closedAt = 0;
  let windowGone = Promise.resolve();
  const waitForClose = async (frame: number) => {
    while (isWindowVisible(frame)) {
      await sleep(5);
    }
    closedAt = Date.now();
    madeAtClose = countThumbnails();
  };
  await withControlledSumatra(
    EXE,
    async (_client, proc) => {
      const frame = await waitForFrame(proc.pid!);
      await sleep(500);
      // a new type makes all the thumbnails again
      writeSettings("lastread");
      made = await pollUntil(countThumbnails, (n) => n > 0, {
        timeoutMs: 15_000 * SLOW_BUILD_FACTOR,
        error: `${NAME}: no thumbnail was made`,
      });
      windowGone = waitForClose(frame);
    },
    ["-appdata", appData],
  );
  const exitedAt = Date.now();
  await windowGone;
  const late = countThumbnails() - madeAtClose;
  rmSync(root, { recursive: true, force: true });
  if (made > FILES / 2) {
    throw new Error(`${NAME}: ${made} of ${FILES} thumbnails were already made when quitting`);
  }
  const result = `${late} thumbnails made in the ${exitedAt - closedAt} ms after the window closed`;
  // the one it was at, and any waiting to be saved
  if (late > 5) {
    throw new Error(`${NAME}: ${result}`);
  }
  console.log(`${NAME}: ${result}`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
