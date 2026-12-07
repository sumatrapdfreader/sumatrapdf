// ThumbnailCacheDir puts the home page thumbnails in a directory of the user's
// choice (relative to the settings file's directory here). Clear History
// deletes the thumbnails from it but leaves the user's other files alone.
//
// Run: bun tests/thumbnail-cache-dir.ts [--no-build]

import { copyFileSync, existsSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { cmdId, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import { sleep } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";

const SRC_PDF = join(import.meta.dir, "issue-3219.pdf");

// mirrors GetThumbnailPathTemp: md5 of the path, lowercase hex, .png
function thumbnailName(docPath: string): string {
  return `${new Bun.CryptoHasher("md5").update(docPath).digest("hex")}.png`;
}

async function waitFor(pred: () => boolean, what: string): Promise<void> {
  const deadline = Date.now() + 15_000 * SLOW_BUILD_FACTOR;
  while (!pred()) {
    if (Date.now() > deadline) {
      throw new Error(`thumbnail-cache-dir: ${what}`);
    }
    await sleep(100);
  }
}

export async function testit(): Promise<void> {
  if (USE_NG) {
    // ng shares the setting and the code, but not Clear History's path
    return;
  }
  const root = tmpPath("thumbnail-cache-dir");
  rmSync(root, { recursive: true, force: true });
  const appData = join(root, "appdata");
  const thumbs = join(appData, "my thumbs");
  mkdirSync(thumbs, { recursive: true });
  writeFileSync(
    join(appData, "SumatraPDF-settings.txt"),
    [
      "UiLanguage = en",
      "CheckForUpdates = false",
      "RememberOpenedFiles = true",
      "ShowStartPage = true",
      "ThumbnailCacheDir = my thumbs",
      "",
    ].join("\n"),
  );
  // files of the user's that share the directory
  const keep = join(thumbs, "notes.txt");
  writeFileSync(keep, "mine");
  const keepPng = join(thumbs, "photo.png");
  writeFileSync(keepPng, "not a thumbnail");

  const pdf = join(root, "doc.pdf");
  copyFileSync(SRC_PDF, pdf);
  const thumb = join(thumbs, thumbnailName(pdf));

  const { proc, client, frame } = await launchControlled(["-appdata", appData, pdf]);
  try {
    await client.waitForRenderIdle();
    await waitFor(() => existsSync(thumb), `thumbnail not written to ThumbnailCacheDir: ${thumb}`);
    if (existsSync(join(appData, "sumatrapdfcache", thumbnailName(pdf)))) {
      throw new Error("thumbnail-cache-dir: thumbnail also written to the default sumatrapdfcache");
    }

    sendCommand(frame, cmdId("CmdClearHistory"));
    await waitFor(() => !existsSync(thumb), "Clear History did not delete the thumbnail");
    if (!existsSync(keep) || !existsSync(keepPng)) {
      throw new Error("thumbnail-cache-dir: Clear History deleted the user's own files from ThumbnailCacheDir");
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("thumbnail-cache-dir: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
