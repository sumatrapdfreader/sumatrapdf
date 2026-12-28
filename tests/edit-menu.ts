// The menu bar's Edit menu: shown for PDFs only, second after File. Its
// commands follow what they can do now (Undo, Save Changes, Delete Annotation
// once there is something to undo, save or delete) and Edit PDF is checked
// while the annotation tools are on.
//
// Run: bun tests/edit-menu.ts [-ng] [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { cmdId, makeBlankPdf, ROOT, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { packCoords, sendMessage, WM_COMMAND } from "./winapi.ts";
import type { MenuItem } from "./winapi.ts";
import { killAndWait, launchControlled, readMenuBarTree, sendCommandSync } from "./win-automation.ts";

const name = "edit-menu";
const COMIC = join(ROOT, "tests", "issue-1201.cbz");

type Row = { title: string; disabled: boolean; checked: boolean };

function rowsFromTree(items: MenuItem[], out: Row[] = []): Row[] {
  for (const it of items) {
    out.push({
      title: it.text.split("\t")[0]!.replace(/&/g, ""),
      disabled: !!it.disabled,
      checked: !!it.checked,
    });
    if (it.items) {
      rowsFromTree(it.items, out);
    }
  }
  return out;
}

// the rows of the Edit menu, depth-first; null when there is no Edit menu
async function editMenuRows(client: ControlClient, frame: number): Promise<Row[] | null> {
  if (!USE_NG) {
    // the bar is read menu by menu, without titles: Edit is the one starting with Undo
    const tree = await readMenuBarTree(frame);
    // it turned the menu bar on: off again, so the next read can do the same
    sendMessage(frame, WM_COMMAND, cmdId("CmdToggleMenuBar"), 0);
    const idx = tree.findIndex((m) => m[0]?.text.replace(/&/g, "").startsWith("Undo"));
    if (idx < 0) {
      return null;
    }
    if (idx !== 1) {
      throw new Error(`${name}: Edit is menu ${idx}, want 1 (after File)`);
    }
    return rowsFromTree(tree[idx]!);
  }
  // TestMainMenu: path, kind, cmd, disabled, checked, title, accel
  const raw = String((await client.request(ControlCommand.TestMainMenu, []))[1] ?? "");
  const lines = raw.split("\n").map((l) => l.split("\t"));
  const top = lines.filter((c) => c.length >= 6 && !c[0]!.includes("."));
  const idx = top.findIndex((c) => c[5] === "Edit");
  if (idx < 0) {
    return null;
  }
  if (idx !== 1) {
    throw new Error(`${name}: Edit is menu ${idx}, want 1 (after File)`);
  }
  const prefix = `${top[idx]![0]}.`;
  return lines
    .filter((c) => c.length >= 6 && c[0]!.startsWith(prefix) && c[1] !== "-")
    .map((c) => ({ title: c[5]!, disabled: c[3] === "1", checked: c[4] === "1" }));
}

function row(rows: Row[], title: string): Row {
  const r = rows.find((x) => x.title === title);
  if (!r) {
    throw new Error(`${name}: no '${title}' in the Edit menu:\n${rows.map((x) => x.title).join("\n")}`);
  }
  return r;
}

function want(rows: Row[], title: string, enabled: boolean, what: string): void {
  if (row(rows, title).disabled === enabled) {
    throw new Error(`${name}: ${what}: '${title}' should be ${enabled ? "enabled" : "disabled"}`);
  }
}

async function checkPdf(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "blank.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  const { proc, client, frame } = await launchControlled(["-view", "single page", "-zoom", "fit page", pdf]);
  try {
    await client.request(ControlCommand.WaitRenderIdle, []);
    let rows = await editMenuRows(client, frame);
    if (!rows) {
      throw new Error(`${name}: a PDF has no Edit menu`);
    }
    // the submenus and the commands that were only in the palette
    for (const t of ["Add Annotation", "Annotations", "Pages", "Bookmarks", "Document", "Insert Blank Page"]) {
      row(rows, t);
    }
    for (const t of ["Undo", "Redo", "Save Changes", "Delete Annotation", "Add Comment..."]) {
      want(rows, t, false, "fresh PDF");
    }
    for (const t of ["Insert Blank Page", "Merge PDF...", "Add PDF Bookmark...", "Square"]) {
      want(rows, t, true, "fresh PDF");
    }
    if (row(rows, "Edit PDF").checked) {
      throw new Error(`${name}: Edit PDF is checked before it is on`);
    }

    sendCommandSync(frame, cmdId("CmdToggleEditPDF"));
    // the point form creates immediately and selects the annotation
    sendMessage(frame, WM_COMMAND, cmdId("CmdCreateAnnotSquare"), packCoords(150, 300));
    await client.request(ControlCommand.WaitRenderIdle, []);
    rows = (await editMenuRows(client, frame))!;
    for (const t of ["Undo", "Save Changes", "Delete Annotation"]) {
      want(rows, t, true, "after adding a square");
    }
    if (!row(rows, "Edit PDF").checked) {
      throw new Error(`${name}: Edit PDF is not checked while on`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

async function checkNoEditMenu(args: string[], what: string): Promise<void> {
  const { proc, client, frame } = await launchControlled(args);
  try {
    await client.request(ControlCommand.WaitRenderIdle, []);
    const rows = await editMenuRows(client, frame);
    // macOS always has the standard Edit menu (Undo, Cut, Copy, Paste, Select
    // All): there only the PDF's editing commands must be missing
    if (IS_MAC && rows) {
      const pdfOnly = rows.filter((r) => ["Edit PDF", "Save Changes", "Annotations", "Pages"].includes(r.title));
      if (pdfOnly.length > 0) {
        throw new Error(`${name}: ${what} has PDF commands in Edit: ${pdfOnly.map((r) => r.title).join(", ")}`);
      }
    } else if (rows) {
      throw new Error(`${name}: ${what} has an Edit menu`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await checkPdf();
  await checkNoEditMenu([COMIC], "a comic book");
  await checkNoEditMenu([], "the home page");
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
