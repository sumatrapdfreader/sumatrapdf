import { writeFileSync } from "node:fs";
import { IS_WIN } from "./host.ts";
import { assemblePdf, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import {
  captureWindowDCRegionPixels,
  clientToScreen,
  findVisibleChildWindow,
  getClientRect,
  getScrollInfo,
  getWindowRect,
  repaintWindow,
  SB_HORZ,
  sendMessage,
  treeGetItemHeight,
} from "./winapi.ts";

const WM_HSCROLL = 0x0114;
const SB_LINERIGHT = 1;
const kSampleWidth = 56;

function makePdf(): string {
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R /PageMode /UseOutlines >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    "<< /Type /Outlines /Count 3 /First 5 0 R /Last 7 0 R >>",
    `<< /Title (${"A long title ".repeat(20)}) /Parent 4 0 R /Next 6 0 R /Dest [3 0 R /Fit] >>`,
    "<< /Title (Short title) /Parent 4 0 R /Prev 5 0 R /Next 7 0 R /Dest [3 0 R /Fit] >>",
    "<< /Title (Another title) /Parent 4 0 R /Prev 6 0 R /Dest [3 0 R /Fit] >>",
  ]);
}

function pageNumberPixels(tree: number): Uint8Array {
  const { right } = getClientRect(tree);
  const { left, top } = getWindowRect(tree);
  const origin = clientToScreen(tree, 0, 0);
  const rowHeight = treeGetItemHeight(tree);
  // Sample the right side of the short rows, where only the page labels draw.
  const pixels = captureWindowDCRegionPixels(
    tree,
    origin.x - left + right - kSampleWidth,
    origin.y - top + rowHeight,
    kSampleWidth,
    2 * rowHeight,
  );
  if (!pixels) throw new Error("could not capture the Bookmarks page number column");
  return pixels;
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;

  const pdf = tmpPath("issue-6640.pdf");
  writeFileSync(pdf, makePdf());
  const appdata = writeAppdata(
    "issue-6640-appdata",
    "RestoreSession = false\nCheckForUpdates = false\nTheme = Light\nTocWrapText = false\nShowTocPageNumbers = true\n",
  );
  const { client, proc, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.setNotificationsEnabled(false);
    await client.waitForRenderIdle();
    const tree = findVisibleChildWindow(frame, "SysTreeView32");
    if (!tree) throw new Error("Bookmarks window missing");
    repaintWindow(tree);

    const before = getScrollInfo(tree, SB_HORZ).pos;
    for (let i = 0; i < 6; i++) {
      sendMessage(tree, WM_HSCROLL, SB_LINERIGHT, 0);
      // Wait for paint without taking a PrintWindow snapshot, which repaints the tree.
      await Bun.sleep(75);
    }
    if (getScrollInfo(tree, SB_HORZ).pos <= before) throw new Error("Bookmarks did not scroll horizontally");

    const scrolled = pageNumberPixels(tree);
    repaintWindow(tree);
    const repainted = pageNumberPixels(tree);
    let ink = 0;
    let changed = 0;
    for (let i = 0; i < repainted.length; i += 4) {
      if (repainted[i] < 180 && repainted[i + 1] < 180 && repainted[i + 2] < 180) ink++;
      if (
        scrolled[i] !== repainted[i] ||
        scrolled[i + 1] !== repainted[i + 1] ||
        scrolled[i + 2] !== repainted[i + 2]
      ) {
        changed++;
      }
    }
    if (ink === 0) throw new Error("page numbers are missing after a full repaint");
    if (changed !== 0) throw new Error(`horizontal scrolling left stale pixels in the page number column (${changed})`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
