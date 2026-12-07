// What a PDF's JavaScript asks for is shown, one box at a time, and limited:
// app.alert() shows its text as plain text, app.launchURL() and doc.mailDoc()
// ask first (here: answered No), app.execMenuItem() runs only page moves and
// dialogs (NextPage turns the page, Quit is ignored), and a document gets at
// most 5 boxes and commands, so a loop of alerts can't lock the user out.
//
// Run: bun tests/pdf-script-events.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import {
  enumChildWindows,
  enumWindows,
  getClassName,
  getWindowPid,
  getWindowText,
  isWindowVisible,
  postMessage,
  sleep,
} from "./winapi.ts";
import { killAndWait, launchControlled, ngKey } from "./win-automation.ts";

const name = "pdf-script-events";

const BM_CLICK = 0x00f5;
const VK_ESCAPE = 0x1b;

type ScriptState = {
  shown: number;
  ran: number;
  ignored: number;
  pending: number;
  dropped: number;
  last: string;
  raw: string;
};

async function scriptState(client: ControlClient): Promise<ScriptState | null> {
  const res = await client.request(ControlCommand.TestMarkupAnnots, []);
  const raw = String(res[1] ?? "");
  const m = /pdfScriptEvents shown=(\d+) ran=(\d+) ignored=(\d+) pending=(\d+) dropped=(\d+) last=(.*)/.exec(raw);
  if (!m) {
    return null;
  }
  return {
    shown: +m[1]!,
    ran: +m[2]!,
    ignored: +m[3]!,
    pending: +m[4]!,
    dropped: +m[5]!,
    last: m[6]!,
    raw: m[0],
  };
}

async function waitForState(
  client: ControlClient,
  ok: (s: ScriptState) => boolean,
  what: string,
): Promise<ScriptState> {
  const s = await pollUntil(
    () => scriptState(client),
    (s) => !!s && ok(s),
    { timeoutMs: 5_000 * SLOW_BUILD_FACTOR, error: (s) => `${name}: ${what}: ${s?.raw ?? "no pdfScriptEvents line"}` },
  );
  return s!;
}

// our process has other, hidden dialogs: the box is captioned with the file name
function findScriptBox(pid: number): number {
  let found = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && getClassName(hwnd) === "#32770" && isWindowVisible(hwnd)) {
      if (getWindowText(hwnd).includes("script.pdf")) {
        found = hwnd;
        return false;
      }
    }
    return true;
  });
  return found;
}

// answers the open box: OK for an alert, No for a question
async function answerBox(client: ControlClient, pid: number, button: "OK" | "No"): Promise<void> {
  if (USE_NG) {
    // ng's own box: Esc is OK for an alert and Cancel (= no) for a question
    await ngKey(client, VK_ESCAPE);
    return;
  }
  let box = 0;
  for (const deadline = Date.now() + 5_000 * SLOW_BUILD_FACTOR; !box && Date.now() < deadline;) {
    box = findScriptBox(pid);
    if (!box) {
      await sleep(50);
    }
  }
  if (!box) {
    throw new Error(`${name}: no message box`);
  }
  // a posted WM_COMMAND doesn't reach a message box's button: click it
  let btn = 0;
  enumChildWindows(box, (h) => {
    if (getClassName(h) === "Button" && getWindowText(h).replace("&", "") === button) {
      btn = h;
      return false;
    }
    return true;
  });
  if (!btn) {
    throw new Error(`${name}: message box has no ${button} button`);
  }
  postMessage(btn, BM_CLICK, 0, 0);
}

function makeScriptPdf(): string {
  const js = [
    'app.alert("Hello [click](CmdExit) <b>bold</b>");',
    'app.launchURL("https://example.invalid/page?a=1", false);',
    'this.mailDoc(false, "a@b.example&bcc=evil@x.example", "", "", "Subject", "Body");',
    'app.execMenuItem("Quit");',
    'app.execMenuItem("NextPage");',
    'for (var i = 0; i < 10; i++) app.alert("spam " + i);',
  ].join("\n");
  const objs = [
    "<< /Type /Catalog /Pages 2 0 R /Names << /JavaScript << /Names [(init) 6 0 R] >> >> >>",
    "<< /Type /Pages /Count 3 /Kids [3 0 R 4 0 R 5 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    `<< /S /JavaScript /JS (${js.replace(/\\/g, "\\\\").replace(/\(/g, "\\(").replace(/\)/g, "\\)")}) >>`,
  ];
  return assemblePdf(objs);
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "script.pdf");
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(pdf, makeScriptPdf(), "latin1");
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n",
  );

  const { proc, client } = await launchControlled(["-appdata", appdata, "-view", "single page", pdf]);
  try {
    // 1. the alert, its markup shown as text
    let s = await waitForState(client, (s) => s.shown === 1, "alert not shown");
    if (!s.last.includes("[click](CmdExit)") || !s.last.includes("<b>bold</b>")) {
      throw new Error(`${name}: alert text changed: ${s.raw}`);
    }
    if (s.ran !== 0) {
      throw new Error(`${name}: a command ran while the alert was up: ${s.raw}`);
    }
    await answerBox(client, proc.pid, "OK");

    // 2. launchURL asks, showing the url
    s = await waitForState(client, (s) => s.shown === 2, "launchURL didn't ask");
    if (!s.last.includes("https://example.invalid/page?a=1")) {
      throw new Error(`${name}: launchURL box doesn't show the url: ${s.raw}`);
    }
    await answerBox(client, proc.pid, "No");

    // 3. mailDoc asks; the document's '&' and '=' can't add a Bcc
    s = await waitForState(client, (s) => s.shown === 3, "mailDoc didn't ask");
    if (!s.last.includes("mailto:a@b.example%26bcc%3Devil@x.example?subject=Subject&body=Body")) {
      throw new Error(`${name}: mailDoc url not escaped: ${s.raw}`);
    }
    await answerBox(client, proc.pid, "No");

    // 4. Quit is ignored, NextPage turns the page, then one more alert fits
    // in the budget of 5 and the other 9 are ignored
    s = await waitForState(client, (s) => s.shown === 4, "first spam alert not shown");
    if (s.ran !== 1 || s.last !== "spam 0") {
      throw new Error(`${name}: want NextPage run and 'spam 0' shown: ${s.raw}`);
    }
    const page = (await client.chapterInfo()).page;
    if (page !== 2) {
      throw new Error(`${name}: execMenuItem("NextPage") left page ${page}`);
    }
    await answerBox(client, proc.pid, "OK");
    s = await waitForState(client, (s) => s.ignored === 10 && s.pending === 0, "spam alerts not ignored");
    await sleep(300);
    s = (await scriptState(client))!;
    if (s.shown !== 4 || s.dropped !== 0) {
      throw new Error(`${name}: want 4 boxes, none dropped: ${s.raw}`);
    }
    console.log(`${name}: ${s.raw}`);
  } finally {
    await killAndWait(proc);
  }
  console.log(`OK ${name}`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
