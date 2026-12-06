// The Annotations window's expanded view (AnnotationsWindowExpanded): each row
// shows type + page, author + date and the whole comment, wrapped; rows have
// per-annotation heights. Double-clicking an expanded row edits the comment in
// place: clicking away commits, Esc cancels. ng has the expanded view but not
// the in-place editor, so it runs the row checks only.

import { writeFileSync } from "node:fs";
import { ControlClient, ControlCommand } from "./control";
import { assemblePdf, cmdId, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util";
import {
  enumChildWindows,
  getClassName,
  getControlText,
  getWindowRect,
  isWindowVisible,
  packCoords,
  sendMessage,
  sendText,
  sleep,
  VK_ESCAPE,
  VK_RETURN,
  WM_KEYDOWN,
  WM_LBUTTONDBLCLK,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
} from "./winapi";
import { findAnnotationsWindow, killAndWait, launchControlled, sendCommandSync } from "./win-automation";

const LONG_COMMENT =
  "This comment is deliberately long enough that it has to wrap over " +
  "several lines in the expanded annotations list so the row grows with it";

// three annotations: one with author + date and a long comment, one with
// author + date and a short one, one with neither author nor date
function makePdf(): string {
  const objs = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R 5 0 R 6 0 R] >>",
    "<< /Type /Annot /Subtype /Highlight /P 3 0 R /Rect [72 680 220 710] " +
      "/QuadPoints [72 710 220 710 72 680 220 680] /C [1 1 0] " +
      "/T (Alice Reviewer) /M (D:20240102030405Z) " +
      `/Contents (${LONG_COMMENT}) >>`,
    "<< /Type /Annot /Subtype /Text /P 3 0 R /Rect [72 400 92 420] /C [1 0 0] " +
      "/T (Bob) /M (D:20240507121500Z) /Contents (short note) >>",
    "<< /Type /Annot /Subtype /Text /P 3 0 R /Rect [72 50 92 70] /C [0 0 1] " + "/Contents (anonymous remark) >>",
  ];
  return assemblePdf(objs);
}

type State = {
  floatVisible: boolean;
  nVisible: number;
  saveEnabled: boolean;
  itemDy: number;
  expanded: boolean;
  inlineEdit: boolean;
  rowDy: number[];
  raw: string;
};

async function state(client: ControlClient, action: (string | number)[] = []): Promise<State> {
  const res = await client.request(ControlCommand.TestAnnotFilter, action);
  const raw = String(res[1] ?? "");
  if (res[0] !== 0) {
    throw new Error(`annot-list-expanded: TestAnnotFilter ${action.join(" ")}: ${raw}`);
  }
  return {
    floatVisible: /floatVisible=1/.test(raw),
    nVisible: +(/nVisible=(\d+)/.exec(raw)?.[1] ?? -1),
    saveEnabled: /saveEnabled=1/.test(raw),
    // a collapsed row's height, and each row's: orig's itemDy= and rowDy=,
    // ng's rowDy= and rowDys=
    itemDy: +((USE_NG ? /rowDy=(-?\d+) / : /itemDy=(-?\d+)/).exec(raw)?.[1] ?? 0),
    expanded: /expanded=1/.test(raw),
    inlineEdit: /inlineEdit=1/.test(raw),
    rowDy: ((USE_NG ? /rowDys=([\d,-]*)/ : /rowDy=([\d,-]*)/).exec(raw)?.[1] ?? "")
      .split(",")
      .filter((s) => s.length > 0)
      .map(Number),
    raw,
  };
}

async function waitState(client: ControlClient, pred: (s: State) => boolean, what: string): Promise<State> {
  const deadline = Date.now() + 4000 * SLOW_BUILD_FACTOR;
  let last: State | null = null;
  for (;;) {
    last = await state(client);
    if (pred(last)) {
      return last;
    }
    if (Date.now() > deadline) {
      throw new Error(`annot-list-expanded: ${what}\n${last.raw}`);
    }
    await sleep(50);
  }
}

// the in-place comment editor: the Edit child of the float window that is not
// the filter box (which sits at the very top)
function inlineEditHwnd(floatWnd: number): number {
  const edits: number[] = [];
  enumChildWindows(floatWnd, (hwnd) => {
    if (getClassName(hwnd) === "Edit" && isWindowVisible(hwnd)) {
      edits.push(hwnd);
    }
    return true;
  });
  if (edits.length < 2) {
    return 0;
  }
  edits.sort((a, b) => getWindowRect(a).top - getWindowRect(b).top);
  return edits[edits.length - 1]!;
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("annot-list-expanded.pdf");
  writeFileSync(pdf, makePdf(), "latin1");

  const { proc, client, frame } = await launchControlled([pdf], {});
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);

    sendCommandSync(frame, cmdId("CmdFindAnnotation"));
    const collapsed = await waitState(client, (s) => s.floatVisible && s.nVisible === 3, "window did not open");
    if (collapsed.expanded) {
      throw new Error(`annot-list-expanded: starts expanded\n${collapsed.raw}`);
    }
    if (collapsed.rowDy.some((dy) => dy !== collapsed.itemDy)) {
      throw new Error(`annot-list-expanded: collapsed rows are not uniform\n${collapsed.raw}`);
    }

    // expanded: every row taller than a collapsed one; the wrapped long
    // comment makes row 0 the tallest; the author-less row 2 (no author /
    // date line) is shorter than the short-comment row 1
    // ng measures the expanded rows when it next builds the window
    await state(client, ["expand"]);
    const expanded = await waitState(
      client,
      (s) => s.expanded && s.rowDy.length === 3 && s.rowDy.every((dy) => dy > s.itemDy),
      "expand did not take",
    );
    const [r0, r1, r2] = expanded.rowDy as [number, number, number];
    if (r0 <= r1 || r1 <= r2 || r2 <= expanded.itemDy) {
      throw new Error(`annot-list-expanded: row heights not expanded (${r0},${r1},${r2})\n${expanded.raw}`);
    }

    if (USE_NG) {
      console.log("annot-list-expanded: ng has no in-place editor, skipping its checks");
    } else {
      await checkInPlaceEdit(client, proc.pid!, expanded, r0, r1);
    }

    // back to collapsed: uniform rows again
    await state(client, ["expand"]);
    await waitState(
      client,
      (s) => !s.expanded && s.rowDy.every((dy) => dy === s.itemDy),
      "collapse did not restore uniform rows",
    );
    console.log("annot-list-expanded: OK");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

