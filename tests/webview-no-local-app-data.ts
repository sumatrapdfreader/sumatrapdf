// Opening a Markdown file when Windows has no local app data folder (a process
// started with USERPROFILE set to a folder without AppData\Local) sent a debug
// report and fell back to the IE view: WebView2 had no folder for its profile.
// It must use the temp folder.
//
// Run: bun tests/webview-no-local-app-data.ts [--no-build]

import { existsSync, mkdirSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

export async function testit(): Promise<void> {
  if (USE_NG) {
    console.log("webview-no-local-app-data: orig only, skipping");
    return;
  }
  const dir = tmpPath("webview-no-local-app-data");
  rmSync(dir, { recursive: true, force: true });
  const profile = join(dir, "profile");
  const temp = join(dir, "temp");
  mkdirSync(profile, { recursive: true });
  mkdirSync(temp, { recursive: true });
  const md = join(dir, "test.md");
  writeFileSync(md, "# Title\n\ntext\n");

  const { proc, client } = await launchControlled([md], {
    env: { USERPROFILE: profile, TEMP: temp, TMP: temp },
  });
  try {
    const dataDir = join(temp, "SumatraPDF-data");
    // <build id>/webview-<pid>/EBWebView is made by WebView2
    const hasWebViewProfile = () =>
      existsSync(dataDir) &&
      readdirSync(dataDir).some((id) => existsSync(join(dataDir, id, `webview-${proc.pid}`, "EBWebView")));
    await pollUntil(hasWebViewProfile, (ok) => ok, {
      timeoutMs: 15_000 * SLOW_BUILD_FACTOR,
      error: "webview-no-local-app-data: no WebView2 profile in the temp folder",
    });
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
