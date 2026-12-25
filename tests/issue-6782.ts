// A restored CHM used the saved frame's screen x as the sidebar's client x.
// In RTL even resizing a PDF could push the sidebar and tabs off screen.
import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { IS_WIN } from "./host.ts";
import { buildChm } from "./issue-2737-make.ts";
import { makePdf, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { clickAt, killAndWait, launchControlled } from "./win-automation.ts";
import {
  clientToScreen,
  findVisibleChildWindow,
  getClientRect,
  getParentWindow,
  getWindowRect,
  MK_LBUTTON,
  packCoords,
  sendMessage,
  setCursorPos,
  setWindowPos,
  showWindow,
  SW_MAXIMIZE,
  SW_RESTORE,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";

// Window messages and ClientToScreen both take the mirrored frame coordinates.
function widenSidebar(frame: number, x: number, y: number, opposite: boolean) {
  const move = (msg: number, dx: number) => {
    const target = x + (opposite ? -dx : dx);
    const p = clientToScreen(frame, target, y);
    setCursorPos(p.x, p.y);
    sendMessage(frame, msg, msg === WM_LBUTTONUP ? 0 : MK_LBUTTON, packCoords(target, y));
  };
  move(WM_LBUTTONDOWN, 0);
  move(WM_MOUSEMOVE, 55);
  move(WM_LBUTTONUP, 55);
}

async function check(rtl: boolean, opposite: boolean, restore: boolean) {
  const file = tmpPath(restore ? "issue-6782.chm" : "issue-6782.pdf");
  if (restore) writeFileSync(file, buildChm(true));
  else writeFileSync(file, makePdf(2, 612, 1, 0), "latin1");
  const session = `SessionData [
  [
    TabStates [
      [
        FilePath = ${file}
        ShowToc = true
        PageNo = 1
      ]
    ]
    TabIndex = 1
    WindowState = ${opposite ? 1 : 2}
    WindowPos = 156 88 960 720
    SidebarDx = 230
  ]
]`;
  const dir = writeAppdata(
    "issue-6782",
    `CheckForUpdates = false
UseTabs = true
AlwaysShowSidebar = true
SidebarDx = 230
SidebarOnRight = ${!opposite}
SidebarOnOppositeSide = ${opposite}
RestoreSession = ${restore}
${restore ? session : ""}`,
  );
  const args = ["-appdata", dir, "-lang", rtl ? "ar" : "en"];
  if (!restore) args.push(file);
  const { proc, client, frame } = await launchControlled(args, { defaultWindowPos: true, saveSettings: restore });
  try {
    const right = rtl !== opposite;
    async function verify() {
      const layout = await pollUntil(
        () => client.layout(),
        (l) => l.items.sidebarTop?.visible && l.items.canvas?.visible,
        { error: (l) => `sidebar missing rtl=${rtl} opposite=${opposite} restore=${restore}\n${l.raw}` },
      );
      const side = layout.items.sidebarTop.rect;
      const canvas = layout.items.canvas.rect;
      // Win32's frame coordinates are mirrored in RTL. GPUI reports physical positions.
      const [first, last] = (USE_NG ? right : opposite) ? [canvas, side] : [side, canvas];
      assert(first.x >= 0 && first.x <= 2 && first.dx > 0 && last.dx > 0, layout.raw);
      assert(last.x >= first.x + first.dx && last.x - first.x - first.dx < 32, layout.raw);
      if (USE_NG) return;
      const width = getClientRect(frame).right;
      assert(Math.abs(last.x + last.dx - width) <= 2, layout.raw);
      const tabs = layout.items.tabs.rect;
      assert(tabs.x >= 0 && tabs.x + tabs.dx <= width, layout.raw);
      const tree = findVisibleChildWindow(frame, "SysTreeView32");
      assert(tree, "missing bookmarks tree");
      const panel = getParentWindow(tree);
      const doc = getWindowRect(findVisibleChildWindow(frame, "SUMATRA_PDF_CANVAS"));
      const box = getWindowRect(panel);
      assert(right ? box.left >= doc.right : box.right <= doc.left, layout.raw);
      const header = layout.nodes.filter((n) => n.visible && n.path.startsWith("sidebarTop/0/"));
      const close = header.find((n) => n.kind === "virtCtrlCloseButton")!.rect;
      const icons = header.filter((n) => n.kind === "virtCtrlIconButton");
      assert(icons.length >= 3);
      for (const { rect: icon } of icons) {
        assert(rtl ? close.x + close.dx <= icon.x : icon.x + icon.dx <= close.x, layout.raw);
      }
      return { panel, close, side, splitterX: Math.floor((first.x + first.dx + last.x) / 2) };
    }

    await client.waitForRenderIdle();
    await verify();
    if (!IS_WIN) return;
    if (restore && !opposite) {
      showWindow(frame, SW_RESTORE);
      await verify();
    }
    setWindowPos(frame, 100, 100, 930, 690);
    await client.waitForRenderIdle();
    await verify();
    showWindow(frame, SW_MAXIMIZE);
    await client.waitForRenderIdle();
    const result = await verify();
    if (result) {
      const { panel, side, splitterX } = result;
      widenSidebar(frame, splitterX, side.y + 100, opposite);
      await pollUntil(
        () => client.layout(),
        (l) => l.items.sidebarTop.rect.dx >= side.dx + 50,
        { error: (l) => `splitter drag failed rtl=${rtl} opposite=${opposite}\n${l.raw}` },
      );
      const { close } = (await verify())!;
      await clickAt(panel, close.x + (close.dx >> 1), close.y + (close.dy >> 1));
      assert(!(await client.layout()).items.sidebarTop.visible, "sidebar close button missed");
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  for (const rtl of [false, true]) {
    for (const opposite of [false, true]) {
      if (!USE_NG) await check(rtl, opposite, true);
      await check(rtl, opposite, false);
    }
  }
}

if (import.meta.main) await runStandalone(testit);
