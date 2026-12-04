import { writeFileSync } from "node:fs";
import { IS_WIN } from "./host.ts";
import { assemblePdf, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import {
  clientToScreen,
  CLR_INVALID,
  findVisibleChildWindow,
  getClientRect,
  getScrollInfo,
  getWindowRect,
  readWindowDCRow,
  repaintWindow,
  SB_HORZ,
  sendMessage,
  treeGetItemHeight,
} from "./winapi.ts";

const WM_HSCROLL = 0x0114;
const SB_LINERIGHT = 1;

function makePdf(): string {
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /Outlines 5 0 R /PageMode /UseOutlines >>",
    "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    "<< /Type /Outlines /Count 3 /First 6 0 R /Last 8 0 R >>",
    `<< /Title (${"A long title ".repeat(20)}) /Parent 5 0 R /Next 7 0 R /Dest [3 0 R /Fit] >>`,
    "<< /Title (MMMMMMMMMMMM) /C [1 0 0] /Parent 5 0 R /Prev 6 0 R /Next 8 0 R /Dest [4 0 R /Fit] >>",
    "<< /Title (WWWWWWWWWWWW) /C [0 1 0] /Parent 5 0 R /Prev 7 0 R /Dest [4 0 R /Fit] >>",
  ]);
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;

  const pdf = tmpPath("issue-6650.pdf");
  writeFileSync(pdf, makePdf());
  const appdata = writeAppdata(
    "issue-6650",
    "Theme = Dark\nTocWrapText = false\nShowTocPageNumbers = true\nSidebarDx = 280\n",
  );
  const { client, proc, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.setNotificationsEnabled(false);
    await client.waitForRenderIdle();
    const tree = findVisibleChildWindow(frame, "SysTreeView32");
    if (!tree) throw new Error("Bookmarks window missing");
    repaintWindow(tree);

    const { left, top } = getWindowRect(tree);
    const origin = clientToScreen(tree, 0, 0);
    const rowHeight = treeGetItemHeight(tree);
    const sampleX = origin.x - left + getClientRect(tree).right - 55;
    const sampleWidth = 24;
    const y = (row: number) => origin.y - top + row * rowHeight + Math.floor(rowHeight / 2);
    const background = readWindowDCRow(tree, sampleX, y(3), sampleWidth)[0]!;
    if (background === CLR_INVALID) throw new Error("Could not sample the Bookmarks background");
    const initialPos = getScrollInfo(tree, SB_HORZ).pos;

    for (let i = 0; i < 10; i++) {
      sendMessage(tree, WM_HSCROLL, SB_LINERIGHT, 0);
      repaintWindow(tree);
      const { pos } = getScrollInfo(tree, SB_HORZ);
      for (const row of [1, 2]) {
        // Between the title and the page number, the row must keep the tree background.
        const pixels = readWindowDCRow(tree, sampleX, y(row), sampleWidth);
        if (pixels.some((pixel) => pixel !== background)) {
          throw new Error(`Bookmark row ${row} changed background at horizontal scroll position ${pos}`);
        }
      }
    }
    if (getScrollInfo(tree, SB_HORZ).pos <= initialPos) throw new Error("Bookmarks did not scroll horizontally");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
