// A hidden menu bar must leave a clickable caption menu with or without tabs.
import { strict as assert } from "node:assert";
import { dlopen, FFIType } from "bun:ffi";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { cmdId, pollUntil, ROOT, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommand, waitForContextMenu } from "./win-automation.ts";
import {
  clientToScreen,
  getMenuItemText,
  getPopupMenuHandle,
  MK_LBUTTON,
  packCoords,
  postMessage,
  sendMessage,
  VK_ESCAPE,
  WM_KEYDOWN,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
} from "./winapi.ts";

// The original app uses a native menu without tabs. It has no child HWND.
const user32 =
  IS_WIN && !USE_NG
    ? dlopen("user32.dll", {
        GetMenu: { args: [FFIType.u64], returns: FFIType.u64 },
      })
    : null;

async function checkMenu(tabs: boolean, visible: boolean) {
  const dir = writeAppdata(
    "issue-6752",
    `UseTabs = ${tabs}\nShowCaption = true\nShowMenubar = ${visible}\nShowMenubarWithTabs = ${visible}\n`,
  );
  const { proc, client, frame } = await launchControlled(["-appdata", dir, join(ROOT, "ext", "a-zlib", "zlib.3.pdf")]);
  try {
    const waitForBar = async (shown: boolean) =>
      pollUntil(
        async () => {
          await client.waitForRenderIdle();
          return client.layout();
        },
        (l) => {
          const bar = tabs || USE_NG ? l.items.menu.visible : Boolean(user32!.symbols.GetMenu(BigInt(frame)));
          const icon = l.nodes.find((n) => n.path === "caption/0/0");
          return bar === shown && l.items.tabs.visible === tabs && (shown || (icon?.rect.dx ?? 0) > 0);
        },
        { error: (l) => `tabs=${tabs}, expected menu bar=${shown}\n${l.raw}` },
      );
    await waitForBar(visible);
    if (!visible) {
      sendCommand(frame, cmdId("CmdToggleMenuBar"));
      await waitForBar(true);
    }
    sendCommand(frame, cmdId("CmdToggleMenuBar"));
    const layout = await waitForBar(false);
    const icon = layout.nodes.find((n) => n.path === "caption/0/0")?.rect;
    assert.ok(icon && icon.dx > 0);
    // Both apps place the button immediately after the system menu icon.
    const x = icon.x + Math.floor(icon.dx * 1.5);
    const y = icon.y + Math.floor(icon.dy / 2);
    if (!tabs) {
      const title = clientToScreen(frame, x + 3 * icon.dx, y);
      const hit = sendMessage(frame, 0x84, 0, packCoords(title.x, title.y)); // WM_NCHITTEST
      assert.equal(Number(hit), 2, "document title must be draggable (HTCAPTION)");
    }
    postMessage(frame, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(x, y));
    postMessage(frame, WM_LBUTTONUP, 0, packCoords(x, y));
    if (USE_NG) {
      await pollUntil(
        async () => String((await client.request(ControlCommand.TestUiState, []))[1]),
        (state) => state.includes("popup=1"),
        { error: "caption menu did not open" },
      );
    } else {
      const popup = await waitForContextMenu(3000, proc.pid);
      assert.ok(popup, "caption menu did not open");
      assert.equal(getMenuItemText(getPopupMenuHandle(popup), 0), "File");
      postMessage(popup, WM_KEYDOWN, VK_ESCAPE, 0);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  for (const tabs of [false, true]) {
    for (const visible of [false, true]) await checkMenu(tabs, visible);
  }
}

if (import.meta.main) await runStandalone(testit);
