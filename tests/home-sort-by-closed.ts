// HomePageSortBy = closed lists the most recently closed documents first,
// also after a restart (FileStates' LastClosedTime).
//
// Prompted by the gaoqiangks/sumatrapdf fork (bfc0b2696d).
//
// Uses a scratch -appdata dir and no -for-testing, because -for-testing doesn't save.

import { copyFileSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { cmdId, ROOT, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, sendCommand, sendCommandSync, waitForExit } from "./win-automation.ts";

const SETTINGS = `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
RememberOpenedFiles = true
HomePageViewMode = list
HomePageSortBy = closed
`;

async function homeListNames(client: ControlClient): Promise<string[]> {
  const deadline = Date.now() + 20_000;
  for (;;) {
    const res = await client.request(ControlCommand.TestHomeListRows, []);
    const exitCode = res[0] as number;
    const out = String(res[1] ?? "");
    if (exitCode === 0) {
      const names: string[] = [];
      for (const line of out.split("\n")) {
        const m = /^row=\d+ .* path=(.*)$/.exec(line);
        if (m) {
          names.push(basename(m[1]!.trim()));
        }
      }
      return names;
    }
    if (exitCode !== 2) {
      throw new Error(`home-sort-by-closed: TestHomeListRows failed: ${out}`);
    }
    if (Date.now() > deadline) {
      throw new Error(`home-sort-by-closed: home page never painted its list: ${out}`);
    }
    await new Promise((resolve) => setTimeout(resolve, 100));
  }
}

async function tabCount(client: ControlClient): Promise<number> {
  const raw = String((await client.request(ControlCommand.TestTabWidths, []))[1] ?? "");
  return raw.split("\n").filter((l) => l.includes("dx=")).length;
}

export async function testit(): Promise<void> {
  const dir = tmpPath("home-sort-by-closed");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const src = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const names = ["a.pdf", "b.pdf", "c.pdf"];
  const paths = names.map((n) => join(dir, n));
  for (const p of paths) {
    copyFileSync(src, p);
  }
  const settingsPath = join(dir, "SumatraPDF-settings.txt");
  writeFileSync(settingsPath, SETTINGS);

  // opened a, b, c: by when they were opened, c comes first
  const first = await launchControlled(["-appdata", dir, ...paths], { saveSettings: true });
  try {
    await first.client.waitForRenderIdle(30000);
    // close c, then b, then a: the current tab is the last one
    for (let n = 3; n > 0; n--) {
      const before = await tabCount(first.client);
      sendCommandSync(first.frame, cmdId("CmdClose"));
      const deadline = Date.now() + 5000;
      while ((await tabCount(first.client)) >= before && before > 1 && Date.now() < deadline) {
        await new Promise((resolve) => setTimeout(resolve, 50));
      }
    }
    const want = ["a.pdf", "b.pdf", "c.pdf"];
    const got = await homeListNames(first.client);
    if (JSON.stringify(got) !== JSON.stringify(want)) {
      throw new Error(`home-sort-by-closed: order ${JSON.stringify(got)}, want ${JSON.stringify(want)}`);
    }
    sendCommand(first.frame, cmdId("CmdExit"));
    if (!(await waitForExit(first.proc))) {
      throw new Error("home-sort-by-closed: SumatraPDF didn't exit");
    }
  } finally {
    first.client.close();
    await killAndWait(first.proc);
  }

  const saved = readFileSync(settingsPath, "utf8");
  const nSaved = saved.split("LastClosedTime").length - 1;
  if (nSaved !== 3) {
    throw new Error(`home-sort-by-closed: ${nSaved} LastClosedTime in the settings, want 3:\n${saved}`);
  }

  const second = await launchControlled(["-appdata", dir], { saveSettings: true });
  try {
    const got = await homeListNames(second.client);
    const want = ["a.pdf", "b.pdf", "c.pdf"];
    if (JSON.stringify(got) !== JSON.stringify(want)) {
      throw new Error(`home-sort-by-closed: after a restart ${JSON.stringify(got)}, want ${JSON.stringify(want)}`);
    }
  } finally {
    second.client.close();
    await killAndWait(second.proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
