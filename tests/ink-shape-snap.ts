// Ink: hold the pen still at the end of a stroke and it snaps to the clean
// shape it resembles. A rough rectangle becomes a Square annotation, a circle a
// Circle, a triangle a Polygon and a straight stroke a Line, in the ink's
// color. Lifting without holding, or holding on a scribble, keeps the ink.
// The recognizer itself is covered by InkShapes_ut.cpp.
//
// Run: bun tests/ink-shape-snap.ts [-ng] [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { cmdId, makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import {
  clientToScreen,
  getClientRect,
  MK_LBUTTON,
  packCoords,
  sendMessage,
  setCursorPos,
  sleep,
  WM_COMMAND,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";
import { findCanvas, killAndWait, launchControlled, ngInput } from "./win-automation.ts";

const name = "ink-shape-snap";

type Point = { x: number; y: number };

async function dump(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestMarkupAnnots, []))[1] ?? "");
}

function annotTypes(raw: string): string[] {
  return [...raw.matchAll(/^type=(\S+)/gm)].map((m) => m[1]!);
}

function snapShape(raw: string): number {
  return +(/inkSnap shape=(\d+)/.exec(raw)?.[1] ?? -1);
}

async function down(client: ControlClient, canvas: number, p: Point): Promise<void> {
  if (USE_NG) {
    await ngInput(client, ["move", p.x, p.y, 0, 0]);
    await ngInput(client, ["down", p.x, p.y, 0, 0]);
    return;
  }
  const s = clientToScreen(canvas, p.x, p.y);
  setCursorPos(s.x, s.y);
  sendMessage(canvas, WM_MOUSEMOVE, 0, packCoords(p.x, p.y));
  sendMessage(canvas, WM_LBUTTONDOWN, MK_LBUTTON, packCoords(p.x, p.y));
  await sleep(50);
}

async function move(client: ControlClient, canvas: number, p: Point): Promise<void> {
  if (USE_NG) {
    await ngInput(client, ["move", p.x, p.y, 1, 0]);
    return;
  }
  sendMessage(canvas, WM_MOUSEMOVE, MK_LBUTTON, packCoords(p.x, p.y));
}

async function up(client: ControlClient, canvas: number, p: Point): Promise<void> {
  if (USE_NG) {
    await ngInput(client, ["up", p.x, p.y, 0, 0]);
  } else {
    sendMessage(canvas, WM_LBUTTONUP, 0, packCoords(p.x, p.y));
  }
  await sleep(150);
}

// the outline through corners, a point every few pixels, with a little wobble
function outline(corners: Point[], close: boolean): Point[] {
  const out: Point[] = [];
  const segs = close ? corners.length : corners.length - 1;
  let seed = 7;
  const wobble = () => {
    seed = (seed * 1103515245 + 12345) & 0x7fffffff;
    return (seed % 5) - 2;
  };
  for (let i = 0; i < segs; i++) {
    const a = corners[i]!;
    const b = corners[(i + 1) % corners.length]!;
    for (let t = 0; t < 20; t++) {
      out.push({
        x: Math.round(a.x + ((b.x - a.x) * t) / 20) + wobble(),
        y: Math.round(a.y + ((b.y - a.y) * t) / 20) + wobble(),
      });
    }
  }
  const end = close ? corners[0]! : corners[corners.length - 1]!;
  out.push({ x: end.x, y: end.y });
  return out;
}

function circle(c: Point, r: number): Point[] {
  const out: Point[] = [];
  for (let i = 0; i <= 60; i++) {
    const a = (2 * Math.PI * i) / 60 - 1.3;
    out.push({ x: Math.round(c.x + r * Math.cos(a)), y: Math.round(c.y + r * Math.sin(a)) });
  }
  return out;
}

