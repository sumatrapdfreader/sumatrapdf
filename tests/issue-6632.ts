// The revealed caption must release capture when a drag ends off its buttons.
import { writeFileSync } from "node:fs";
import { IS_WIN } from "./host.ts";
import { ControlCommand } from "./control.ts";
import { makeOnePagePdf, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import {
  canMoveCursor,
  clientToScreen,
  findChildWindow,
  getCapturedHwnd,
  getCursorPos,
  isWindowVisible,
  MK_LBUTTON,
  packCoords,
  raiseProcessWindows,
  sendMessage,
  setCursorPos,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSELEAVE,
} from "./winapi.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

const WM_CANCELMODE = 0x001f;

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  const pdf = tmpPath("issue-6632.pdf");
  writeFileSync(pdf, makeOnePagePdf(), "latin1");
  const appdata = writeAppdata("issue-6632-settings", "UseTabs = true\nShowCaption = false\nRestoreSession = false\n");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf]);
  const originalCursor = getCursorPos();
  try {
    await client.waitForRenderIdle();
    const overlay = findChildWindow(frame, "SumatraCaptionOverlay");
    if (!overlay) throw new Error("Missing caption overlay");
    const canReveal = canMoveCursor();
    if (!canReveal) {
      // Input messages still reach the child on a headless runner. Show the
      // pinned caption so the frame's buttons are laid out for hit testing.
      const [code, detail] = await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleCaption on"]);
      if (code !== 0) throw new Error(`Could not show caption: ${detail}`);
    }
    for (const edge of ["left", "right"]) {
      if (canReveal) {
        const layout = await client.layout("get");
        const top = clientToScreen(frame, Math.floor(layout.items.frame.rect.dx / 2), 4);
        await pollUntil(
          () => {
            raiseProcessWindows(proc.pid!);
            setCursorPos(top.x, top.y);
            return isWindowVisible(overlay);
          },
          (visible) => visible,
          { error: "The caption overlay did not appear" },
        );
      }
      const layout = await client.layout("get");
      const buttons = layout.nodes.filter((n) => n.kind === "captionBtn" && n.visible);
      buttons.sort((a, b) => a.rect.x - b.rect.x);
      const button = edge === "left" ? buttons[0] : buttons.at(-1);
      if (!button) throw new Error(`No caption button at the ${edge} edge`);
      const { x, y, dx, dy } = button.rect;
      sendMessage(overlay, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(x + Math.floor(dx / 2), y + Math.floor(dy / 2)));
      if (getCapturedHwnd(frame) !== frame) throw new Error(`Pressing the ${edge} button did not capture the mouse`);

      sendMessage(overlay, WM_MOUSELEAVE, 0, 0);
      sendMessage(frame, WM_LBUTTONUP, 0, packCoords(x, y + dy + 20));
      if (getCapturedHwnd(frame))
        throw new Error(`Releasing the ${edge} button off the caption left mouse capture set`);
    }
  } finally {
    sendMessage(frame, WM_CANCELMODE, 0, 0);
    setCursorPos(originalCursor.x, originalCursor.y);
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
