// Press a menu title or the caption menu, drag to a command and release.
import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { makePdf, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, ngInput, waitForContextMenu } from "./win-automation.ts";
import {
  enumChildWindows,
  getClassName,
  getMenuItemText,
  getPopupMenuHandle,
  MK_LBUTTON,
  packCoords,
  postMessage,
  sleep,
  tbGetButtonIndex,
  VK_ESCAPE,
  WM_KEYDOWN,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
} from "./winapi.ts";

async function checkNg(client: ControlClient, bar: boolean) {
  const waitMenu = (open: boolean) =>
    pollUntil(
      async () => String((await client.request(ControlCommand.TestUiState, []))[1]),
      (s) => (bar ? /\bmenu=\d+\b/.test(s) : s.includes("popup=1")) === open,
      { error: (s) => `expected open=${open}, bar=${bar}: ${s}` },
    );
  // English default layout, in dips. Start on File or the caption button.
  const trigger = bar ? [45, 14] : [37, 23];
  await ngInput(client, ["down", ...trigger]);
  await waitMenu(true);
  await ngInput(client, ["up", ...trigger]);
  await sleep(100);
  await waitMenu(true);
  await ngInput(client, ["click", ...trigger]);
  await waitMenu(false);

  // Slide across the bar or into the fourth row of the caption popup
  // (Go To), then into its first item (Next Page).
  const y = bar ? 46 : 135;
  for (const cancel of [true, false]) {
    await ngInput(client, ["down", ...trigger]);
    await waitMenu(true);
    await sleep(100);
    await ngInput(client, ["move", bar ? 184 : 60, bar ? 14 : 135, 1]);
    await sleep(150);
    await ngInput(client, ["move", 220, y, 1]);
    await sleep(100);
    assert.equal((await client.chapterInfo()).page, 1);
    // Releasing outside must skip the highlighted command.
    await ngInput(client, ["up", cancel ? 500 : 220, y]);
    await waitMenu(false);
    await client.waitForRenderIdle();
    assert.equal((await client.chapterInfo()).page, cancel ? 1 : 2);
  }
}

async function checkMenu(bar: boolean) {
  const dir = writeAppdata("issue-6809", `UiLanguage = en\nUseTabs = true\nShowCaption = true\nShowMenubar = ${bar}\n`);
  const file = join(dir, "pages.pdf");
  writeFileSync(file, makePdf(3, 612, 0, 0), "latin1");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, file]);
  try {
    await client.waitForRenderIdle();
    if (USE_NG) {
      await checkNg(client, bar);
      return;
    }
    // Windows takes over tracking in its modal menu loop. Check the popup
    // before posting button-up, without moving the system cursor.
    const icon = (await client.layout()).nodes.find((n) => n.path === "caption/0/0")!.rect;
    let target = frame;
    if (bar) {
      enumChildWindows(frame, (h) => {
        if (getClassName(h) === "ToolbarWindow32" && tbGetButtonIndex(h, 50000) >= 0) target = h;
        return true;
      });
      assert.notEqual(target, frame, "menu toolbar");
    }
    const pt = bar
      ? packCoords(12, 10)
      : packCoords(icon.x + Math.floor(icon.dx * 1.5), icon.y + Math.floor(icon.dy / 2));
    postMessage(target, WM_LBUTTONDOWN, MK_LBUTTON, pt);
    const popup = await waitForContextMenu(3000, proc.pid);
    assert.ok(popup, "menu did not open on press");
    assert.equal(getMenuItemText(getPopupMenuHandle(popup), 0), bar ? "New Window" : "File");
    postMessage(target, WM_LBUTTONUP, 0, pt);
    postMessage(popup, WM_KEYDOWN, VK_ESCAPE, 0);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  await checkMenu(true);
  await checkMenu(false);
}

if (import.meta.main) await runStandalone(testit);