// orig's in-place editor: a double-click on an expanded row edits its comment,
// clicking away commits, Esc cancels; the author and the date edit too
async function checkInPlaceEdit(client: ControlClient, pid: number, expanded: State, r0: number, r1: number) {
  const floatWnd = findAnnotationsWindow(pid);
  if (!floatWnd) {
    throw new Error("annot-list-expanded: float window not found");
  }

  // double-click the first row opens the in-place editor
  const listY = +(/listY=(-?\d+)/.exec(expanded.raw)?.[1] ?? 0);
  const clickPos = packCoords(60, listY + Math.floor(r0 / 2));
  sendMessage(floatWnd, WM_LBUTTONDOWN, 1, clickPos);
  sendMessage(floatWnd, WM_LBUTTONUP, 0, clickPos);
  sendMessage(floatWnd, WM_LBUTTONDBLCLK, 1, clickPos);
  sendMessage(floatWnd, WM_LBUTTONUP, 0, clickPos);
  await waitState(client, (s) => s.inlineEdit, "editor did not open on double-click");
  let edit = inlineEditHwnd(floatWnd);
  if (!edit) {
    throw new Error("annot-list-expanded: no editor hwnd");
  }
  if (getControlText(edit) !== LONG_COMMENT) {
    throw new Error(`annot-list-expanded: double-click opened the wrong field: ${getControlText(edit)}`);
  }

  // type a replacement and commit by clicking away (onto the list below)
  sendText(edit, "a fully rewritten comment");
  const awayPos = packCoords(60, listY + r0 + Math.floor(r1 / 2));
  sendMessage(floatWnd, WM_LBUTTONDOWN, 1, awayPos);
  sendMessage(floatWnd, WM_LBUTTONUP, 0, awayPos);
  const committed = await waitState(client, (s) => !s.inlineEdit, "editor did not close on click-away");
  if (!committed.saveEnabled) {
    throw new Error(`annot-list-expanded: commit did not mark unsaved changes\n${committed.raw}`);
  }
  await state(client, ["set", "rewritten"]);
  await waitState(client, (s) => s.nVisible === 1, "edited comment not found by the filter");
  await state(client, ["set", ""]);
  await waitState(client, (s) => s.nVisible === 3, "filter reset");

  // Esc cancels: the comment stays as committed above
  sendMessage(floatWnd, WM_LBUTTONDBLCLK, 1, clickPos);
  sendMessage(floatWnd, WM_LBUTTONUP, 0, clickPos);
  await waitState(client, (s) => s.inlineEdit, "editor did not open for the cancel check");
  edit = inlineEditHwnd(floatWnd);
  sendText(edit, " discarded text");
  sendMessage(edit, WM_KEYDOWN, VK_ESCAPE, 0);
  await waitState(client, (s) => !s.inlineEdit, "editor did not close on Esc");
  await state(client, ["set", "discarded"]);
  await waitState(client, (s) => s.nVisible === 0, "Esc still changed the comment");
  await state(client, ["set", ""]);

  // the author and the date edit in place too ("editfield" places the
  // editor like a double-click on the meta line; the commit path is shared)
  await state(client, ["editfield", 1]);
  await waitState(client, (s) => s.inlineEdit, "author editor did not open");
  edit = inlineEditHwnd(floatWnd);
  sendText(edit, "Carol Writer");
  sendMessage(edit, WM_KEYDOWN, VK_RETURN, 0);
  const authored = await waitState(client, (s) => !s.inlineEdit, "author editor did not close on Enter");
  if (!/selAuthor=Carol Writer/.test(authored.raw)) {
    throw new Error(`annot-list-expanded: author edit did not take\n${authored.raw}`);
  }
  await state(client, ["editfield", 2]);
  await waitState(client, (s) => s.inlineEdit, "date editor did not open");
  edit = inlineEditHwnd(floatWnd);
  sendText(edit, "2030-01-02 03:04");
  sendMessage(edit, WM_KEYDOWN, VK_RETURN, 0);
  const dated = await waitState(client, (s) => !s.inlineEdit, "date editor did not close on Enter");
  if (!/selDate=2030-01-02 03:04/.test(dated.raw)) {
    throw new Error(`annot-list-expanded: date edit did not take\n${dated.raw}`);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
