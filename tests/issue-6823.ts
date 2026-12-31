// Long menu titles must move into the overflow menu and come back on resize.
import assert from "node:assert/strict";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { cmdId, pollUntil, ROOT, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, ngInput, waitForContextMenu } from "./win-automation.ts";
import * as w from "./winapi.ts";

const first = 50000;
const more = 50020;

async function check(lang: string) {
  const dir = writeAppdata(
    "issue-6823-" + lang,
    `UiLanguage = ${lang}\nUseTabs = true\nShowCaption = true\nShowMenubar = true\n`,
  );
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-window-pos", "1400x700@0x0", pdf]);
  try {
    await client.waitForRenderIdle();
    let toolbar = 0;
    let count = 0;
    if (!USE_NG) {
      w.enumChildWindows(frame, (h) => {
        if (w.getClassName(h) === "ToolbarWindow32" && w.tbGetButtonIndex(h, first) === 0) toolbar = h;
        return true;
      });
      assert(toolbar);
      count = w.tbGetButtonIndex(toolbar, more);
      assert(count > 1);
    }
    async function state(key: string) {
      const raw = String((await client.request(ControlCommand.TestUiState, []))[1]);
      const m = new RegExp(`\\b${key}=(-?\\d+)`).exec(raw);
      assert(m, raw);
      return Number(m[1]);
    }
    async function overflow() {
      if (USE_NG) return state("menuOverflow");
      const shown = Array.from({ length: count }, (_, i) => w.tbIsButtonVisible(toolbar, first + i));
      const start = shown.indexOf(false);
      assert.equal(w.tbIsButtonVisible(toolbar, more), start >= 0);
      if (start >= 0) assert(!shown.slice(start).some(Boolean));
      return start;
    }
    for (const width of [1400, 420, 1400, 420]) {
      w.moveWindow(frame, 0, 0, width, 700);
      await client.waitForRenderIdle();
      await pollUntil(overflow, (n) => (width === 420 ? n > 0 : n === -1), {
        error: (n) => `${lang} ${width}px: overflow at ${n}`,
      });
    }
    const start = await overflow();
    if (USE_NG) {
      await ngInput(client, ["key", "H".charCodeAt(0), 4]);
      await pollUntil(
        () => state("menu"),
        (n) => n >= start,
      );
      return;
    }
    w.postMessage(frame, w.WM_COMMAND, more, 0);
    const popup = await waitForContextMenu(3000, proc.pid);
    assert(popup);
    const menu = w.getPopupMenuHandle(popup);
    assert.equal(w.getMenuItemCount(menu), count - start);
    for (let i = 0; i < count - start; i++) assert(w.getSubMenu(menu, i));
    w.postMessage(popup, w.WM_KEYDOWN, w.VK_ESCAPE, 0);
    await pollUntil(() => !w.isWindowVisible(popup), Boolean);

    // Alt+H still opens Help directly after dismissing the overflow list.
    w.postMessage(frame, 0x0112, 0xf100, "h".charCodeAt(0)); // WM_SYSCOMMAND, SC_KEYMENU
    const help = await waitForContextMenu(3000, proc.pid);
    assert(help);
    assert.equal(w.getMenuItemId(w.getPopupMenuHandle(help), 0), cmdId("CmdHelpOpenManual"));
    const r = w.getWindowRect(help);
    const bar = w.getWindowRect(toolbar);
    assert(r.left < bar.right && r.right > bar.left, "Help opened beyond the menu bar");
    w.postMessage(help, w.WM_KEYDOWN, w.VK_ESCAPE, 0);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  for (const lang of ["uk", "he"]) await check(lang);
}

if (import.meta.main) await runStandalone(testit);
