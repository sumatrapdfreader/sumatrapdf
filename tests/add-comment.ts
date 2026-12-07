// Add Comment (CmdAddComment): the text selection becomes a highlight in
// Annotations.CommentColor with its comment editor open. Edit PDF comes up for
// the editor and goes away when it closes, unless it was already on. Without
// a selection it edits the selected annotation's comment.
//
// Run: bun tests/add-comment.ts [--no-build] [-ng]

import { copyFileSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { cmdId, pollUntil, ROOT, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { postChar, postMessage, sleep, VK_END, WM_KEYDOWN, WM_KEYUP } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const kWaitMs = 5_000 * SLOW_BUILD_FACTOR;

function fail(msg: string): never {
  throw new Error(`add-comment: ${msg}`);
}

async function invoke(client: ControlClient, cmd: string): Promise<void> {
  const res = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
  if (res[0] !== 0) {
    fail(`${cmd}: ${String(res[1] ?? "")}`);
  }
}

async function editState(client: ControlClient, action = "state", text = ""): Promise<string> {
  return String((await client.request(ControlCommand.TestCommentEdit, [action, text]))[1] ?? "");
}

async function waitEditState(client: ControlClient, re: RegExp, why: string): Promise<string> {
  return pollUntil(
    () => editState(client),
    (s) => re.test(s),
    { timeoutMs: kWaitMs, error: (s) => `add-comment: ${why}: ${s}` },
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
  // F7 toggles; a highlight leaves caret mode on, so turn it off first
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
}

export async function testit(): Promise<void> {
  const dir = tmpPath("add-comment");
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
      "\tHighlightColor = #ff0000",
      "\tCommentColor = #00c000",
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

    // Edit PDF off: Add Comment brings it up for the editor, in CommentColor
    await selectLineWithKeyboard(client, frame);
    await invoke(client, "CmdAddComment");
    await waitEditState(client, /editing=1 editPdf=1 leave=1/, "the comment editor did not open");
    const colors = await highlightColors(client);
    if (colors.join(" ") !== "00c000") {
      fail(`the highlight colors are '${colors.join(" ")}', want 00c000`);
    }
    await editState(client, "accept", "first note");
    await waitEditState(client, /editing=0 editPdf=0 leave=0/, "Edit PDF did not go away after the comment");

    // Edit PDF on: it stays, and the new highlight stays selected
    await invoke(client, "CmdToggleEditPDF");
    await waitEditState(client, /editPdf=1/, "Edit PDF did not turn on");
    await selectLineWithKeyboard(client, frame);
    await invoke(client, "CmdAddComment");
    await waitEditState(client, /editing=1 editPdf=1 leave=0/, "the second comment editor did not open");
    await editState(client, "accept", "second note");
    await waitEditState(client, /editing=0 editPdf=1 leave=0 selected=1 contents=second note/, "the second comment");

    // no selection: the selected annotation's comment is edited
    await invoke(client, "CmdAddComment");
    await waitEditState(client, /editing=1 editPdf=1/, "Add Comment on the selected annotation did not edit it");
    await editState(client, "accept", "second note, edited");
    await waitEditState(client, /editing=0 .*contents=second note, edited/, "the edited comment");

    // a color given to the command wins over CommentColor
    await selectLineWithKeyboard(client, frame);
    await invoke(client, "CmdAddComment #0000ff");
    await waitEditState(client, /editing=1/, "the colored Add Comment did not open the editor");
    await editState(client, "cancel");
    const all = (await highlightColors(client)).sort();
    if (all.join(" ") !== "0000ff 00c000 00c000") {
      fail(`highlight colors are '${all.join(" ")}', want 0000ff 00c000 00c000`);
    }

    await invoke(client, "CmdSaveAnnotations");
    await pollUntil(
      async () => readFileSync(pdf, "latin1"),
      (s) => s.includes("(first note)") && s.includes("(second note, edited)"),
      { timeoutMs: 10_000 * SLOW_BUILD_FACTOR, error: () => "add-comment: the comments were not saved" },
    );
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("add-comment: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
