// Hovering text markup that has a comment shows the comment's card after a
// pause; it goes away once the pointer leaves. The card's swatches recolor the
// highlight and its Edit opens the comment editor. A card closed while hovered
// stays closed until the pointer leaves. In Edit PDF the selected annotation
// gets no card (it has the property row).
//
// Run: bun tests/comment-hover.ts [--no-build] [-ng]

import { copyFileSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { cmdId, pollUntil, ROOT, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { postChar, postMessage, sleep, VK_END, VK_ESCAPE, WM_KEYDOWN, WM_KEYUP } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const kWaitMs = 5_000 * SLOW_BUILD_FACTOR;

function fail(msg: string): never {
  throw new Error(`comment-hover: ${msg}`);
}

async function invoke(client: ControlClient, cmd: string): Promise<void> {
  const res = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
  if (res[0] !== 0) {
    fail(`${cmd}: ${String(res[1] ?? "")}`);
  }
}

async function hover(client: ControlClient, action = "state", arg = ""): Promise<string> {
  return String((await client.request(ControlCommand.TestCommentHover, [action, arg]))[1] ?? "");
}

async function waitHover(client: ControlClient, re: RegExp, why: string): Promise<string> {
  return pollUntil(
    () => hover(client),
    (s) => re.test(s),
    { timeoutMs: kWaitMs, error: (s) => `comment-hover: ${why}: ${s}` },
  );
}

async function editState(client: ControlClient, action = "state", text = ""): Promise<string> {
  return String((await client.request(ControlCommand.TestCommentEdit, [action, text]))[1] ?? "");
}

async function waitEditState(client: ControlClient, re: RegExp, why: string): Promise<string> {
  return pollUntil(
    () => editState(client),
    (s) => re.test(s),
    { timeoutMs: kWaitMs, error: (s) => `comment-hover: ${why}: ${s}` },
  );
}

async function highlightColors(client: ControlClient): Promise<string[]> {
  const raw = String((await client.request(ControlCommand.TestMarkupAnnots, []))[1] ?? "");
  return [...raw.matchAll(/type=Highlight page=\d+ quads=\d+\ncolor=#?([0-9a-fA-F]+)/g)].map((m) =>
    m[1]!.toLowerCase().slice(-6),
  );
}

async function selectLineWithKeyboard(client: ControlClient, frame: number): Promise<void> {
  const deadline = Date.now() + 4_000 * SLOW_BUILD_FACTOR;
  const waitFor = async (re: RegExp) => {
    let dump = "";
    while (Date.now() < deadline) {
      dump = String((await client.request(ControlCommand.TestSelectTextKeyboard, []))[1] ?? "");
      if (re.test(dump)) {
        return;
      }
      await sleep(25);
    }
    fail(`keyboard selection did not reach ${re}\n${dump}`);
  };
  const cur = String((await client.request(ControlCommand.TestSelectTextKeyboard, []))[1] ?? "");
  if (/active=1/.test(cur)) {
    sendCommandSync(frame, cmdId("CmdSelectTextViaKeyboard"));
  }
  sendCommandSync(frame, cmdId("CmdSelectTextViaKeyboard"));
  await waitFor(/active=1/);
  await postChar(frame, "v");
  await waitFor(/visual=1/);
  postMessage(frame, WM_KEYDOWN, VK_END, 0);
  postMessage(frame, WM_KEYUP, VK_END, 0);
  await sleep(200);
  // leave caret mode so the keys and the caret don't get in the way
  sendCommandSync(frame, cmdId("CmdSelectTextViaKeyboard"));
}

export async function testit(): Promise<void> {
  const dir = tmpPath("comment-hover");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    [
      "UiLanguage = en",
      "RestoreSession = false",
      "ShowStartPage = false",
      "CheckForUpdates = false",
      "Annotations [",
      "\tCommentColor = #00c000",
      "\tPresetColors = #ffff00 #8bf05d #99defa",
      "]",
      "",
    ].join("\n"),
  );
  const pdf = join(dir, "zlib.pdf");
  copyFileSync(join(ROOT, "ext", "a-zlib", "zlib.3.pdf"), pdf);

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

    // a commented highlight, Edit PDF off again afterwards
    await selectLineWithKeyboard(client, frame);
    await invoke(client, "CmdAddComment");
    await waitEditState(client, /editing=1 editPdf=1 leave=1/, "the comment editor did not open");
    await editState(client, "accept", "hover note");
    await waitEditState(client, /editing=0 editPdf=0/, "Edit PDF did not go away after the comment");

    // the card waits out a pause, then shows the comment with its swatches
    const first = await hover(client, "hover");
    if (!/shown=0/.test(first)) {
      fail(`the card showed without a pause: ${first}`);
    }
    await waitHover(client, /shown=1 hover=1 swatches=1 color=00c000 .*contents=hover note/, "no card on hover");

    // a swatch recolors the highlight
    await hover(client, "color", "2");
    await waitHover(client, /shown=1 .*color=99defa/, "the swatch did not recolor the card's highlight");
    const colors = await highlightColors(client);
    if (colors.join(" ") !== "99defa") {
      fail(`the highlight colors are '${colors.join(" ")}', want 99defa`);
    }

    // leaving hides it
    await hover(client, "leave");
    await waitHover(client, /shown=0/, "the card did not go away on leaving");

    // closed while hovered: it stays closed until the pointer leaves
    await hover(client, "hover");
    await waitHover(client, /shown=1/, "no card on the second hover");
    await hover(client, "close");
    await sleep(800);
    const closed = await hover(client);
    if (!/shown=0/.test(closed)) {
      fail(`a closed card came back while still hovered: ${closed}`);
    }
    await hover(client, "leave");
    await sleep(200);
    await hover(client, "hover");
    await waitHover(client, /shown=1/, "no card after leaving and coming back");

    // Esc closes it too, though it never took the focus
    postMessage(frame, WM_KEYDOWN, VK_ESCAPE, 0);
    postMessage(frame, WM_KEYUP, VK_ESCAPE, 0);
    await waitHover(client, /shown=0/, "Esc did not close the card");
    await hover(client, "leave");
    await sleep(200);
    await hover(client, "hover");
    await waitHover(client, /shown=1/, "no card after Esc and coming back");

    // Edit opens the comment editor; the card goes
    await hover(client, "edit");
    await waitEditState(client, /editing=1 editPdf=1 leave=1/, "Edit did not open the comment editor");
    const editing = await hover(client);
    if (!/shown=0/.test(editing)) {
      fail(`the card stayed up over the comment editor: ${editing}`);
    }
    await editState(client, "accept", "edited note");
    await waitEditState(client, /editing=0 editPdf=0/, "Edit PDF did not go away after editing");
    await hover(client, "leave");
    await sleep(200);
    await hover(client, "hover");
    await waitHover(client, /shown=1 .*contents=edited note/, "the card did not show the edited comment");
    await hover(client, "leave");
    await waitHover(client, /shown=0/, "the card did not go away on the last leave");

    // Edit PDF: an unselected highlight gets the card (not the metadata card);
    // once selected it has the property row and gets none
    await invoke(client, "CmdToggleEditPDF");
    await waitEditState(client, /editPdf=1 leave=0 selected=0/, "Edit PDF did not turn on");
    await hover(client, "hover");
    await waitHover(client, /shown=1 hover=1 .*editPdf=1 .*overlay=0/, "no card in Edit PDF");
    await hover(client, "edit");
    await waitEditState(client, /editing=1 editPdf=1 leave=0/, "Edit in Edit PDF did not open the editor");
    await editState(client, "cancel");
    await waitEditState(client, /editing=0 editPdf=1 leave=0 selected=1/, "the highlight is not selected");
    await hover(client, "leave");
    await sleep(200);
    await hover(client, "hover");
    await sleep(800);
    const blocked = await hover(client);
    if (!/shown=0/.test(blocked)) {
      fail(`the selected annotation got a card in Edit PDF: ${blocked}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("comment-hover: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
