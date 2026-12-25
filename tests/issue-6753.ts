// Right-clicking an empty part of the toolbar offers "Customize Toolbar..." and
// opens the same dialog as Settings > Customize Toolbar...
//
// Run: bun tests/issue-6753.ts [-ng] [--no-build]

import { strict as assert } from "node:assert";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { cmdId, pollUntil, ROOT, runStandalone, USE_NG } from "./util.ts";
import {
  findChildByClass,
  killAndWait,
  launchControlled,
  ngInput,
  openContextMenu,
  sendCommand,
  waitForContextMenu,
} from "./win-automation.ts";
import {
  clientToScreen,
  getMenuItemCount,
  getMenuItemId,
  getMenuItemText,
  getPopupMenuHandle,
  postMessage,
  sleep,
  VK_ESCAPE,
  WM_KEYDOWN,
} from "./winapi.ts";

async function uiState(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestUiState, []))[1] ?? "");
}

async function framesPainted(client: ControlClient): Promise<number> {
  const raw = String((await client.request(ControlCommand.TestPerfStats, []))[1] ?? "");
  return Number(/frames=(\d+)/.exec(raw)?.[1] ?? 0);
}

async function waitDialogOpen(client: ControlClient, what: string): Promise<void> {
  await pollUntil(
    async () => String((await client.request(ControlCommand.TestCustomizeToolbar, ["state"]))[1] ?? ""),
    (state) => !state.startsWith("closed"),
    {
      error: (state) => `${what}: Customize Toolbar dialog did not open (state: ${state.trim() || "empty"})`,
      timeoutMs: 4000,
    },
  );
  await client.request(ControlCommand.TestCustomizeToolbar, ["cancel"]);
}

async function toolbarBlankPoint(client: ControlClient): Promise<{ x: number; y: number }> {
  const layout = await client.layout();
  const tb = layout.items.toolbar;
  assert.ok(tb && tb.visible && tb.rect.dx > 0 && tb.rect.dy > 0, `no toolbar in layout:\n${layout.raw}`);
  // well past the default buttons (which end around 740 dips at this width) and
  // far enough from the right edge for a 100-dip click inside the 200-dip menu
  return {
    x: tb.rect.x + tb.rect.dx - 250,
    y: tb.rect.y + Math.floor(tb.rect.dy / 2),
  };
}

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    return;
  }
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const { proc, client, frame } = await launchControlled(["-window-pos", "1100x650@40x40", pdf]);
  try {
    await client.waitForRenderIdle();
    const pt = await toolbarBlankPoint(client);
    if (USE_NG) {
      await ngInput(client, ["click", pt.x, pt.y, 1, 0]);
      await pollUntil(
        () => uiState(client),
        (s) => / popup=1/.test(s),
        { error: (s) => `ng: toolbar context menu did not open:\n${s}`, timeoutMs: 3000 },
      );
      await pollUntil(
        () => framesPainted(client),
        (n) => n > 0,
        {
          error: "ng: toolbar context menu was never painted",
          timeoutMs: 3000,
        },
      );
      // the menu opens its first row 18 dips below the click
      await ngInput(client, ["click", pt.x + 90, pt.y + 18, 0, 0]);
      await waitDialogOpen(client, "ng");
    } else {
      const toolbar = findChildByClass(frame, "SUMATRA_VIRT_TOOLBAR");
      assert.ok(toolbar, "orig: no toolbar window");
      const screen = clientToScreen(frame, pt.x, pt.y);
      openContextMenu(toolbar, screen.x, screen.y);
      const popup = await waitForContextMenu(3000, proc.pid);
      assert.ok(popup, "orig: toolbar context menu did not open");
      const hmenu = getPopupMenuHandle(popup);
      assert.ok(hmenu, "orig: no popup menu handle");
      assert.equal(getMenuItemCount(hmenu), 1);
      const title = getMenuItemText(hmenu, 0).replaceAll("&", "");
      assert.equal(title, "Customize Toolbar...");
      const id = getMenuItemId(hmenu, 0);
      assert.equal(id, cmdId("CmdCustomizeToolbar"));
      postMessage(popup, WM_KEYDOWN, VK_ESCAPE, 0);
      await sleep(200);
      sendCommand(frame, id);
      await waitDialogOpen(client, "orig");
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
