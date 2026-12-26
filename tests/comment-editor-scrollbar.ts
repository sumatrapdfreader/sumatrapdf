// The comment editor's scrollbar fills the strip reserved for it. Unthemed, it
// was painted at the system DPI: on a monitor scaled differently, the page
// showed through beside it. An unthemed track is dithered at any DPI, so this
// checks that the track is one color, which needs no second monitor.
//
// Run: bun tests/comment-editor-scrollbar.ts [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { cmdId, makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import {
  captureWindowDCRegionPixels,
  findTopWindow,
  getClientRect,
  getWindowRect,
  packCoords,
  sendMessage,
  setProcessDpiAware,
  WM_COMMAND,
} from "./winapi.ts";
import { findChildByClass, killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const kToolbarClass = "SumatraAnnotEditToolbar";
const kFrameDx = 1;
// a themed track can have a 1px line along its side
const kTrackEdgeDx = 1;

function fail(msg: string): never {
  throw new Error(`comment-editor-scrollbar: ${msg}`);
}

async function editState(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestCommentEdit, ["state", ""]))[1] ?? "");
}

// the colors in the middle of the scrollbar's track, as hex
function trackColors(edit: number): Set<string> {
  const wr = getWindowRect(edit);
  const dx = wr.right - wr.left;
  const dy = wr.bottom - wr.top;
  const stripDx = dx - getClientRect(edit).right - 2 * kFrameDx;
  if (stripDx <= 0) {
    fail("the editor has no scrollbar");
  }
  const h = Math.floor(dy / 5);
  const x = dx - kFrameDx - stripDx + kTrackEdgeDx;
  const px = captureWindowDCRegionPixels(edit, x, Math.floor((dy - h) / 2), stripDx - 2 * kTrackEdgeDx, h);
  if (!px) {
    fail("could not read the scrollbar's pixels");
  }
  const res = new Set<string>();
  for (let i = 0; i < px.length; i += 4) {
    res.add([px[i + 2]!, px[i + 1]!, px[i]!].map((c) => c.toString(16).padStart(2, "0")).join(""));
  }
  return res;
}

export async function testit(): Promise<void> {
  if (USE_NG) {
    console.log("comment-editor-scrollbar: skipped, ng draws its own scrollbars");
    return;
  }
  setProcessDpiAware();
  const dir = tmpPath("comment-editor-scrollbar");
  rmSync(dir, { recursive: true, force: true });
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n",
  );
  const pdf = join(dir, "blank.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");

  const { proc, client, frame } = await launchControlled(["-appdata", appdata, "-zoom", "fit page", pdf]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    sendCommandSync(frame, cmdId("CmdToggleEditPDF"));
    sendMessage(frame, WM_COMMAND, cmdId("CmdCreateAnnotText"), packCoords(150, 300));
    await client.waitForRenderIdle();
    await client.request(ControlCommand.TestInvokeCommand, ["CmdAddComment"]);
    await pollUntil(
      () => editState(client),
      (s) => /editing=1/.test(s),
      { error: (s) => `comment-editor-scrollbar: the comment editor did not open: ${s}` },
    );

    const edit = findChildByClass(findTopWindow(proc.pid!, kToolbarClass), "Edit");
    if (!edit) {
      fail("no edit control in the comment editor");
    }
    await pollUntil(
      async () => trackColors(edit),
      (colors) => colors.size === 1,
      { error: (colors) => `comment-editor-scrollbar: the track has ${colors.size} colors: ${[...colors].join(" ")}` },
    );
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("comment-editor-scrollbar: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
