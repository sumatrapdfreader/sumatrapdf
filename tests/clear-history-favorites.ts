// Clear History keeps favorites: a file that has some is only hidden from the
// lists, also after a restart, and comes back when it's opened again. The rest
// of what was remembered about it (pin, page, open count) is forgotten.
//
// Uses a scratch -appdata dir and saves settings, because -for-testing doesn't.
//
// Run: bun tests/clear-history-favorites.ts [--no-build] [-ng]

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { expectFavs, makePdf } from "./edit-favorites.ts";
import { cmdId, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, sendCommandSync, waitForExit } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

const kTag = "clear-history-favorites";

function settingsText(fav: string, plain: string): string {
  return `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
RememberOpenedFiles = true
RememberStatePerDocument = true
HomePageViewMode = list
FileStates [
  [
    FilePath = ${fav}
    Favorites [
      [
        Name = keep me
        PageNo = 2
      ]
    ]
    IsPinned = true
    OpenCount = 7
    PageNo = 3
    UseDefaultState = false
  ]
  [
    FilePath = ${plain}
    OpenCount = 5
  ]
]
`;
}

async function waitForHomeList(client: ControlClient, want: string[], what: string): Promise<void> {
  const deadline = Date.now() + 20_000;
  let out = "";
  while (Date.now() < deadline) {
    const res = await client.request(ControlCommand.TestHomeListRows, []);
    out = String(res[1] ?? "");
    if (res[0] === 0) {
      const names: string[] = [];
      for (const line of out.split("\n")) {
        const m = /^row=\d+ .* path=(.*)$/.exec(line);
        if (m) {
          names.push(basename(m[1]!.trim()));
        }
      }
      if (names.sort().join() === want.join()) {
        return;
      }
    }
    await sleep(100);
  }
  throw new Error(`${kTag}: ${what}: want ${want.join()} on the home page, got:\n${out}`);
}

async function withApp(
  appData: string,
  args: string[],
  fn: (client: ControlClient, frame: number) => Promise<void>,
): Promise<string> {
  const { proc, client, frame } = await launchControlled(["-appdata", appData, ...args], { saveSettings: true });
  try {
    if (args.length > 0) {
      await client.waitForRenderIdle(30000);
    }
    await fn(client, frame);
    await client.request(ControlCommand.TestInvokeCommand, ["WM_CLOSE"]);
    if (!(await waitForExit(proc))) {
      throw new Error(`${kTag}: SumatraPDF didn't exit`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  return readFileSync(join(appData, "SumatraPDF-settings.txt"), "utf8");
}

export async function testit(): Promise<void> {
  const dir = tmpPath(kTag);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const fav = join(dir, "fav.pdf");
  const plain = join(dir, "plain.pdf");
  writeFileSync(fav, makePdf(), "latin1");
  writeFileSync(plain, makePdf(), "latin1");
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), settingsText(fav, plain));

  const saved = await withApp(dir, [], async (client, frame) => {
    await waitForHomeList(client, ["fav.pdf", "plain.pdf"], "before");
    sendCommandSync(frame, cmdId("CmdClearHistory"));
  });
  const states = saved.slice(saved.indexOf("FileStates ["));
  if (!states.includes(fav) || !states.includes("Name = keep me")) {
    throw new Error(`${kTag}: Clear History deleted the favorites:\n${states}`);
  }
  if (states.includes(plain)) {
    throw new Error(`${kTag}: Clear History kept a file without favorites:\n${states}`);
  }
  for (const s of ["IsPinned = true", "OpenCount = 7", "PageNo = 3"]) {
    if (states.includes(s)) {
      throw new Error(`${kTag}: Clear History kept "${s}":\n${states}`);
    }
  }

  // the kept file isn't listed
  await withApp(dir, [plain], async (client, frame) => {
    sendCommandSync(frame, cmdId("CmdClose"));
    await waitForHomeList(client, ["plain.pdf"], "after Clear History");
  });

  // until it's opened again
  await withApp(dir, [fav], async (client, frame) => {
    await expectFavs(client, "OK manual=0 keep me@2", "reopened");
    sendCommandSync(frame, cmdId("CmdClose"));
    await waitForHomeList(client, ["fav.pdf", "plain.pdf"], "reopened");
  });
  rmSync(dir, { recursive: true, force: true });
  console.log(`${kTag}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
