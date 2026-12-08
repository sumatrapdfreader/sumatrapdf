// With DdeNotifyServer set, SumatraPDF tells that application, as DDE execute
// commands, about the text you select ([TextSelected(path,page,"text")]) and
// where you click a page ([PageClicked(path,page,x,y)]). The DDE request
// [GetSelection] answers with the selection: file, rects and text.
//
// Run: bun tests/dde-notify.ts [-ng] [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { makeTextPdf, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { clickAt, findCanvas, killAndWait, killProcessesNamed, launchControlled } from "./win-automation.ts";
import { ddeRequest, startDdeServer, type DdeServer } from "./winapi.ts";

const name = "dde-notify";
const SERVICE = "SumatraDdeNotifyTest";
const TOPIC = "notify";

async function waitFor(server: DdeServer, re: RegExp, what: string): Promise<RegExpExecArray> {
  const deadline = Date.now() + 10_000 * SLOW_BUILD_FACTOR;
  for (;;) {
    for (const cmd of server.received) {
      const m = re.exec(cmd);
      if (m) {
        return m;
      }
    }
    if (Date.now() > deadline) {
      throw new Error(`${name}: no ${what}; got ${JSON.stringify(server.received)}`);
    }
    await server.pump(50);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    console.log(`SKIP ${name}: DDE is Windows only`);
    return;
  }
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(join(dir, "appdata"), { recursive: true });
  const pdf = join(dir, "notify.pdf");
  // the quotes are escaped in the notification
  writeFileSync(pdf, makeTextPdf('they say "hi" to you'));
  writeFileSync(
    join(dir, "appdata", "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n" +
      `DdeNotifyServer = ${SERVICE}\nDdeNotifyTopic = ${TOPIC}\n`,
  );

  const server = startDdeServer(SERVICE, TOPIC);
  if (!server) {
    throw new Error(`${name}: could not start the DDE server`);
  }
  // [GetSelection] goes to the first SUMATRA server that answers
  await killProcessesNamed("SumatraPDF.exe");
  const { proc, client, frame } = await launchControlled(["-appdata", join(dir, "appdata"), pdf]);
  try {
    await client.waitForRenderIdle();
    const before = ddeRequest("[GetSelection]") ?? "";
    if (!/^error: no selection/.test(before)) {
      throw new Error(`${name}: GetSelection without a selection: ${JSON.stringify(before)}`);
    }

    // a mouse drag over the word, made inside the app
    const drag = await client.request(ControlCommand.TestRotatedTextMouseDrag, ['"hi"', 1]);
    if (drag[0] !== 0) {
      throw new Error(`${name}: could not select '"hi"'\n${drag[1]}`);
    }
    const sel = await waitFor(
      server,
      /^\[TextSelected\("((?:[^"\\]|\\.)*)",(\d+),"((?:[^"\\]|\\.)*)"\)\]$/,
      "TextSelected",
    );
    const path = sel[1]!.replace(/\\(.)/g, "$1");
    if (path.toLowerCase() !== pdf.toLowerCase() || sel[2] !== "1" || !sel[3]!.includes('\\"hi\\"')) {
      throw new Error(`${name}: unexpected ${sel[0]}`);
    }

    const got = (ddeRequest("[GetSelection]") ?? "").replace(/\r\n/g, "\n");
    const rect = /^rect: 1 ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)$/m.exec(got);
    const okPath = got.toLowerCase().includes(`path: ${pdf.toLowerCase()}\n`);
    // the text is 18pt at y 700 (from the bottom): about 80 points from the top
    const okRect = rect && +rect[3]! > 5 && Math.abs(+rect[2]! - 80) < 20;
    if (!okPath || !okRect || !/\ntext: .*"hi"/.test(got)) {
      throw new Error(`${name}: unexpected GetSelection answer\n${got}`);
    }

    // a click on the page, below the text
    const canvas = findCanvas(frame);
    const pos = await client.request(ControlCommand.TestLayout, []);
    // where page 1 is on the canvas
    const m = /page n=1 shown=1 pos=\S+ screen=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(String(pos[1] ?? ""));
    if (!m) {
      throw new Error(`${name}: no page position\n${pos[1]}`);
    }
    const [px, py, pw, ph] = [+m[1]!, +m[2]!, +m[3]!, +m[4]!];
    await clickAt(canvas, px + Math.round(pw / 2), py + Math.round((ph * 3) / 4), 0);
    const click = await waitFor(
      server,
      /^\[PageClicked\("((?:[^"\\]|\\.)*)",(\d+),([\d.]+),([\d.]+)\)\]$/,
      "PageClicked",
    );
    // the middle of a 612 x 792 page, three quarters down
    if (click[2] !== "1" || Math.abs(+click[3]! - 306) > 15 || Math.abs(+click[4]! - 594) > 15) {
      throw new Error(`${name}: unexpected ${click[0]}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
    server.close();
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
