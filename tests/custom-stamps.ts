// Stamps setting: each custom text stamp is a command (context menu Stamps
// submenu, command palette, optional Key) that places a stamp annotation
// showing its text: ${date}, ${time} and ${user} filled in, \n a new line, in
// any script. MuPDF draws it (ext/patches/0120): /Name /SumatraText with the
// text in /Contents. Manage Stamps edits the list (TestManageStamps).
//
// Run: bun tests/custom-stamps.ts [--no-build] [-ng]

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { inflateSync } from "node:zlib";
import { ControlClient, ControlCommand } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { assemblePdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { postMessage, sendText, sleep, WM_KEYDOWN } from "./winapi.ts";
import { killAndWait, launchControlled, paletteSetText, waitForPalette, paletteState } from "./win-automation.ts";

const VK_RETURN = 0x0d;
const VK_ESCAPE = 0x1b;
const kWaitMs = 8000 * SLOW_BUILD_FACTOR;

const SETTINGS = `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
Annotations [
	DefaultAuthor = Tester
]
Stamps [
	[
		Text = APPROVED
	]
	[
		Text = Checked \${date}\\nby \${user}
		Color = #0000c0
	]
	[
		Text = Одобрено
	]
]
`;

function fail(msg: string): never {
  throw new Error(`custom-stamps: ${msg}`);
}

// orig counts the query in characters, ng in UTF-8 bytes
async function paletteItems(client: ControlClient, query: string): Promise<number> {
  const lens = [[...query].length, Buffer.byteLength(query)];
  const deadline = Date.now() + 5000;
  for (;;) {
    const state = await paletteState(client);
    if (state.open && lens.includes(state.queryLen)) {
      return state.items;
    }
    if (Date.now() > deadline) {
      fail(`palette state: ${state.raw}`);
    }
    await sleep(50);
  }
}

// types query into a new palette; Enter runs the only match, else Esc closes it
async function runFromPalette(client: ControlClient, frame: number, query: string): Promise<number> {
  const [code, detail] = await client.request(ControlCommand.TestInvokeCommand, ["CmdCommandPalette"]);
  if (code !== 0) {
    fail(`opening the palette for ${query} failed: ${detail}`);
  }
  const handles = await waitForPalette(client, frame, kWaitMs);
  if (!handles.edit) {
    fail(`palette did not open for ${query}`);
  }
  if (IS_MAC) {
    sendText(0, query);
  } else {
    await paletteSetText(client, handles, query);
  }
  const n = await paletteItems(client, query);
  postMessage(IS_MAC ? frame : handles.edit, WM_KEYDOWN, n === 1 ? VK_RETURN : VK_ESCAPE, 0);
  await pollUntil(
    () => paletteState(client),
    (state) => !state.open,
    { timeoutMs: 5000 * SLOW_BUILD_FACTOR, error: (state) => `custom-stamps: palette did not close: ${state.raw}` },
  );
  return n;
}

type Rect = { dx: number; dy: number };

async function stampRects(client: ControlClient): Promise<Rect[]> {
  const res = await client.request(ControlCommand.TestMarkupAnnots, []);
  const raw = String(res[1] ?? "");
  return [...raw.matchAll(/type=Stamp page=\d+ rect=[^,]+,[^,]+,([^,]+),([^ ]+)/g)].map((m) => ({
    dx: +m[1]!,
    dy: +m[2]!,
  }));
}

async function waitStamps(client: ControlClient, n: number, why: string): Promise<Rect[]> {
  const deadline = Date.now() + kWaitMs;
  for (;;) {
    const r = await stampRects(client);
    if (r.length === n) {
      return r;
    }
    if (Date.now() > deadline) {
      fail(`${why}: ${r.length} stamps, want ${n}`);
    }
    await sleep(50);
  }
}

async function placeStamp(client: ControlClient, frame: number, query: string, nAfter: number): Promise<Rect> {
  if ((await runFromPalette(client, frame, query)) !== 1) {
    fail(`${query} is not a palette command`);
  }
  const rects = await waitStamps(client, nAfter, `after ${query}`);
  return rects[rects.length - 1]!;
}

async function dlg(client: ControlClient, action: string, a1 = "", a2 = ""): Promise<string> {
  const res = await client.request(ControlCommand.TestManageStamps, [action, a1, a2]);
  return String(res[1] ?? "");
}

// the file's Flate streams, inflated
function appearanceStreams(path: string): string[] {
  const buf = readFileSync(path);
  const s = buf.toString("latin1");
  const res: string[] = [];
  for (const m of s.matchAll(/FlateDecode[^]*?stream\r?\n/g)) {
    const start = m.index! + m[0].length;
    const end = s.indexOf("endstream", start);
    try {
      res.push(inflateSync(buf.subarray(start, end)).toString("latin1"));
    } catch {
      // not a stream we can read; the others are enough
    }
  }
  return res;
}

function today(): string {
  const d = new Date();
  const p = (n: number) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())}`;
}

export async function testit(): Promise<void> {
  const dir = tmpPath("custom-stamps");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const settingsPath = join(dir, "SumatraPDF-settings.txt");
  writeFileSync(settingsPath, SETTINGS);
  const pdf = join(dir, "blank.pdf");
  writeFileSync(
    pdf,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    ]),
    "latin1",
  );

  const { proc, client, frame } = await launchControlled(["-appdata", dir, pdf], { saveSettings: true });
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);

    // only the stamps are commands, not the bare Insert Text Stamp
    if ((await runFromPalette(client, frame, ">Insert Text Stamp")) !== 0) {
      fail("the bare Insert Text Stamp command is listed");
    }

    // the rect fits the text: a longer text is wider, two lines taller
    const approved = await placeStamp(client, frame, ">APPROVED", 1);
    const checked = await placeStamp(client, frame, ">Checked", 2);
    const cyrillic = await placeStamp(client, frame, ">Одобрено", 3);
    if (!(approved.dx > 60 && approved.dy > 20 && approved.dy < 60)) {
      fail(`APPROVED is ${approved.dx}x${approved.dy}`);
    }
    if (!(checked.dy > approved.dy * 1.6)) {
      fail(`a two-line stamp is ${checked.dy} tall, a one-line one ${approved.dy}`);
    }
    if (!(cyrillic.dx > approved.dx * 0.8 && cyrillic.dy === approved.dy)) {
      fail(`the Cyrillic stamp is ${cyrillic.dx}x${cyrillic.dy}, APPROVED ${approved.dx}x${approved.dy}`);
    }

    // undo takes one back
    await client.request(ControlCommand.TestInvokeCommand, ["CmdUndo"]);
    await waitStamps(client, 2, "after undo");
    await client.request(ControlCommand.TestInvokeCommand, ["CmdRedo"]);
    await waitStamps(client, 3, "after redo");

    // saved: the variables are filled in
    await client.request(ControlCommand.TestInvokeCommand, ["CmdSaveAnnotations"]);
    const want = `Checked ${today()}\\nby Tester`;
    const saved = await pollUntil(
      async () => readFileSync(pdf, "latin1"),
      (s) => (s.match(/\/SumatraText/g) ?? []).length === 3 && s.includes(want),
      {
        timeoutMs: 10_000 * SLOW_BUILD_FACTOR,
        error: (s) => `custom-stamps: saved file lacks 3 text stamps or '${want}':\n${s.slice(-3000)}`,
      },
    );
    if (saved.includes("${date}") || saved.includes("${user}")) {
      fail("a variable was saved unexpanded");
    }
    // the appearance is drawn in the stamp's Color (#0000c0)
    if (!appearanceStreams(pdf).some((s) => /^0 0 0?\.75\d* RG$/m.test(s))) {
      fail("no stamp appearance is drawn in #0000c0");
    }

    // Manage Stamps: add one, drop APPROVED, OK writes the setting and the
    // commands follow it
    await client.request(ControlCommand.TestInvokeCommand, ["CmdManageStamps"]);
    await pollUntil(
      () => dlg(client, "state"),
      (s) => s.startsWith("*APPROVED|"),
      { timeoutMs: kWaitMs, error: (s) => `custom-stamps: the dialog did not open with the stamps: ${s}` },
    );
    let st = await dlg(client, "add", "REVIEWED by ${user}", "#008000");
    if (!st.includes("*REVIEWED by ${user}|#008000")) {
      fail(`add: ${st}`);
    }
    await dlg(client, "select", "0");
    st = await dlg(client, "remove");
    if (st.includes("APPROVED|") || !st.startsWith("*REVIEWED")) {
      fail(`remove: ${st}`);
    }
    st = await dlg(client, "down");
    if (!st.split("\n")[1]!.startsWith("*REVIEWED")) {
      fail(`down: ${st}`);
    }
    if ((await dlg(client, "ok")) !== "closed\n") {
      fail("OK did not close the dialog");
    }
    await pollUntil(
      async () => readFileSync(settingsPath, "utf8"),
      // the settings file writes $ as $$
      (s) => /REVIEWED by \$?\$\{user\}/.test(s) && !s.includes("Text = APPROVED"),
      { timeoutMs: kWaitMs, error: (s) => `custom-stamps: the settings file was not updated:\n${s}` },
    );
    if ((await runFromPalette(client, frame, ">APPROVED")) !== 0) {
      fail("the removed stamp is still a command");
    }
    await placeStamp(client, frame, ">REVIEWED", 4);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdSaveAnnotations"]);
    await pollUntil(
      async () => readFileSync(pdf, "latin1"),
      (s) => s.includes("REVIEWED by Tester"),
      { timeoutMs: 10_000 * SLOW_BUILD_FACTOR, error: () => "custom-stamps: the new stamp was not saved" },
    );
    console.log("custom-stamps: OK");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
