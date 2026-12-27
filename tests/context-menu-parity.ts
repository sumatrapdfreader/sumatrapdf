// The page context menu without a selection has orig's rows in ng too: Selection
// lists Select All once and Trim Pages to Selection, hides the selection-only
// commands; the menu has Show > Thumbnails and no Annotations > Create From Selection.
// The Show submenu checks the parts of the window that are shown.
//
// Run: bun tests/context-menu-parity.ts [-ng] [--no-build]

import { strict as assert } from "node:assert";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { ROOT, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { findCanvas, killAndWait, launchControlled, readContextMenuTree } from "./win-automation.ts";
import type { MenuItem } from "./winapi.ts";

const PDF = join(ROOT, "docs", "test", "zlib.3.pdf");

// "depth title" rows, depth-first
type Row = { depth: number; title: string; checked: boolean };

function rowsFromTree(items: MenuItem[], depth = 0, out: Row[] = []): Row[] {
  for (const it of items) {
    out.push({ depth, title: it.text.split("\t")[0]!.replace(/&/g, ""), checked: it.checked === true });
    if (it.items) {
      rowsFromTree(it.items, depth + 1, out);
    }
  }
  return out;
}

// TestContextMenuAt: path, kind, cmd, disabled, checked, title, accel
function rowsFromNg(raw: string): Row[] {
  const out: Row[] = [];
  for (const line of raw.split("\n")) {
    const c = line.split("\t");
    if (c.length < 6 || c[1] === "-") {
      continue;
    }
    out.push({ depth: c[0]!.split(".").length - 1, title: c[5]!, checked: c[4] === "1" });
  }
  return out;
}

async function contextMenuRows(client: ControlClient, frame: number): Promise<Row[]> {
  if (!USE_NG) {
    return rowsFromTree(await readContextMenuTree(findCanvas(frame)));
  }
  const lay = String((await client.request(ControlCommand.TestLayout, []))[1] ?? "");
  const m = /item name=canvas visible=\d+ rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/.exec(lay);
  if (!m) {
    throw new Error(`context-menu-parity: no canvas in the layout:\n${lay}`);
  }
  const x = Number(m[1]) + Math.floor(Number(m[3]) / 2);
  const y = Number(m[2]) + Math.floor(Number(m[4]) / 2);
  return rowsFromNg(String((await client.request(ControlCommand.TestContextMenuAt, [x, y]))[1] ?? ""));
}

function submenu(rows: Row[], title: string): Row[] {
  const i = rows.findIndex((r) => r.depth === 0 && r.title === title);
  if (i < 0) {
    return [];
  }
  const out: Row[] = [];
  for (let j = i + 1; j < rows.length && rows[j]!.depth > 0; j++) {
    if (rows[j]!.depth === 1) {
      out.push(rows[j]!);
    }
  }
  return out;
}

export async function testit(): Promise<void> {
  const appdata = writeAppdata("context-menu-parity", "CitationHoverDelay = -1");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, PDF]);
  try {
    await client.request(ControlCommand.WaitRenderIdle, []);
    const rows = await contextMenuRows(client, frame);
    const dump = rows.map((r) => `${"  ".repeat(r.depth)}${r.title}`).join("\n");
    const fail = (why: string) => {
      throw new Error(`context-menu-parity: ${why}\n${dump}`);
    };

    const sel = submenu(rows, "Selection").map((r) => r.title);
    if (sel.filter((t) => t === "Select All").length !== 1) {
      fail("Selection should list Select All once");
    }
    if (!sel.includes("Trim Pages to Selection")) {
      fail("Selection lacks Trim Pages to Selection");
    }
    for (const t of ["Copy to Clipboard", "Visual Search with Google Lens", "Zoom to Selection"]) {
      if (sel.includes(t)) {
        fail(`Selection shows '${t}' without a selection`);
      }
    }
    const show = submenu(rows, "Show").map((r) => r.title);
    if (!show.includes("Thumbnails")) {
      fail("no Show > Thumbnails");
    }
    if (show.includes("Find Annotation")) {
      fail("the context menu should only offer annotation search under Annotations");
    }
    const annotations = submenu(rows, "Annotations").map((r) => r.title);
    if (!annotations.includes("Find")) {
      fail("no Annotations > Find");
    }
    if (annotations.includes("Create from Selection")) {
      fail("Annotations shows Create from Selection without a selection");
    }

    const ocrTitle = "Recognize Text (OCR)";
    const ocrItems = [
      "Auto OCR",
      "Search Scanned Pages",
      "Recognize Text on This Page",
      "Recognize Text on Pages...",
      "Redo OCR on This Page",
      "Save as Searchable PDF...",
      "Choose OCR Language...",
      "Choose OCR Engine...",
      "OCR Language Setup...",
    ];
    const top = rows.filter((r) => r.depth === 0).map((r) => r.title);
    const docIdx = top.indexOf("Document");
    if (docIdx < 0 || top[docIdx + 1] !== ocrTitle) {
      fail("Recognize Text (OCR) should be immediately after Document");
    }
    if (submenu(rows, "Document").some((r) => r.title === ocrTitle || ocrItems.includes(r.title))) {
      fail("Document still contains OCR commands");
    }
    const ocr = submenu(rows, ocrTitle);
    if (ocr.map((r) => r.title).join("\n") !== ocrItems.join("\n")) {
      fail("Recognize Text (OCR) should list commands in the toolbar's order");
    }
    if (ocr[0]?.checked || ocr[1]?.checked) {
      fail("Auto OCR and Search Scanned Pages should start unchecked");
    }
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleAutoOcr"]);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdSearchScannedPages"]);
    try {
      const activeOcr = submenu(await contextMenuRows(client, frame), ocrTitle);
      if (!activeOcr[0]?.checked || !activeOcr[1]?.checked) {
        fail("The OCR submenu should show the current tab's OCR toggles");
      }
    } finally {
      await client.request(ControlCommand.TestInvokeCommand, ["CmdSearchScannedPages"]);
      await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleAutoOcr"]);
    }

    // #6796: fullscreen also has a copy under Menu > Edit.
    const editChecks = (rs: Row[]) => rs.filter((r) => r.title === "Edit Page Content").map((r) => r.checked);
    assert.deepEqual(editChecks(rows), [false]);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleEditContent"]);
    assert.deepEqual(editChecks(await contextMenuRows(client, frame)), [true]);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleFullscreen"]);
    try {
      await client.waitForRenderIdle();
      assert.deepEqual(editChecks(await contextMenuRows(client, frame)), [true, true]);
      await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleEditContent"]);
      assert.deepEqual(editChecks(await contextMenuRows(client, frame)), [false, false]);
    } finally {
      await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleFullscreen"]);
      await client.waitForRenderIdle();
    }
    assert.deepEqual(editChecks(await contextMenuRows(client, frame)), [false]);

    const isChecked = (rs: Row[], title: string) => submenu(rs, "Show").find((r) => r.title === title)?.checked;
    // no client title bar off Windows, so CmdToggleCaption is not in the menu
    if (IS_WIN && isChecked(rows, "Caption") !== true) {
      fail("Show > Caption should be checked");
    }
    if (isChecked(rows, "Auto-Hide Sidebar") !== false) {
      fail("Show > Auto-Hide Sidebar should start unchecked");
    }
    if (isChecked(rows, "Citation Hover") !== false) {
      fail("Show > Citation Hover should start unchecked");
    }
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleHoverPreview"]);
    try {
      const citationOn = await contextMenuRows(client, frame);
      if (isChecked(citationOn, "Citation Hover") !== true) {
        fail("Show > Citation Hover should be checked when enabled");
      }
    } finally {
      await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleHoverPreview"]);
    }
    if (isChecked(await contextMenuRows(client, frame), "Citation Hover") !== false) {
      fail("Show > Citation Hover should be unchecked after toggling off");
    }
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleSidebarAutoHide"]);
    try {
      const rows2 = await contextMenuRows(client, frame);
      if (isChecked(rows2, "Auto-Hide Sidebar") !== true) {
        fail("Show > Auto-Hide Sidebar should be checked once it's on");
      }
    } finally {
      await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleSidebarAutoHide"]);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }

  const comic = await launchControlled(["-appdata", appdata, join(ROOT, "tests", "issue-1201.cbz")]);
  try {
    await comic.client.waitForRenderIdle();
    const rows = await contextMenuRows(comic.client, comic.frame);
    const show = submenu(rows, "Show");
    if (show.some((r) => r.title === "Citation Hover")) {
      throw new Error("context-menu-parity: Show > Citation Hover should be limited to PDFs");
    }
    if (submenu(rows, "Annotations").some((r) => r.title === "Find")) {
      throw new Error("context-menu-parity: Annotations > Find should be hidden for comics");
    }
  } finally {
    comic.client.close();
    await killAndWait(comic.proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
