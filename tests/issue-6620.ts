// Merge PDF must draw the visible part of the bottom row when the window is
// too short to fit the whole row. Red pages let us check the painted thumbnails.

import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { assemblePdf, EXE, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import {
  captureWindowPixels,
  getDpiForWindow,
  getWindowRect,
  setWindowPos,
  SWP_NOACTIVATE,
  SWP_NOMOVE,
  SWP_NOZORDER,
} from "./winapi.ts";

const PAGE_COUNT = 16;

function makeRedPdf(): string {
  const stream = "1 0 0 rg 0 0 140 198 re f";
  const pages = Array.from(
    { length: PAGE_COUNT },
    () => "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 140 198] /Contents 3 0 R /Resources << >> >>",
  );
  const kids = pages.map((_, i) => `${i + 4} 0 R`).join(" ");
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Kids [${kids}] /Count ${PAGE_COUNT} >>`,
    `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`,
    ...pages,
  ]);
}

type Cell = { x: number; y: number; dx: number; dy: number };

function cells(state: string): Cell[] {
  return Array.from(state.matchAll(/(?:rects=|;)\d+:(-?\d+),(-?\d+),(\d+),(\d+):/g), ([, x, y, dx, dy]) => ({
    x: Number(x),
    y: Number(y),
    dx: Number(dx),
    dy: Number(dy),
  }));
}

function paintsPage(shot: ReturnType<typeof captureWindowPixels>, cell: Cell): boolean {
  const x = cell.x + Math.floor(cell.dx / 2);
  const y = cell.y + Math.floor(cell.dy / 4);
  if (!shot || x < 0 || x >= shot.w || y < 0 || y >= shot.h) {
    return false;
  }
  const i = (y * shot.w + x) * 4;
  return shot.data[i + 2]! > 180 && shot.data[i + 1]! < 80 && shot.data[i]! < 80;
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) {
    console.log("SKIP issue-6620: original Win32 Merge PDF window");
    return;
  }
  const pdf = tmpPath("issue-6620.pdf");
  writeFileSync(pdf, makeRedPdf(), "latin1");

  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await client.setNotificationsEnabled(false);
      const [status, opened] = await client.request(ControlCommand.TestMergePdf, ["open", "", 0]);
      const hwnd = Number(/hwnd=(\d+)/.exec(String(opened))?.[1]);
      if (status !== 0 || !hwnd) {
        throw new Error(`issue-6620: Merge PDF did not open: ${opened}`);
      }

      const bounds = getWindowRect(hwnd);
      const width = bounds.right - bounds.left;
      const scale = getDpiForWindow(hwnd) / 96;
      const resize = (height: number) => {
        const flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE;
        if (!setWindowPos(hwnd, 0, 0, width, Math.round(height * scale), flags)) {
          throw new Error(`issue-6620: could not resize Merge PDF to ${height} dips`);
        }
      };

      // Read the cell positions with two full rows, then keep the same width
      // and clip the second row halfway down its thumbnails.
      resize(710);
      const [, state] = await client.request(ControlCommand.TestMergePdf, ["", "", 0]);
      const visible = cells(String(state));
      const first = visible[0];
      const second = visible.find((cell) => first && cell.y > first.y);
      if (!first || !second) {
        throw new Error(`issue-6620: expected two rows before shortening the window: ${state}`);
      }
      resize(520);
      await pollUntil(
        () => {
          const shot = captureWindowPixels(hwnd);
          return { first: paintsPage(shot, first), second: paintsPage(shot, second) };
        },
        ({ first, second }) => first && second,
        {
          error: ({ first, second }) => `issue-6620: first row painted=${first}, partial second row painted=${second}`,
        },
      );
    },
    [pdf],
  );
  console.log("issue-6620: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
