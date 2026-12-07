// The laser pointer's trail: with Toggle Laser Pointer on, a drag draws a
// glowing red line over the page that fades away by itself, and a press that
// doesn't move is still a click (here it turns a presentation's page).
// Turning the laser off clears the trail.
//
// Run: bun tests/laser-trail.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { cmdId, makeBlankPdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import {
  captureWindowPixels,
  clientToScreen,
  getClientRect,
  MK_LBUTTON,
  packCoords,
  sendMessage,
  setCursorPos,
  sleep,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";
import { clickAt, findCanvas, killAndWait, launchControlled, ngInput, sendCommandSync } from "./win-automation.ts";

const name = "laser-trail";

type Point = { x: number; y: number };

type TrailState = {
  active: boolean;
  pressed: boolean;
  drawing: boolean;
  strokes: number;
  points: number;
  raw: string;
};

async function trailState(client: ControlClient): Promise<TrailState | null> {
  const res = await client.request(ControlCommand.TestMarkupAnnots, []);
  const raw = String(res[1] ?? "");
  const m = /laserTrail active=(\d+) pressed=(\d+) drawing=(\d+) strokes=(\d+) points=(\d+)/.exec(raw);
  if (!m) {
    return null;
  }
  return {
    active: m[1] === "1",
    pressed: m[2] === "1",
    drawing: m[3] === "1",
    strokes: +m[4]!,
    points: +m[5]!,
    raw: m[0],
  };
}

async function waitForTrail(client: ControlClient, ok: (s: TrailState) => boolean, what: string): Promise<TrailState> {
  const s = await pollUntil(
    () => trailState(client),
    (s) => !!s && ok(s),
    { timeoutMs: 5_000 * SLOW_BUILD_FACTOR, error: (s) => `${name}: ${what}: ${s?.raw ?? "no laserTrail line"}` },
  );
  return s!;
}

async function currentPage(client: ControlClient): Promise<number> {
  return (await client.chapterInfo()).page;
}

function ngMouse(client: ControlClient, kind: string, p: Point, button: number): Promise<void> {
  return ngInput(client, [kind, p.x, p.y, button, 0]);
}

async function drawStroke(client: ControlClient, canvas: number, points: Point[]): Promise<void> {
  const first = points[0]!;
  const last = points[points.length - 1]!;
  if (USE_NG) {
    await ngMouse(client, "down", first, 0);
    for (let i = 1; i < points.length; i++) {
      await ngMouse(client, "move", points[i]!, 1);
    }
    await ngMouse(client, "up", last, 0);
    return;
  }
  const screen = clientToScreen(canvas, first.x, first.y);
  setCursorPos(screen.x, screen.y);
  sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(first.x, first.y));
  // let SetCapture's physical-cursor move settle before the path
  await sleep(50);
  for (let i = 1; i < points.length; i++) {
    const p = points[i]!;
    sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, packCoords(p.x, p.y));
  }
  sendMessage(canvas, WM_LBUTTONUP, 0, packCoords(last.x, last.y));
}

async function click(client: ControlClient, canvas: number, p: Point): Promise<void> {
  if (USE_NG) {
    await ngMouse(client, "click", p, 0);
    return;
  }
  await clickAt(canvas, p.x, p.y, 0);
}

