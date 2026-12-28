import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { ControlCommand } from "./control.ts";
import { migrate, tabPoint, waitFor } from "./tab-drag-to-window.ts";
import { makePdf, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, ngInput } from "./win-automation.ts";
import {
  clientToScreen,
  setCursorPos,
  MK_LBUTTON,
  packCoords,
  postMessage,
  raiseProcessWindows,
  setProcessDpiAware,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";

async function check(vertical: boolean) {
  setProcessDpiAware();
  const dir = writeAppdata("tab-selection", "UseTabs = true");
  const docs = ["a", "b", "c", "d", "e", "f"].map((n) => join(dir, n + ".pdf"));
  for (const doc of docs) writeFileSync(doc, makePdf(2, 601, 0, 0), "latin1");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, ...docs]);
  try {
    raiseProcessWindows(proc.pid!);
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    if (vertical) {
      const [code, msg] = await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleVerticalTabs on"]);
      assert.equal(code, 0, String(msg));
      await client.waitForRenderIdle();
      await Bun.sleep(100);
    }
    const point = (name: string) => tabPoint(client, frame, name + ".pdf");
    async function click(name: string, mod = "") {
      const { hwnd, x, y } = await point(name);
      if (USE_NG) {
        await ngInput(client, ["click", x, y, 0, mod === "ctrl" ? 1 : mod === "shift" ? 2 : 0]);
      } else {
        const flags = mod === "ctrl" ? 8 : mod === "shift" ? 4 : 0;
        postMessage(hwnd, WM_LBUTTONDOWN, MK_LBUTTON | flags, packCoords(x, y));
        postMessage(hwnd, WM_LBUTTONUP, flags, packCoords(x, y));
      }
      await client.waitForRenderIdle();
    }
    await click("b");
    await click("d", "ctrl");
    const from = await point("d");
    const to = await point("a");
    // Keep Windows from delivering a real mouse-leave during the drag.
    const start = clientToScreen(from.hwnd, from.x, from.y);
    setCursorPos(start.x, start.y);
    await Bun.sleep(100);
    postMessage(from.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(from.x, from.y));
    postMessage(from.hwnd, WM_MOUSEMOVE, MK_LBUTTON, packCoords(from.x - 20, from.y));
    postMessage(from.hwnd, WM_MOUSEMOVE, MK_LBUTTON, packCoords(to.x, to.y));
    postMessage(from.hwnd, WM_LBUTTONUP, 0, packCoords(to.x, to.y));
    await waitFor(client, "win0: b.pdf d.pdf a.pdf c.pdf e.pdf f.pdf", "drag nonadjacent tabs");
    await click("b");
    await click("a", "shift");
    await click("d", "ctrl");
    const [code, msg] = await client.request(ControlCommand.TestInvokeCommand, ["CmdClose"]);
    assert.equal(code, 0, String(msg));
    await waitFor(client, "win0: d.pdf c.pdf e.pdf f.pdf", "close range except toggled member");
    await click("c");
    await click("e", "shift");
    await click("e");
    await click("f", "ctrl");
    const rows = await migrate(client, 0, -1, 0);
    const e = rows.find((r) => basename(r.path) === "e.pdf")!;
    await migrate(client, 0, e.tab, -1);
    await waitFor(client, "win0: d.pdf c.pdf | win1: e.pdf f.pdf", "move selection to a new window");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await check(false);
  await check(true);
}

if (import.meta.main) await runStandalone(testit);
