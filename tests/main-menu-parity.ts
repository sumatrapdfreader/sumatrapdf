// Main menu state that ng must share with orig: no Read Aloud menu on the home
// page; View > Trim > Show Whole Pages only with a user crop and View > Page
// Display > Read Columns: Show Whole Page only in read-columns mode, so both are
// disabled on a fresh PDF.
//
// Run: bun tests/main-menu-parity.ts [-ng] [--no-build]

import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { ROOT, runStandalone, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, readMenuBarTree } from "./win-automation.ts";
import type { MenuItem } from "./winapi.ts";

const PDF = join(ROOT, "docs", "test", "zlib.3.pdf");
const COMIC = join(ROOT, "tests", "issue-1201.cbz");
const FIND_ANNOTATION = "Find Annotation";

type Row = { title: string; disabled: boolean; checked: boolean };

function rowsFromTree(items: MenuItem[], out: Row[] = []): Row[] {
  for (const it of items) {
    out.push({ title: it.text.split("\t")[0]!.replace(/&/g, ""), disabled: !!it.disabled, checked: !!it.checked });
    if (it.items) {
      rowsFromTree(it.items, out);
    }
  }
  return out;
}

// every row of the menu bar, depth-first
async function menuRows(client: ControlClient, frame: number): Promise<Row[]> {
  if (!USE_NG) {
    return rowsFromTree((await readMenuBarTree(frame)).flat());
  }
  // TestMainMenu: path, kind, cmd, disabled, checked, title, accel
  const raw = String((await client.request(ControlCommand.TestMainMenu, []))[1] ?? "");
  const out: Row[] = [];
  for (const line of raw.split("\n")) {
    const c = line.split("\t");
    if (c.length >= 6 && c[1] !== "-") {
      out.push({ title: c[5]!, disabled: c[3] === "1", checked: c[4] === "1" });
    }
  }
  return out;
}

function dump(rows: Row[]): string {
  return rows.map((r) => `${r.title}${r.disabled ? " (disabled)" : ""}${r.checked ? " (checked)" : ""}`).join("\n");
}

function checkStepOne(rows: Row[], checked: boolean): void {
  const item = rows.find((r) => r.title === "Step One Page");
  if (!item || item.disabled || item.checked !== checked) {
    throw new Error(`main-menu-parity: expected Step One Page enabled, checked=${checked}\n${dump(rows)}`);
  }
}

// #6811: Help uses the window titles, with a check mark while each window is open.
function checkInfoWindows(rows: Row[], open: string) {
  for (const title of ["Render Queue Info", "Cache Info"]) {
    const item = rows.find((r) => r.title === title);
    if (!item || item.disabled || item.checked !== (title === open)) {
      throw new Error(`main-menu-parity: expected ${title} enabled, checked=${title === open}\n${dump(rows)}`);
    }
  }
}

function checkColumns(menu: Row[], selected: string) {
  const start = menu.findIndex((r) => r.title === "Columns");
  const items = menu
    .slice(start + 1)
    .filter((r) => r.title && r.title !== "-")
    .slice(0, 10);
  const expected = ["1", "2", "3", "4", "5", "6", "7", "8", "Automatic", "Configure..."];
  if (
    start < 0 ||
    expected.some((title, i) => {
      const item = items[i];
      return !item || item.title !== title || item.disabled || item.checked !== (title === selected);
    })
  ) {
    throw new Error(`main-menu-parity: expected Columns > ${selected} checked\n${dump(menu)}`);
  }
}

async function checkHome(): Promise<void> {
  const { proc, client, frame } = await launchControlled([]);
  try {
    const rows = await menuRows(client, frame);
    if (rows.some((r) => r.title === "Start Reading from Top")) {
      throw new Error(`main-menu-parity: home page has a Read Aloud menu\n${dump(rows)}`);
    }
    if (rows.some((r) => r.title === FIND_ANNOTATION)) {
      throw new Error(`main-menu-parity: home page has Find Annotation\n${dump(rows)}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

async function checkPdf(): Promise<void> {
  const { proc, client, frame } = await launchControlled([PDF]);
  try {
    await client.request(ControlCommand.WaitRenderIdle, []);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleFacingStepOne"]);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdSetColumns 6"]);
    await client.waitForRenderIdle();
    await client.request(ControlCommand.TestInvokeCommand, ["CmdDebugToggleRenderInfo"]);
    const rows = await menuRows(client, frame);
    checkInfoWindows(rows, "Render Queue Info");
    checkStepOne(rows, true);
    if (
      rows.some((r) => ["Three Columns", "Four Columns", "Automatic Columns", "Configure View..."].includes(r.title))
    ) {
      throw new Error(`main-menu-parity: obsolete Page Display items\n${dump(rows)}`);
    }
    checkColumns(rows, "6");
    const findAnnotation = rows.find((r) => r.title === FIND_ANNOTATION);
    if (!findAnnotation || findAnnotation.disabled) {
      throw new Error(`main-menu-parity: Find Annotation should be enabled for PDFs\n${dump(rows)}`);
    }
    for (const title of ["Show Whole Pages", "Read Columns: Show Whole Page"]) {
      const r = rows.find((x) => x.title === title);
      if (!r || !r.disabled) {
        throw new Error(`main-menu-parity: '${title}' should be disabled\n${dump(rows)}`);
      }
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

async function checkComic(): Promise<void> {
  const { proc, client, frame } = await launchControlled([COMIC]);
  try {
    await client.request(ControlCommand.WaitRenderIdle, []);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleAutomaticColumns"]);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdDebugToggleCacheInfo"]);
    const rows = await menuRows(client, frame);
    checkInfoWindows(rows, "Cache Info");
    checkColumns(rows, "Automatic");
    checkStepOne(rows, false);
    if (rows.some((r) => r.title === FIND_ANNOTATION)) {
      throw new Error(`main-menu-parity: comic has Find Annotation\n${dump(rows)}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await checkHome();
  await checkPdf();
  await checkComic();
}

if (import.meta.main) {
  await runStandalone(testit);
}