// draws the stroke; hold: stays still at its end long enough to snap
async function stroke(client: ControlClient, canvas: number, pts: Point[], hold: boolean): Promise<number> {
  await down(client, canvas, pts[0]!);
  for (const p of pts.slice(1)) {
    await move(client, canvas, p);
  }
  let shape = 0;
  if (hold) {
    // the app snaps after 550 ms still (kInkHoldMs); under load its tick runs
    // late, so wait for the snap rather than a fixed time
    const deadline = Date.now() + 3000;
    await sleep(600);
    shape = snapShape(await dump(client));
    while (shape === 0 && Date.now() < deadline) {
      await sleep(100);
      shape = snapShape(await dump(client));
    }
  }
  await up(client, canvas, pts[pts.length - 1]!);
  return shape;
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "blank.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  // Each recognition case needs its own annotation, including adjacent freehand strokes.
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), "Annotations [\n  InkGroupDelay = 0\n]\n");
  const { proc, client, frame } = await launchControlled([
    "-appdata",
    dir,
    "-view",
    "single page",
    "-zoom",
    "fit page",
    pdf,
  ]);
  try {
    await client.waitForRenderIdle();
    const canvas = findCanvas(frame);
    const r = getClientRect(canvas);
    const c = { x: Math.floor(r.right / 2), y: Math.floor(r.bottom / 2) };
    // the Edit menu's Ink: a command without a position starts the ink tool
    sendMessage(frame, WM_COMMAND, cmdId("CmdCreateAnnotInk"), 0);
    await pollUntil(
      () => dump(client),
      (s) => /inkPlacement active=1/.test(s),
      { error: `${name}: the ink tool didn't start` },
    );

    const rect = outline(
      [
        { x: c.x - 90, y: c.y - 150 },
        { x: c.x + 90, y: c.y - 150 },
        { x: c.x + 90, y: c.y - 60 },
        { x: c.x - 90, y: c.y - 60 },
      ],
      true,
    );
    const tri = outline(
      [
        { x: c.x, y: c.y - 40 },
        { x: c.x + 80, y: c.y + 60 },
        { x: c.x - 80, y: c.y + 60 },
      ],
      true,
    );
    const line = outline(
      [
        { x: c.x - 100, y: c.y + 90 },
        { x: c.x + 100, y: c.y + 140 },
      ],
      false,
    );
    const scribble: Point[] = [];
    for (let i = 0; i < 30; i++) {
      scribble.push({ x: c.x - 100 + i * 7, y: c.y + 170 + (i % 2 ? 0 : 25) });
    }
    // InkShapeKind: 1 line, 2 rect, 3 ellipse, 4 polygon
    const cases: [string, Point[], boolean, number, string][] = [
      ["rectangle", rect, true, 2, "Square"],
      ["circle", circle({ x: c.x + 150, y: c.y }, 50), true, 3, "Circle"],
      ["triangle", tri, true, 4, "Polygon"],
      ["line", line, true, 1, "Line"],
      ["scribble", scribble, true, 0, "Ink"],
      ["rectangle without a hold", rect, false, 0, "Ink"],
    ];
    const fails: string[] = [];
    for (const [what, pts, hold, wantShape, wantType] of cases) {
      const before = annotTypes(await dump(client)).length;
      const shape = await stroke(client, canvas, pts, hold);
      if (hold && shape !== wantShape) {
        fails.push(`${what}: held, it snapped to ${shape}, want ${wantShape}`);
      }
      const after = await pollUntil(
        () => dump(client),
        (s) => annotTypes(s).length > before,
        { timeoutMs: 3000, error: `${name}: ${what} made no annotation` },
      );
      const types = annotTypes(after);
      if (types.length !== before + 1 || types[types.length - 1] !== wantType) {
        fails.push(`${what}: made ${types.slice(before).join(",")}, want ${wantType}`);
      }
      if (!/inkPlacement active=1/.test(after)) {
        fails.push(`${what}: the ink tool turned off`);
      }
    }
    if (fails.length > 0) {
      throw new Error(`${name}:\n  ${fails.join("\n  ")}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
