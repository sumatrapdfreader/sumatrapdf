// #6832: exercise the case buttons in the actual bookmark dialogs.
import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand as C } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { makePdf } from "./pdf-bookmark-indent.ts";
import { pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { clickAt, killAndWait, launchControlled, waitToolWindow } from "./win-automation.ts";
import * as w from "./winapi.ts";

export async function testit(): Promise<void> {
  w.setProcessDpiAware();
  const dir = writeAppdata("issue-6832", "UiLanguage = en\nRestoreSession = false\n");
  const pdf = join(dir, "bookmarks.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  const { proc, client } = await launchControlled(["-appdata", dir, pdf]);
  try {
    await client.waitForRenderIdle();
    const raw = "THE RISE OF THE ORDER";
    const title = "The Rise of the Order";
    const sentence = "The rise of the order";
    const shortcut = IS_MAC ? 16 : 1; // Command or Ctrl
    const tool = async (action: string, key = "", x = 0, y = 0) =>
      String((await client.request(C.TestToolWindow, [action, "gotopage", key, x, y, 0, 0]))[1]);
    async function dialog(target: string, cmd: string, cancel = false) {
      // In the native viewer the command returns only after the modal dialog closes.
      const request = client.request(C.TestTocEditBookmark, [target, cmd]);
      if (USE_NG) await request;
      const rename = cmd === "CmdRenamePdfBookmark";
      const hwnd = await waitToolWindow(client, proc.pid!, "gotopage", {
        title: rename ? "Rename bookmark" : "Add PDF bookmark",
      });
      assert.ok(hwnd, cmd);
      const edit = USE_NG ? 0 : await w.waitForChildWindow(hwnd, "Edit");
      const expectText = async (expected: string) =>
        pollUntil(
          async () => (USE_NG ? await tool("state") : w.getControlText(edit)),
          (s) => (USE_NG ? s.includes(`editText='${expected}'`) : s === expected),
          { error: (s) => `${cmd}: expected '${expected}', got ${s}` },
        );
      async function click(label: string, offset: number) {
        if (USE_NG) {
          const line = (await tool("layout"))
            .split("\n")
            .find((l) => l.startsWith("node ") && l.includes(`label='${label}'`));
          const m = /rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(line ?? "");
          assert.ok(m, label);
          await tool("input", "click", +m[1]! + Math.floor(+m[3]! / 2), +m[2]! + Math.floor(+m[4]! / 2));
        } else {
          const { right, bottom } = w.getClientRect(hwnd);
          const scale = w.getDpiForWindow(hwnd) / 96;
          await clickAt(
            hwnd,
            (offset < 0 ? right : 0) + Math.round(offset * scale),
            bottom - Math.round(30 * scale),
            50,
          );
        }
      }
      await expectText(rename ? title : "Page 1");
      if (!rename) {
        if (USE_NG) {
          await tool("input", "key", 0x41, shortcut); // Select all
          for (const ch of raw) {
            await tool("input", "char", ch.charCodeAt(0));
          }
        } else {
          w.sendText(edit, raw);
        }
        await expectText(raw);
        await click("Title Case", 55);
        await expectText(title);
        if (USE_NG) {
          await tool("input", "key", 0x5a, shortcut); // Undo
        } else {
          w.sendMessage(edit, 0x0304, 0, 0); // WM_UNDO
        }
        await expectText(raw);
        await click("Title Case", 55);
        await expectText(title);
      } else {
        await click("Sentence case", 155);
        await expectText(sentence);
      }
      if (cancel) {
        await click("Cancel", -130);
      } else {
        await click("OK", -45);
      }
      if (!USE_NG) {
        await pollUntil(
          () => w.isWindowVisible(hwnd),
          (visible) => !visible,
          { error: `${cmd} dialog did not close` },
        );
      }
      await request;
    }
    // Outdent on a root bookmark returns the tree unchanged.
    const toc = async () => String((await client.request(C.TestTocEditBookmark, ["D", "CmdOutdentPdfBookmark"]))[1]);
    await dialog("A", "CmdAddPdfBookmark");
    const added = await toc();
    assert.ok(added.includes(`${title}|page=1`), added);
    await dialog(title, "CmdRenamePdfBookmark", true);
    assert.equal(await toc(), added);
    await dialog(title, "CmdRenamePdfBookmark");
    assert.equal(await toc(), added.replace(title, sentence));
    await dialog("A", "CmdAddPdfBookmarkChild", true);
    assert.equal(await toc(), added.replace(title, sentence));
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) await runStandalone(testit);
