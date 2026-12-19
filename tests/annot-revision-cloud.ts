// A revision cloud (#6701): the Cloudy Border chip of a square, circle or
// polygon goes plain, small scallops, large scallops and back to plain, and the
// saved file keeps the border effect (/BE << /S /C /I 1|2 >>).
//
// Run: bun tests/annot-revision-cloud.ts [-ng] [--no-build]

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { cmdId, makeBlankPdf, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { findTopWindow, packCoords, sendMessage, sleep, WM_COMMAND } from "./winapi.ts";
import { clickAt, killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const name = "annot-revision-cloud";

type Rect = { x: number; y: number; dx: number; dy: number };

function parseRect(m: RegExpExecArray | null): Rect {
  if (!m) {
    return { x: 0, y: 0, dx: 0, dy: 0 };
  }
  return { x: +m[1]!, y: +m[2]!, dx: +m[3]!, dy: +m[4]! };
}

async function toolbarDump(client: ControlClient): Promise<string> {
  const res = await client.request(ControlCommand.TestMarkupAnnots, []);
  const raw = String(res[1] ?? "");
  const m = /annotEditToolbar .*/.exec(raw);
  if (res[0] !== 0 || !m) {
    throw new Error(`${name}: could not read toolbar state\n${raw}`);
  }
  return m[0]!;
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "blank.pdf");
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(pdf, makeBlankPdf(), "latin1");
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
    await client.setNotificationsEnabled(false);
    sendCommandSync(frame, cmdId("CmdToggleEditPDF"));
    // the point form creates immediately and selects the annotation
    sendMessage(frame, WM_COMMAND, cmdId("CmdCreateAnnotSquare"), packCoords(150, 300));
    await client.waitForRenderIdle();

    let dump = await toolbarDump(client);
    // after the colors, before the note
    if (!/items=color,interiorColor,cloud,/.test(dump)) {
      throw new Error(`${name}: no cloud chip after the colors: ${dump}`);
    }
    const tip = /[=;]cloud:-?\d+,-?\d+,\d+,\d+:([^;\n]*)/.exec(dump)?.[1];
    if (tip !== "Cloudy Border") {
      throw new Error(`${name}: cloud chip tooltip is "${tip}", want "Cloudy Border"`);
    }
    if (!/ cloud=0 /.test(dump)) {
      throw new Error(`${name}: a new square is cloudy: ${dump}`);
    }

    const clickCloud = async () => {
      const d = await toolbarDump(client);
      const c = parseRect(/[=;]cloud:(-?\d+),(-?\d+),(\d+),(\d+)/.exec(d));
      if (USE_NG) {
        // ng draws the property row in the frame; chip rects are frame client pixels
        await clickAt(frame, c.x + Math.floor(c.dx / 2), c.y + Math.floor(c.dy / 2), 0);
        return;
      }
      const placed = parseRect(/ placed=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(d));
      const tbHwnd = findTopWindow(proc.pid!, "SumatraAnnotEditToolbar");
      if (!tbHwnd) {
        throw new Error(`${name}: property row window not found`);
      }
      await clickAt(tbHwnd, c.x - placed.x + Math.floor(c.dx / 2), c.y - placed.y + Math.floor(c.dy / 2), 0);
    };
    const waitCloud = async (want: number) => {
      const by = Date.now() + 5_000;
      for (;;) {
        dump = await toolbarDump(client);
        const got = +(/ cloud=(\d+)/.exec(dump)?.[1] ?? -1);
        if (got === want) {
          return;
        }
        if (Date.now() > by) {
          throw new Error(`${name}: cloud=${got}, want ${want}: ${dump}`);
        }
        await sleep(50);
      }
    };

    await clickCloud();
    await waitCloud(1);
    await clickCloud();
    await waitCloud(2);
    await clickCloud();
    await waitCloud(0);
    await clickCloud();
    await waitCloud(1);
    await clickCloud();
    await waitCloud(2);

    sendCommandSync(frame, cmdId("CmdSaveAnnotations"));
    const by = Date.now() + 5_000;
    let saved = "";
    for (;;) {
      saved = readFileSync(pdf, "latin1");
      if (saved.includes("/Square")) {
        break;
      }
      if (Date.now() > by) {
        throw new Error(`${name}: the saved file has no Square annotation`);
      }
      await sleep(100);
    }
    const be = /\/BE\s*<<([^>]*)>>/.exec(saved)?.[1] ?? "";
    if (!/\/S\s*\/C\b/.test(be) || !/\/I\s*2\b/.test(be)) {
      throw new Error(`${name}: saved border effect is "<<${be}>>", want /S /C /I 2`);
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
