// Check tab overflow, selection, resizing and layout in both orientations.
import assert from "node:assert/strict";
import { join } from "node:path";
import { readFileSync, writeFileSync } from "node:fs";
import { ControlCommand as C } from "./control.ts";
import { USE_NG, makeTextPdf, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { clickAt, findChildByClass, killAndWait, launchControlled, waitForExit } from "./win-automation.ts";
import {
  clientToScreen,
  moveWindow,
  packCoords,
  sendMessage,
  setCursorPos,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
  WM_MOUSEWHEEL,
} from "./winapi.ts";

export async function testit(): Promise<void> {
  const files = Array.from({ length: 20 }, (_, i) => {
    const file = tmpPath("vertical-" + i + ".pdf");
    writeFileSync(file, makeTextPdf("Document " + i));
    return file;
  });
  const dir = writeAppdata("vertical-tabs", "VerticalTabsWidth = 190\nCheckForUpdates = false\n");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, ...files], { saveSettings: true });
  try {
    async function command(name: string) {
      const [code, msg] = await client.request(C.TestInvokeCommand, [name]);
      assert.equal(code, 0, String(msg));
      await client.waitForRenderIdle();
      await Bun.sleep(100);
    }
    async function bounds(name: string) {
      const layout = String((await client.request(C.TestLayout, []))[1]);
      const line = layout.split("\n").find((l) => l.startsWith("item name=" + name + " "));
      const match = line?.match(/visible=(\d) rect=(-?\d+),(-?\d+),(\d+),(\d+)/);
      assert.ok(match, line || name);
      return { visible: match[1] === "1", x: +match[2]!, y: +match[3]!, dx: +match[4]!, dy: +match[5]! };
    }
    async function rows() {
      const text = String((await client.request(C.TestTabWidths, []))[1]);
      return Array.from(text.matchAll(/^dx=(\d+) text=(.*)\n  at x=(-?\d+) y=(-?\d+) dy=(\d+)$/gm), (m) => ({
        title: m[2]!,
        x: +m[3]!,
        y: +m[4]!,
        dy: +m[5]!,
      })).filter((r) => r.dy > 0);
    }
    async function current() {
      return String((await client.request(C.TestCurrentTab, []))[1]);
    }
    await client.waitForRenderIdle();
    moveWindow(frame, 30, 30, 920, 450);
    await Bun.sleep(200);
    const original = await bounds("canvas");
    await command("CmdToggleVerticalTabs");
    await command("CmdToggleVerticalTabs on");
    const strip = await bounds("tabs");
    const canvas = await bounds("canvas");
    assert.ok(strip.visible && strip.dx > 100 && strip.x + strip.dx < canvas.x, JSON.stringify(strip));
    assert.equal(strip.y, canvas.y);
    assert.equal(strip.dy, canvas.dy);
    const before = await rows();
    assert.ok(before.length > 2 && before.length < files.length, JSON.stringify(before));
    assert.equal(before.at(-1)!.title, "vertical-19.pdf");
    for (const [i, row] of before.entries()) {
      assert.equal(row.x, strip.x);
      assert.equal(row.y, strip.y + i * row.dy);
    }
    const tabs = USE_NG ? frame : findChildByClass(frame, "SumatraTabsCtrlClass");
    if (USE_NG) {
      await client.request(C.TestInput, ["wheel", strip.x + 30, strip.y + 30, 120, 0]);
    } else {
      sendMessage(tabs, WM_MOUSEWHEEL, 120 << 16, 0);
    }
    const scrolled = await pollUntil(rows, (list) => list.length > 0 && list[0]!.title !== before[0]!.title, {
      timeoutMs: 2000,
      error: "wheel did not scroll the column",
    });
    assert.match(await current(), /vertical-19\.pdf/);
    await command("CmdPrevTab");
    assert.ok(
      (await rows()).some((r) => r.title === "vertical-18.pdf"),
      JSON.stringify(scrolled),
    );
    const target = (await rows())[1]!;
    await clickAt(tabs, 30, target.y - (USE_NG ? 0 : strip.y) + 10, 100);
    await pollUntil(current, (s) => s.includes(target.title), {
      timeoutMs: 2000,
      error: (s) => target.title + " expected, got " + s,
    });

    async function drag(type: "down" | "move" | "up", delta: number) {
      const x = strip.x + strip.dx + 2 + delta;
      const y = strip.y + 60;
      if (USE_NG) {
        await client.request(C.TestInput, [type, x, y, type === "move" ? 1 : 0, 0]);
      } else {
        const p = clientToScreen(frame, x, y);
        setCursorPos(p.x, p.y);
        sendMessage(
          frame,
          { down: WM_LBUTTONDOWN, move: WM_MOUSEMOVE, up: WM_LBUTTONUP }[type],
          type === "up" ? 0 : 1,
          packCoords(x, y),
        );
      }
      await Bun.sleep(60);
    }
    await drag("down", 0);
    await drag("move", 20);
    await drag("move", 65);
    await drag("up", 65);
    const resized = await bounds("tabs");
    assert.ok(resized.dx > strip.dx + 30, JSON.stringify(resized));
    await command("CmdToggleMenuBar");
    await command("CmdToggleSidebar");
    const sidebar = await bounds("sidebarTop");
    assert.ok(sidebar.visible && sidebar.x >= resized.x + resized.dx, JSON.stringify(sidebar));
    assert.equal((await bounds("tabs")).y, (await bounds("canvas")).y);
    await command("CmdToggleSidebar");
    await command("CmdToggleMenuBar");
    await command("CmdToggleCaption");
    assert.ok((await bounds("tabs")).visible);
    assert.equal((await bounds("tabs")).y, (await bounds("canvas")).y);
    await command("CmdToggleCaption");
    await command("CmdStripGroupNew");
    await command("CmdStripGroupToggle");
    assert.ok(!(await rows()).some((r) => r.title === target.title), "collapsed group still visible");
    await command("CmdToggleFullscreen");
    assert.ok(!(await bounds("tabs")).visible, "tabs visible in fullscreen");
    await command("CmdToggleFullscreen");
    assert.equal((await bounds("tabs")).dx, resized.dx);
    await command("CmdToggleVerticalTabs");
    await command("CmdToggleVerticalTabs off");
    assert.equal((await bounds("canvas")).dx, original.dx);
    assert.ok((await bounds("tabs")).dy < strip.dy);
    await command("CmdToggleVerticalTabs");
    assert.equal((await bounds("tabs")).dx, resized.dx);
    await client.request(C.TestInvokeCommand, ["WM_CLOSE"]);
    assert.ok(await waitForExit(proc));
    const saved = readFileSync(join(dir, "SumatraPDF-settings.txt"), "utf8");
    assert.ok(/^VerticalTabs = true$/m.test(saved));
    assert.ok(Number(saved.match(/^VerticalTabsWidth = (\d+)$/m)?.[1]) > 190);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) await runStandalone(testit);
