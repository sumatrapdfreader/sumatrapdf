// TypePageNumber: digits then Enter go to that page, as if G was pressed
// first: in the toolbar's page box, in a presentation in the Go To Page
// dialog. A shortcut on a digit wins, and off (the default) digits do nothing.
//
// Run: bun tests/type-page-number.ts [--no-build] [-ng]

import { writeFileSync } from "node:fs";
import { ControlCommand, type ControlClient } from "./control.ts";
import { makeBlankPdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, writeAppdata } from "./util.ts";
import { getFocusedHwnd, postMessage, sleep, VK_ESCAPE, VK_RETURN, WM_KEYDOWN, WM_KEYUP } from "./winapi.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

const kWaitMs = 5_000 * SLOW_BUILD_FACTOR;
// for the focus to move after a key
const kSettleMs = 400 * SLOW_BUILD_FACTOR;
const kPages = 20;
// without these bits (was down, going up) Windows makes a second character
const kKeyUpLParam = 0xc0000001;

const kSettings = `UiLanguage = en
RestoreSession = false
CheckForUpdates = false
Shortcuts [
	[
		Cmd = CmdGoToLastPage
		Key = 9
	]
]
`;

async function currentPage(client: ControlClient): Promise<number> {
  const res = await client.request(ControlCommand.TestFavoriteNav, ["page", 0]);
  return +(/OK page=(\d+)/.exec(String(res[1] ?? ""))?.[1] ?? 0);
}

async function expectPage(client: ControlClient, page: number, why: string): Promise<void> {
  await pollUntil(
    () => currentPage(client),
    (p) => p === page,
    { timeoutMs: kWaitMs, error: (p) => `type-page-number: ${why}: on page ${p}, want ${page}` },
  );
}

// to the window with the focus, as the keyboard does
async function pressKey(frame: number, vk: number): Promise<void> {
  const hwnd = getFocusedHwnd(frame) || frame;
  postMessage(hwnd, WM_KEYDOWN, vk, 1);
  postMessage(hwnd, WM_KEYUP, vk, kKeyUpLParam);
  await sleep(kSettleMs);
}

async function typeKeys(frame: number, digits: string, end = VK_RETURN): Promise<void> {
  for (const c of digits) {
    await pressKey(frame, c.charCodeAt(0));
  }
  await pressKey(frame, end);
}

async function withPdf(
  name: string,
  settings: string,
  fn: (client: ControlClient, frame: number) => Promise<void>,
): Promise<void> {
  const pdf = tmpPath("type-page-number.pdf");
  writeFileSync(pdf, makeBlankPdf(kPages), "latin1");
  const args = ["-appdata", writeAppdata(name, settings), "-view", "single page", "-zoom", "fit page", pdf];
  const { proc, client, frame } = await launchControlled(args);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    await fn(client, frame);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await withPdf("type-page-number-on", kSettings + "TypePageNumber = true\n", async (client, frame) => {
    // G selects the current page. After Esc the first digit matches the
    // existing 1, but the second digit must append to it.
    await pressKey(frame, "G".charCodeAt(0));
    await pressKey(frame, VK_ESCAPE);
    await typeKeys(frame, "12");
    await expectPage(client, 12, "G Esc 12 Enter with the toolbar");
    await typeKeys(frame, "");
    await expectPage(client, 13, "Enter alone");
    await typeKeys(frame, "5", VK_ESCAPE);
    await expectPage(client, 13, "5 Esc");
    await pressKey(frame, "9".charCodeAt(0));
    await expectPage(client, kPages, "a digit with a shortcut");

    await client.request(ControlCommand.TestInvokeCommand, ["CmdTogglePresentationMode"]);
    await sleep(kSettleMs);
    await typeKeys(frame, "14");
    await expectPage(client, 14, "14 Enter in a presentation");
    await typeKeys(frame, "");
    await expectPage(client, 15, "Enter alone in a presentation");
  });

  const noBox = kSettings + "TypePageNumber = true\nToolbarCustomLayout = CmdOpenFile CmdPrint\n";
  await withPdf("type-page-number-no-box", noBox, async (client, frame) => {
    await typeKeys(frame, "12");
    await expectPage(client, 12, "12 Enter without PageInfo");
    await pressKey(frame, "G".charCodeAt(0));
    await typeKeys(frame, "7");
    await expectPage(client, 7, "G 7 Enter without PageInfo");
  });

  await withPdf("type-page-number-off", kSettings, async (client, frame) => {
    await typeKeys(frame, "12");
    await expectPage(client, 2, "12 Enter with TypePageNumber off");
  });
  console.log("type-page-number: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
