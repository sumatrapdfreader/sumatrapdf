// The splitter above the Annotations window's note preview: dragging it
// resizes the preview in whole text lines, persisted in
// AnnotationsWindowNoteLines; the default is 6 lines.

import { writeFileSync } from "node:fs";
import { ControlClient, ControlCommand } from "./control";
import { assemblePdf, cmdId, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util";
import {
  clientToScreen,
  getClassName,
  getCursorPos,
  getForegroundWindow,
  getWindowPid,
  getWindowText,
  packCoords,
  sendMessage,
  setCursorPos,
  setProcessDpiAware,
  sleep,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
  windowFromPoint,
} from "./winapi";
import { findAnnotationsWindow, killAndWait, launchControlled, sendCommandSync } from "./win-automation";

function makePdf(): string {
  const objs = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >>",
    "<< /Type /Annot /Subtype /Text /P 3 0 R /Rect [72 400 92 420] /C [1 0 0] " +
      "/T (Bob) /M (D:20240507121500Z) /Contents (a note to preview) >>",
  ];
  return assemblePdf(objs);
}

type State = {
  floatVisible: boolean;
  note: boolean;
  expanded: boolean;
  noteLines: number;
  noteRect: { x: number; y: number; dx: number; dy: number };
  // the y of the splitter's middle: ng reports the bar, orig's sits just
  // above the preview
  splitterY: number;
  raw: string;
};

async function state(client: ControlClient, action: (string | number)[] = []): Promise<State> {
  const res = await client.request(ControlCommand.TestAnnotFilter, action);
  const raw = String(res[1] ?? "");
  if (res[0] !== 0) {
    throw new Error(`annot-note-splitter: TestAnnotFilter ${action.join(" ")}: ${raw}`);
  }
  const nr = /noteRect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/.exec(raw);
  const sr = /splitterRect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/.exec(raw);
  const noteY = +(nr?.[2] ?? 0);
  return {
    floatVisible: /floatVisible=1/.test(raw),
    note: /note=1/.test(raw),
    expanded: /expanded=1/.test(raw),
    noteLines: +(/noteLines=(\d+)/.exec(raw)?.[1] ?? -1),
    noteRect: { x: +(nr?.[1] ?? 0), y: noteY, dx: +(nr?.[3] ?? 0), dy: +(nr?.[4] ?? 0) },
    splitterY: sr ? +sr[2] + Math.floor(+sr[4] / 2) : noteY - 3,
    raw,
  };
}

async function waitState(client: ControlClient, pred: (s: State) => boolean, what: string): Promise<State> {
  const deadline = Date.now() + 4000 * SLOW_BUILD_FACTOR;
  for (;;) {
    const s = await state(client);
    if (pred(s)) {
      return s;
    }
    if (Date.now() > deadline) {
      throw new Error(`annot-note-splitter: ${what}\n${s.raw}`);
    }
    await sleep(50);
  }
}

export async function testit(): Promise<void> {
  setProcessDpiAware();
  const pdf = tmpPath("annot-note-splitter.pdf");
  writeFileSync(pdf, makePdf(), "latin1");

  const { proc, client, frame } = await launchControlled([pdf], {});
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    sendCommandSync(frame, cmdId("CmdFindAnnotation"));
    let s = await waitState(client, (s2) => s2.floatVisible, "window did not open");
    if (!s.note) {
      await state(client, ["note"]);
    }
    // the preview and the splitter must be laid out before their rects mean
    // anything: right after the toggle they can still read 0,0,0,0, and the
    // drag then started at the window's corner
    s = await waitState(
      client,
      (s2) =>
        s2.note &&
        s2.noteRect.dy > 0 &&
        (!s2.raw.includes("splitterRect=") || /splitterRect=-?\d+,-?\d+,[1-9]\d*,[1-9]/.test(s2.raw)),
      "note preview did not show",
    );
    if (s.noteLines !== 6) {
      throw new Error(`annot-note-splitter: default is not 6 lines\n${s.raw}`);
    }
    const baseDy = s.noteRect.dy;

    const floatWnd = findAnnotationsWindow(proc.pid!);
    if (!floatWnd) {
      throw new Error("annot-note-splitter: float window not found");
    }

    // the splitter sits just above the preview; drag it up by ~3 lines
    const perLine = Math.max(Math.floor((baseDy - 8 + 2) / 6), 1);
    const x = s.noteRect.x + Math.floor(s.noteRect.dx / 2);
    const downY = s.splitterY;
    const upY = downY - 3 * perLine;
    const downScreen = clientToScreen(floatWnd, x, downY);
    setCursorPos(downScreen.x, downScreen.y);
    const cur = getCursorPos();
    if (USE_NG && (Math.abs(cur.x - downScreen.x) > 2 || Math.abs(cur.y - downScreen.y) > 2)) {
      console.log("annot-note-splitter: SetCursorPos has no effect on this session, skipping the drag check");
      console.log("annot-note-splitter: OK (partial)");
      return;
    }
    sendMessage(floatWnd, WM_LBUTTONDOWN, 1, packCoords(x, downY));
    // like a hand would, with frames in between: ng starts a drag on a move
    // after the press was seen, and one jump right after it was sometimes lost
    await sleep(50);
    for (let step = 1; step <= 3; step++) {
      const y = downY + Math.round(((upY - downY) * step) / 3);
      const screen = clientToScreen(floatWnd, x, y);
      setCursorPos(screen.x, screen.y);
      sendMessage(floatWnd, WM_MOUSEMOVE, 1, packCoords(x, y));
      await sleep(30);
    }
    sendMessage(floatWnd, WM_LBUTTONUP, 0, packCoords(x, upY));
    const describe = (h: number) =>
      `${h} pid=${h ? getWindowPid(h) : 0} class=${h ? getClassName(h) : ""} "${h ? getWindowText(h) : ""}"`;
    // real mouse moves go to the window under the pointer: when the drag fails,
    // say which one that was
    const atDrag = windowFromPoint(downScreen.x, downScreen.y);
    const grown = await waitState(
      client,
      (s2) => s2.noteLines > 6,
      `drag did not grow the note preview; app pid=${proc.pid} float=${floatWnd} under the pointer: ${describe(atDrag)} foreground: ${describe(getForegroundWindow())}`,
    );
    if (grown.noteRect.dy <= baseDy) {
      throw new Error(`annot-note-splitter: lines grew but the preview did not\n${grown.raw}`);
    }

    // the new height survives closing and reopening the window
    sendCommandSync(frame, cmdId("CmdFindAnnotation"));
    await waitState(client, (s2) => !s2.floatVisible, "window did not close");
    sendCommandSync(frame, cmdId("CmdFindAnnotation"));
    const reopened = await waitState(client, (s2) => s2.floatVisible, "window did not reopen");
    if (reopened.noteLines !== grown.noteLines) {
      throw new Error(
        `annot-note-splitter: height not kept on reopen (${reopened.noteLines} vs ${grown.noteLines})\n${reopened.raw}`,
      );
    }

    // the expanded rows and the note preview exclude each other
    const exp = await state(client, ["expand"]);
    if (!exp.expanded || exp.note) {
      throw new Error(`annot-note-splitter: expand did not turn the note preview off\n${exp.raw}`);
    }
    const notedAgain = await state(client, ["note"]);
    if (notedAgain.expanded || !notedAgain.note) {
      throw new Error(`annot-note-splitter: note did not turn the expanded view off\n${notedAgain.raw}`);
    }
    console.log("annot-note-splitter: OK");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
