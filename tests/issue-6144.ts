// issue #6144: in a comic (single page, page taller than the window), wheeling
// at the bottom before the next page has rendered queued many GoToNextPage
// calls and skipped 5–10 pages. A burst of wheel-down at the bottom of page 1
// must land on page 2, not far ahead.

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { runStandalone, tmpPath, makeStoredZip, makePng } from "./util.ts";
import { findCanvas, launchControlled, killAndWait, ensureModifierKeysUp, ngInput } from "./win-automation.ts";
import {
  clientToScreen,
  getClientRect,
  localWindowPosArg,
  ngInputTarget,
  packCoords,
  sendMessage,
  setCursorPos,
  sleep,
} from "./winapi.ts";

const WM_MOUSEWHEEL = 0x020a;
const WHEEL_DELTA = 120;
const PAGE_COUNT = 12;

async function currentPage(client: ControlClient): Promise<number> {
  const deadline = Date.now() + 10_000;
  for (;;) {
    const res = await client.request(ControlCommand.TestFavoriteNav, ["page", 0]);
    const m = /OK page=(\d+)/.exec(String(res[1] ?? ""));
    if (m) {
      return +m[1]!;
    }
    if (Date.now() > deadline) {
      throw new Error(`issue-6144: could not read current page: ${String(res[1] ?? "").trim()}`);
    }
    await sleep(40);
  }
}

export async function testComicWheelBurst(mode: "fit-page" | "edge"): Promise<void> {
  const edge = mode === "edge";
  const name = edge ? "issue-6144" : "issue-6636";
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pages = Array.from({ length: PAGE_COUNT }, (_, i) => ({
    name: `${String(i + 1).padStart(3, "0")}.png`,
    data: makePng(400, 900, [40 + i * 10, 40, 200 - i * 8]),
  }));
  const archive = join(dir, edge ? "pages.cbz" : "pages.zip");
  writeFileSync(archive, makeStoredZip(pages));

  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    [
      "RestoreSession = false",
      "ShowStartPage = false",
      "SmoothScroll = true",
      "MouseWheelTurnsPage = false",
      "ScrollbarInSinglePage = false",
      "ScrollEdgeTurnsPage = true",
      "",
    ].join("\n"),
  );

  const { proc, client, frame } = await launchControlled([
    "-appdata",
    appdata,
    "-window-pos",
    localWindowPosArg(),
    "-view",
    "single page",
    "-zoom",
    edge ? "100%" : "fit page",
    ...(edge ? ["-scroll", "0,10000"] : []),
    archive,
  ]);
  try {
    await client.waitForRenderIdle();
    const canvas = findCanvas(frame);
    if (!canvas) {
      throw new Error(`${name}: no canvas`);
    }
    if ((await currentPage(client)) !== 1) {
      throw new Error(`${name}: expected to start on page 1`);
    }
    if (edge) {
      const [, state] = await client.request(ControlCommand.TestScrollState, []);
      if (!(Number(/\by=([\d.]+)/.exec(String(state))?.[1]) > 0)) {
        throw new Error(`${name}: expected to start scrolled to the bottom of page 1: ${state}`);
      }
    }

    const cr = getClientRect(canvas);
    const mid = clientToScreen(canvas, Math.floor(cr.right / 2), Math.floor(cr.bottom / 2));
    setCursorPos(mid.x, mid.y);
    const lp = packCoords(mid.x, mid.y);
    const wp = (-WHEEL_DELTA << 16) >>> 0;
    await ensureModifierKeysUp();
    // ng: one request, as a request per notch is slower than the burst
    const target = ngInputTarget(canvas);
    if (target) {
      await ngInput(client, ["wheel", cr.right >> 1, cr.bottom >> 1, -WHEEL_DELTA, 0, target.hwnd, 10]);
    } else {
      for (let i = 0; i < 10; i++) {
        sendMessage(canvas, WM_MOUSEWHEEL, wp, lp);
      }
    }
    await client.waitForRenderIdle();
    const page = await currentPage(client);
    const expectedPage = edge ? 2 : 11;
    if (page !== expectedPage) {
      throw new Error(`${name}: wheel burst landed on page ${page}, expected ${expectedPage}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await testComicWheelBurst("edge");
}

if (import.meta.main) {
  await runStandalone(testit);
}
