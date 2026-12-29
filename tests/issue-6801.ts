// Floating Find belongs to its tab. The Annotations window follows the active document.
import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { basename, join } from "node:path";
import { ControlCommand } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { migrate, waitFor } from "./tab-drag-to-window.ts";
import { assemblePdf, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import {
  enumWindows,
  getWindowPid,
  getWindowRect,
  getWindowText,
  getWorkArea,
  isWindowVisible,
  moveWindow,
} from "./winapi.ts";

function pdf(dir: string, name: string, text: string, notes: string[]) {
  const path = join(dir, name);
  const refs = notes.map((_, i) => `${6 + i} 0 R`).join(" ");
  const stream = `BT /F1 14 Tf 40 100 Td (${text}) Tj ET`;
  const data = assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Annots [${refs}] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>`,
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`,
    ...notes.map(
      (note, i) =>
        `<< /Type /Annot /Subtype /Text /Rect [20 ${240 - i * 40} 40 ${260 - i * 40}] /Contents (${note}) >>`,
    ),
  ]);
  writeFileSync(path, data, "latin1");
  return path;
}

async function findWindow(pid: number) {
  return pollUntil(
    () => {
      let found = 0;
      enumWindows((hwnd) => {
        if (getWindowPid(hwnd) === pid && isWindowVisible(hwnd) && getWindowText(hwnd) === "Find") {
          found = hwnd;
          return false;
        }
        return true;
      });
      return found;
    },
    (hwnd) => hwnd !== 0,
    { error: "Find window did not appear" },
  );
}

export async function testit(): Promise<void> {
  const dir = writeAppdata(
    "issue-6801",
    "UiLanguage = en\nUseTabs = true\nSearchUIFloating = true\nFindHistoryPerTab = true\nShowAnnotationWindowOnOpen = false",
  );
  const a = pdf(dir, "a.pdf", "alpha", ["alpha"]);
  const b = pdf(dir, "b.pdf", "beta beta beta", ["beta", "another"]);
  const { proc, client } = await launchControlled(["-appdata", dir, a, b]);
  try {
    await client.waitForRenderIdle();
    const { count } = await client.selectTab();
    const select = async (index: number) => {
      await client.selectTab(count - 2 + index);
      await client.waitForRenderIdle();
    };
    const request = async (cmd: ControlCommand, ...args: string[]) => {
      const [code, text] = await client.request(cmd, args);
      assert.equal(code, 0, String(text));
      return String(text);
    };
    const find = (action: string) => request(ControlCommand.TestFindUiState, action);
    const place = async (offset: number) => {
      if (!IS_WIN) return;
      const hwnd = await findWindow(proc.pid!);
      const area = getWorkArea();
      moveWindow(hwnd, area.left + offset, area.top + offset, 520 + offset, 360 + offset);
      return getWindowRect(hwnd);
    };
    await select(0);
    assert.match(await find("show-all"), /compact=0 floating=1/);
    await find("search:alpha");
    const first = await place(40);
    await select(1);
    assert.match(await find("show-all"), /compact=0 floating=1/);
    const second = await place(120);
    if (IS_WIN) assert.notDeepEqual(first, second);
    assert.match(await find("toggle-first"), /compact=1 floating=0/);
    await select(0);
    assert.match(await find("state"), /compact=0 floating=1/);
    if (IS_WIN) assert.deepEqual(getWindowRect(await findWindow(proc.pid!)), first);
    await select(1);
    assert.match(await find("state"), /compact=1 floating=0/);
    assert.match(await find("toggle-first"), /compact=0 floating=1/);
    if (IS_WIN) assert.deepEqual(getWindowRect(await findWindow(proc.pid!)), second);
    await find("pages:1");
    await find("search:beta");
    const expectSearch = async (term: string, range = "", index?: number) => {
      const count = term === "alpha" ? 1 : 3;
      const state = await pollUntil(
        () => find("state"),
        (s) =>
          s.includes("busy=0") &&
          s.includes(`matches=${count} `) &&
          s.includes(`range=${range} term=${term}`) &&
          (index === undefined || s.includes(`index=${index} `)),
        { error: (s) => `expected ${term} after moving tab, got ${s}` },
      );
      assert.equal((await request(ControlCommand.TestFindHistory)).trim(), term);
      return state;
    };
    const moveB = async (out: boolean) => {
      const rows = await migrate(client, 0, -1, 0);
      const tab = rows.find((r) => basename(r.path) === "b.pdf");
      assert(tab);
      await migrate(client, tab.win, tab.tab, out ? -1 : 0);
      await waitFor(client, out ? "win0: a.pdf | win1: b.pdf" : "win0: a.pdf b.pdf", "move b.pdf");
    };
    await expectSearch("beta", "1", 0);
    await request(ControlCommand.TestInvokeCommand, "CmdFindNext");
    await expectSearch("beta", "1", 1);
    await moveB(true);
    assert.match(await expectSearch("alpha"), /compact=0 floating=2/);
    await moveB(false);
    assert.match(await expectSearch("beta", "1", 1), /compact=0 floating=1/);
    if (IS_WIN) assert.deepEqual(getWindowRect(await findWindow(proc.pid!)), second);
    await request(ControlCommand.TestInvokeCommand, "CmdFindNext");
    await expectSearch("beta", "1", 2);
    await select(0);
    assert.match(await expectSearch("alpha"), /compact=0 floating=1/);
    if (IS_WIN) assert.deepEqual(getWindowRect(await findWindow(proc.pid!)), first);

    // A background tab already has a saved search. Keep its sidebar even
    // when the destination tab has since changed the default to compact.
    await select(1);
    await request(ControlCommand.TestInvokeCommand, "CmdFindSidebar");
    await expectSearch("beta", "1");
    await select(0);
    await find("toggle-first");
    await find("search:alpha");
    await expectSearch("alpha");
    await moveB(true);
    assert.match(await expectSearch("alpha"), /compact=1 floating=1/);
    await moveB(false);
    assert.match(await expectSearch("beta", "1"), /sidebar=1/);
    await find("hide-first");
    await select(0);
    assert.match(await expectSearch("alpha"), /compact=1 floating=0/);
    await find("hide-first");

    await request(ControlCommand.TestInvokeCommand, "CmdToggleEditPDF");
    await request(ControlCommand.TestInvokeCommand, "CmdFindAnnotation");
    const list = (...args: string[]) => request(ControlCommand.TestAnnotFilter, ...args);
    assert.match(await list("set", "alpha"), /floatVisible=1 .*nAll=1 nVisible=1/);
    await select(1);
    assert.match(await list(), /floatVisible=1 .*nAll=2 nVisible=0 sel=-1/);
    await select(0);
    assert.match(await list(), /floatVisible=1 .*nAll=1 nVisible=1/);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
