// #6795: a wheel event over an inactive document revealed the smart bar,
// but the next mouse poll hid it again and skipped the hover check.
import { strict as assert } from "node:assert";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { cmdId, pollUntil, ROOT, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import {
  canvasBox,
  findAnnotationsWindow,
  findCanvas,
  killAndWait,
  launchControlled,
  ngInput,
  sendCommand,
} from "./win-automation.ts";
import {
  clientToScreen,
  getClassName,
  getCursorPos,
  getForegroundWindow,
  packCoords,
  raiseProcessWindows,
  sendMessage,
  setCursorPos,
  setForegroundWindow,
  setWindowPos,
  sleep,
  windowFromPoint,
  WM_MOUSEWHEEL,
} from "./winapi.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const dir = writeAppdata(
    "issue-6795",
    "UiLanguage = en\nScrollbars = smart\nSmoothScroll = false\nRestoreSession = false\n",
  );
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-zoom", "200", pdf]);
  const cursor = getCursorPos();
  try {
    setWindowPos(frame, 20, 40, 900, 600);
    await client.waitForRenderIdle();
    // Leave the right side of the document exposed beside a modeless window.
    sendCommand(frame, cmdId("CmdFindAnnotation"));
    const tool = await pollUntil(() => findAnnotationsWindow(proc.pid!), Boolean, {
      error: "annotations window didn't open",
    });
    setWindowPos(tool, 25, 50, 370, 460);
    raiseProcessWindows(proc.pid!);
    setForegroundWindow(tool);
    await sleep(250);
    assert.notEqual(getForegroundWindow(), frame, "document still active");

    const canvas = findCanvas(frame);
    const c = await canvasBox(client, canvas);
    const x = c.x + c.w - 120;
    const y = c.y + Math.floor(c.h / 2);
    const pt = clientToScreen(canvas, x, y);
    const edgeX = c.x + c.w - 8;
    const edge = clientToScreen(canvas, edgeX, y);
    if (USE_NG) {
      await ngInput(client, ["move", x, y, 0, 0]);
      await ngInput(client, ["wheel", x, y, -120, 0]);
    } else {
      setCursorPos(pt.x, pt.y);
      assert.equal(windowFromPoint(pt.x, pt.y), canvas, "document covered");
      sendMessage(canvas, WM_MOUSEWHEEL, (-120 << 16) >>> 0, packCoords(pt.x, pt.y));
    }
    // Wait through several 50 ms polls, well within the normal auto-hide delay.
    await sleep(250);
    const layout = String((await client.request(ControlCommand.TestLayout, ["get"]))[1]);
    assert(/findMarkers .* visible=1/.test(layout), "smart bar disappeared right after scrolling");

    if (USE_NG) await ngInput(client, ["move", edgeX, y, 0, 0]);
    else setCursorPos(edge.x, edge.y);
    await sleep(250);
    if (USE_NG) {
      const state = String((await client.request(ControlCommand.TestUiState, []))[1]);
      assert(state.includes("sbV=3/"), "smart bar didn't expand");
    } else {
      assert.equal(
        getClassName(windowFromPoint(edge.x, edge.y)),
        "SUMATRA_OVERLAY_SCROLLBAR",
        "smart bar didn't expand",
      );
    }
    assert.notEqual(getForegroundWindow(), frame, "scrolling or hovering activated the document");
  } finally {
    setCursorPos(cursor.x, cursor.y);
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) await runStandalone(testit);