// laser-red pixels (the core and glow) inside r, in canvas pixels
function redPixels(canvas: number, r: { x0: number; y0: number; x1: number; y1: number }): number {
  const cap = captureWindowPixels(canvas);
  if (!cap) {
    throw new Error(`${name}: could not capture the canvas`);
  }
  let n = 0;
  for (let y = Math.max(0, r.y0); y < Math.min(cap.h, r.y1); y++) {
    for (let x = Math.max(0, r.x0); x < Math.min(cap.w, r.x1); x++) {
      const i = (y * cap.w + x) * 4;
      const b = cap.data[i]!;
      const g = cap.data[i + 1]!;
      const red = cap.data[i + 2]!;
      if (red > 200 && g < 120 && b < 120) {
        n++;
      }
    }
  }
  return n;
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "blank.pdf");
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(pdf, makeBlankPdf(3), "latin1");
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n",
  );

  const { proc, client, frame } = await launchControlled([
    "-appdata",
    appdata,
    "-view",
    "single page",
    "-zoom",
    "fit page",
    pdf,
  ]);
  try {
    await client.waitForRenderIdle();
    const canvas = findCanvas(frame);
    const rc = getClientRect(canvas);
    const c = { x: Math.floor(rc.right / 2), y: Math.floor(rc.bottom / 2) };
    const stroke = [
      { x: c.x - 80, y: c.y - 40 },
      { x: c.x - 40, y: c.y + 30 },
      { x: c.x, y: c.y - 30 },
      { x: c.x + 40, y: c.y + 30 },
      { x: c.x + 80, y: c.y - 40 },
    ];
    const area = { x0: c.x - 100, y0: c.y - 60, x1: c.x + 100, y1: c.y + 60 };

    let s = await waitForTrail(client, (s) => !s.active, "laser starts off");
    const before = redPixels(canvas, area);

    // 1. a drag draws a trail, which is painted over the page
    sendCommandSync(frame, cmdId("CmdToggleLaserPointer"));
    s = await waitForTrail(client, (s) => s.active, "laser didn't turn on");
    await drawStroke(client, canvas, stroke);
    s = await waitForTrail(client, (s) => s.strokes === 1 && !s.pressed && !s.drawing, "drag didn't draw a stroke");
    if (s.points < stroke.length) {
      throw new Error(`${name}: stroke has ${s.points} points, want at least ${stroke.length}: ${s.raw}`);
    }
    const drawn = await pollUntil(
      async () => redPixels(canvas, area),
      (n) => n > before + 200,
      { timeoutMs: 2_000 * SLOW_BUILD_FACTOR, error: (n) => `${name}: trail not painted: ${before} -> ${n} red px` },
    );
    console.log(`${name}: trail painted (${before} -> ${drawn} red px)`);

    // 2. it fades away by itself: held ~1 s, then fades over ~0.6 s
    s = await waitForTrail(client, (s) => s.strokes === 0, "trail didn't fade away");
    const after = await pollUntil(
      async () => redPixels(canvas, area),
      (n) => n <= before + 20,
      { timeoutMs: 2_000 * SLOW_BUILD_FACTOR, error: (n) => `${name}: faded trail still painted: ${n} red px` },
    );
    console.log(`${name}: trail faded (${after} red px)`);

    // 3. turning the laser off clears a trail at once
    await drawStroke(client, canvas, stroke);
    await waitForTrail(client, (s) => s.strokes === 1, "second drag didn't draw a stroke");
    sendCommandSync(frame, cmdId("CmdToggleLaserPointer"));
    await waitForTrail(client, (s) => !s.active && s.strokes === 0, "laser off didn't clear the trail");

    // 4. in a presentation a drag draws instead of turning the page, and a
    // press that doesn't move still turns it
    sendCommandSync(frame, cmdId("CmdTogglePresentationMode"));
    await sleep(500);
    await client.waitForRenderIdle();
    sendCommandSync(frame, cmdId("CmdToggleLaserPointer"));
    await waitForTrail(client, (s) => s.active, "laser didn't turn on in presentation");
    const prc = getClientRect(canvas);
    const pc = { x: Math.floor(prc.right / 2), y: Math.floor(prc.bottom / 2) };
    const pstroke = stroke.map((p) => ({ x: p.x - c.x + pc.x, y: p.y - c.y + pc.y }));
    const page0 = await currentPage(client);
    await drawStroke(client, canvas, pstroke);
    const drawnAt = Date.now();
    await waitForTrail(client, (s) => s.strokes === 1, "drag in presentation didn't draw");
    const page1 = await currentPage(client);
    if (page1 !== page0) {
      throw new Error(`${name}: a laser drag turned the page ${page0} -> ${page1}`);
    }
    await click(client, canvas, pc);
    const page2 = await pollUntil(
      () => currentPage(client),
      (p) => p === page0 + 1,
      {
        timeoutMs: 3_000 * SLOW_BUILD_FACTOR,
        error: (p) => `${name}: a still click didn't turn the page: ${page0} -> ${p}`,
      },
    );
    console.log(`${name}: drag kept page ${page0}, click turned it to ${page2}`);

    // 5. the trail belongs to the page it was drawn on: turning the page
    // clears it. Single page view turns it without moving the viewport.
    const s5 = await waitForTrail(client, () => true, "no state after the page turn");
    const elapsed = Date.now() - drawnAt;
    // past the hold time the stroke may have faded on its own instead
    if (elapsed < 900) {
      await pollUntil(
        async () => (await trailState(client))?.strokes ?? -1,
        (n) => n === 0,
        { timeoutMs: 900 - elapsed, error: () => `${name}: turning the page kept the trail: ${s5.raw}` },
      );
      console.log(`${name}: the page turn cleared the trail`);
    } else {
      console.log(`${name}: too slow (${elapsed} ms) to tell a page-turn clear from the fade, skipped`);
    }
  } finally {
    await killAndWait(proc);
  }
  console.log(`OK ${name}`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
