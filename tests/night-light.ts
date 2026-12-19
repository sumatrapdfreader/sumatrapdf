// Night light: Toggle Night Light renders pages warmer, less blue and a little
// less green, by FixedPageUI.NightLightStrength. At the default 50 a white
// page becomes a cream of about (255, 230, 185); off again, it is white.
//
// Run: bun tests/night-light.ts [-ng] [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { cmdId, makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { captureWindowPixels, getClientRect } from "./winapi.ts";
import { findCanvas, killAndWait, launchControlled, readMenuBarTree, sendCommandSync } from "./win-automation.ts";

const name = "night-light";

type Rgb = { r: number; g: number; b: number };

// the middle of the canvas: the blank page at fit page
function pageColor(canvas: number): Rgb | null {
  const px = captureWindowPixels(canvas);
  if (!px) {
    return null;
  }
  const i = (Math.floor(px.h / 2) * px.w + Math.floor(px.w / 2)) * 4;
  return { r: px.data[i + 2]!, g: px.data[i + 1]!, b: px.data[i]! };
}

function near(c: Rgb, want: Rgb): boolean {
  return Math.abs(c.r - want.r) <= 3 && Math.abs(c.g - want.g) <= 3 && Math.abs(c.b - want.b) <= 3;
}

async function waitColor(client: ControlClient, canvas: number, want: Rgb, what: string): Promise<void> {
  let last: Rgb | null = null;
  await pollUntil(
    async () => {
      await client.waitForRenderIdle();
      last = pageColor(canvas);
      return last;
    },
    (c) => !!c && near(c, want),
    { error: () => `${name}: ${what}: page is ${JSON.stringify(last)}, want ${JSON.stringify(want)}` },
  );
}

// whether View > Night Light is checked
async function menuChecked(client: ControlClient, frame: number): Promise<boolean> {
  if (USE_NG) {
    const raw = String((await client.request(ControlCommand.TestMainMenu, []))[1] ?? "");
    const row = raw.split("\n").find((l) => l.split("\t")[2] === "CmdToggleNightLight");
    if (!row) {
      throw new Error(`${name}: no Night Light in the menu bar`);
    }
    return row.split("\t")[4] === "1";
  }
  type Item = { text: string; checked?: boolean; items?: Item[] };
  const flat = (its: Item[]): Item[] => its.flatMap((i) => [i, ...(i.items ? flat(i.items) : [])]);
  const tree = (await readMenuBarTree(frame)) as Item[][];
  // it turned the menu bar on: off again for the next read
  sendCommandSync(frame, cmdId("CmdToggleMenuBar"));
  const it = flat(tree.flat()).find((i) => i.text.replace(/&/g, "").startsWith("Night Light"));
  if (!it) {
    throw new Error(`${name}: no Night Light in the menu bar`);
  }
  return !!it.checked;
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "blank.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  const { proc, client, frame } = await launchControlled(["-view", "single page", "-zoom", "fit page", pdf]);
  try {
    await client.waitForRenderIdle();
    const canvas = findCanvas(frame);
    if (getClientRect(canvas).right <= 0) {
      throw new Error(`${name}: no canvas`);
    }
    const white = { r: 255, g: 255, b: 255 };
    await waitColor(client, canvas, white, "before");
    sendCommandSync(frame, cmdId("CmdToggleNightLight"));
    // strength 50: green * 231/256, blue * 186/256
    await waitColor(client, canvas, { r: 255, g: 230, b: 185 }, "night light on");
    if (!(await menuChecked(client, frame))) {
      throw new Error(`${name}: View > Night Light isn't checked while on`);
    }
    sendCommandSync(frame, cmdId("CmdToggleNightLight"));
    await waitColor(client, canvas, white, "night light off");
    if (await menuChecked(client, frame)) {
      throw new Error(`${name}: View > Night Light is checked while off`);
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
