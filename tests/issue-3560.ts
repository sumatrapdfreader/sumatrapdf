// Test for issue #3560: "Outline styles were ignored".
//
// A PDF outline entry can ask for a colour (/C) and for bold / italic (/F), and
// the Bookmarks sidebar draws them. Since 3.3 every entry came out plain black:
// mupdf's fz_load_outline() copies the title, the uri and is_open out of the
// outline iterator but drops flags / r / g / b, so the styles never reached us.
//
// The test builds a PDF whose first bookmark is red and bold and whose second
// is blue, then reads the colours of the bookmarks tree straight off the screen.

import { writeFileSync } from "node:fs";
import { ControlCommand } from "./control";
import { IS_MAC } from "./host";
import { tmpPath, assemblePdf, USE_NG, writeAppdata } from "./util";
import { launchControlled, killAndWait } from "./win-automation";
import { captureWindowPixels, findChildWindow, isZoomed, moveWindow, showWindow, sleep, SW_RESTORE } from "./winapi";

// two pages and an outline with a red bold entry and a blue one. PageMode
// UseOutlines so the bookmarks sidebar opens with the document.
function makePdf(): string {
  const objs = [
    `<< /Type /Catalog /Pages 2 0 R /Outlines 5 0 R /PageMode /UseOutlines >>`,
    `<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>`,
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>`,
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>`,
    `<< /Type /Outlines /Count 2 /First 6 0 R /Last 7 0 R >>`,
    `<< /Title (RedBoldRedBoldRedBold) /Parent 5 0 R /Next 7 0 R /Dest [3 0 R /XYZ null null null] /C [1 0 0] /F 2 >>`,
    `<< /Title (BlueBlueBlueBlueBlue BlueBlueBlueBlueBlue BlueBlueBlueBlueBlue) /Parent 5 0 R /Prev 6 0 R /Dest [4 0 R /XYZ null null null] /C [0 0 1] >>`,
  ];
  return assemblePdf(objs);
}

type Tally = { red: number; blue: number; lightBlue: number };
type Px = { w: number; h: number; data: Uint8Array };
type Box = { x: number; y: number; dx: number; dy: number };

// count clearly red and clearly blue pixels. The right half is skipped: page
// numbers there are drawn in the theme's accent colour.
function countColoredText(cap: Px, box?: Box): Tally {
  const res: Tally = { red: 0, blue: 0, lightBlue: 0 };
  const x0 = Math.max(0, box?.x ?? 0);
  const y0 = Math.max(0, box?.y ?? 0);
  const x1 = Math.min(cap.w, x0 + Math.floor((box?.dx ?? cap.w) / 2));
  const y1 = Math.min(cap.h, y0 + (box?.dy ?? cap.h));
  const { w, data } = cap;
  for (let y = y0; y < y1; y++) {
    for (let x = x0; x < x1; x++) {
      const i = (y * w + x) * 4;
      const b = data[i]!;
      const g = data[i + 1]!;
      const r = data[i + 2]!;
      // strong, saturated colours only: anti-aliasing fringes on black text
      // are dark, and the theme's own text colours are not saturated
      if (r > 150 && g < 100 && b < 100) {
        res.red++;
      } else if (b >= 250 && r < 10 && g < 10) {
        res.blue++;
      } else if (b >= 250 && r >= 94 && g >= 94 && r < 150 && g < 150) {
        // #6758: #0000ff on black is only 2.44:1. The solid strokes should
        // reach about #6060ff (4.61:1), still visibly blue.
        res.lightBlue++;
      }
    }
  }
  return res;
}

function treeColors(tree: number): Tally {
  const cap = captureWindowPixels(tree);
  if (!cap) {
    throw new Error("could not capture the bookmarks tree");
  }
  return countColoredText(cap);
}

// ng draws the outline in the frame. The layout rect is in dips.
async function ngBookmarkColors(client: { request: Function }, frame: number): Promise<Tally | null> {
  const raw = String((await client.request(ControlCommand.TestLayout, ["get"]))[1] ?? "");
  const m = /item name=bookmarks visible=1 rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/.exec(raw);
  if (!m || +m[3]! <= 0 || +m[4]! <= 0) {
    return null;
  }
  const scale = Number(/canvasScale=([0-9.]+)/.exec(raw)?.[1] ?? 1) || 1;
  const px = (d: number) => Math.round(d / scale);
  const cap = captureWindowPixels(frame);
  if (!cap) {
    throw new Error("could not capture the bookmarks tree");
  }
  return countColoredText(cap, { x: px(+m[1]!), y: px(+m[2]!), dx: px(+m[3]!), dy: px(+m[4]!) });
}

export async function testit(): Promise<void> {
  // Outline color is painted in the bookmarks tree. An engine page render is blank.
  if (IS_MAC) {
    console.log("SKIP issue-3560: the check reads bookmark pixels with GetWindowDC");
    return;
  }
  const pdf = tmpPath("issue-3560.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  await checkColors(pdf, "Light", false);
  await checkColors(pdf, "Dark", false);
  await checkColors(pdf, "Dark", true);
}

async function checkColors(pdf: string, theme: "Light" | "Dark", wrap: boolean) {
  const dir = writeAppdata("issue-3560", `Theme = ${theme}\nShowToc = true\nTocWrapText = ${wrap}\nSidebarDx = 275\n`);
  const { proc, client, frame } = await launchControlled(["-appdata", dir, pdf]);
  try {
    await client.waitForRenderIdle();
    if (isZoomed(frame)) {
      showWindow(frame, SW_RESTORE);
    }
    moveWindow(frame, 40, 20, 1000, 800);
    await client.waitForRenderIdle();

    const deadline = Date.now() + 5000;
    let tree = 0;
    let n = { red: 0, blue: 0, lightBlue: 0 };
    const ready = () => n.red >= 40 && (theme === "Light" ? n.blue : n.lightBlue) >= 20;
    while (Date.now() < deadline) {
      if (USE_NG) {
        const colors = await ngBookmarkColors(client, frame);
        if (colors) {
          tree = frame;
          n = colors;
        }
      } else {
        tree = findChildWindow(frame, "SysTreeView32");
        if (tree) {
          n = treeColors(tree);
        }
      }
      if (ready()) break;
      await sleep(40);
    }
    if (!tree) {
      throw new Error("the bookmarks tree did not appear");
    }
    if (!ready() || (theme === "Dark" && n.blue >= 20)) {
      throw new Error(`unexpected bookmark colors in ${theme} (wrap=${wrap}): ${JSON.stringify(n)}`);
    }
    console.log(`  ${theme} (wrap=${wrap}): ${JSON.stringify(n)}`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  const { runStandalone } = await import("./util");
  await runStandalone(testit);
}
