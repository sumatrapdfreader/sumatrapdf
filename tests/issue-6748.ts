// The native hover must continue from the indent through the custom-drawn
// bookmark title and page number, and disappear when the pointer leaves.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { IS_WIN } from "./host";
import { assemblePdf, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util";
import { clickAt, killAndWait, launchControlled } from "./win-automation";
import {
  clientToScreen,
  findVisibleChildWindow,
  getClientRect,
  getCursorPos,
  getWindowRect,
  HWND_TOPMOST,
  readWindowDCRow,
  setCursorPos,
  setWindowPos,
  SWP_NOMOVE,
  SWP_NOSIZE,
  treeGetItemHeight,
  treeGetRoot,
  treeGetSelection,
} from "./winapi";

async function checkHover(theme: string) {
  const dir = writeAppdata("issue-6748", `Theme = ${theme}\nShowTocPageNumbers = true\nSidebarDx = 340\n`);
  const pdf = join(dir, "bookmarks.pdf");
  writeFileSync(
    pdf,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R /Outlines 5 0 R /PageMode /UseOutlines >>",
      "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
      "<< /Type /Outlines /Count 2 /First 6 0 R /Last 7 0 R >>",
      "<< /Title (First) /Parent 5 0 R /Next 7 0 R /Dest [3 0 R /Fit] >>",
      "<< /Title (Second) /Parent 5 0 R /Prev 6 0 R /Dest [4 0 R /Fit] >>",
    ]),
  );
  const cursor = getCursorPos();
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-window-pos", "900x610@40x40", pdf]);
  try {
    await client.waitForRenderIdle();
    const tree = findVisibleChildWindow(frame, "SysTreeView32");
    if (!tree) throw new Error("Bookmarks window missing");
    // Explorer's hot tracking requires the real cursor over the tree.
    setWindowPos(frame, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE, HWND_TOPMOST);
    const { left, top } = getWindowRect(tree);
    const origin = clientToScreen(tree, 0, 0);
    const width = getClientRect(tree).right;
    const height = treeGetItemHeight(tree);
    const y = Math.floor(height * 1.5);
    const pixel = (x: number, rowY: number) => readWindowDCRow(tree, origin.x - left + x, origin.y - top + rowY, 1)[0]!;
    const background = pixel(6, height * 4);
    const right = width - 48;
    setCursorPos(origin.x + 35, origin.y + y);
    await pollUntil(
      () => [pixel(6, y), pixel(right, y)],
      ([indent, label]) => indent !== background && label === indent,
      {
        error: ([indent, label]) =>
          `${theme}: expected full-row hover, background=${background} indent=${indent} label=${label}`,
      },
    );
    setCursorPos(origin.x + 35, origin.y + height * 4);
    await pollUntil(
      () => pixel(right, y),
      (c) => c === background,
      { error: `${theme}: hover did not clear` },
    );

    // #6831: Explorer must not leave a hot strip in the indent when
    // SumatraPDF paints the selected title and page number itself.
    await clickAt(tree, 35, y);
    const selected = treeGetSelection(tree);
    if (!selected || selected === treeGetRoot(tree)) throw new Error("Second bookmark was not selected");
    const first = Math.floor(height / 2);
    setCursorPos(origin.x + 35, origin.y + first);
    await pollUntil(
      () => pixel(6, first),
      (c) => c !== background,
      { error: "First bookmark did not highlight" },
    );
    setCursorPos(origin.x + 35, origin.y + y);
    await pollUntil(
      () => [pixel(6, y), pixel(right, y), pixel(6, first)],
      ([indent, label, previous]) => previous === background && label !== background && indent === label,
      {
        error: ([indent, label]) =>
          `${theme}: selected hover stub, background=${background} indent=${indent} label=${label}`,
      },
    );
  } finally {
    setCursorPos(cursor.x, cursor.y);
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  await checkHover("Light");
  await checkHover("Dark");
}

if (import.meta.main) await runStandalone(testit);
