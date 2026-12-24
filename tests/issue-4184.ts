// Test for issue #4184: multi-column page layout.
//
// Generates a 9-page PDF and checks fixed 3 / 4 column rows in non-continuous
// facing view, row navigation, automatic columns that follow the zoom level, and
// CmdSetColumns <n>.

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { cmdId, runStandalone, tmpPath, USE_NG } from "./util.ts";
import {
  clickAt,
  closeToolWindow,
  killAndWait,
  launchControlled,
  sendCommand,
  waitForExit,
  waitToolWindow,
} from "./win-automation.ts";
import {
  enumChildWindows,
  getClientRect,
  getWindowText,
  moveWindow,
  postMessage,
  sendMessage,
  sleep,
  VK_ESCAPE,
  WM_CLOSE,
  WM_KEYDOWN,
} from "./winapi.ts";
import { IS_MAC } from "./host.ts";

const kPageCount = 9;

function buildPdf(): Uint8Array {
  const kids = [];
  const objs: string[] = ["<< /Type /Catalog /Pages 2 0 R >>", ""];
  for (let i = 0; i < kPageCount; i++) {
    const pageObj = 3 + i * 2;
    kids.push(`${pageObj} 0 R`);
    const content = `0 0 0 rg 20 20 ${10 + i * 5} 60 re f`;
    objs.push(`<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] /Contents ${pageObj + 1} 0 R >>`);
    objs.push(`<< /Length ${content.length} >>\nstream\n${content}\nendstream`);
  }
  objs[1] = `<< /Type /Pages /Kids [${kids.join(" ")}] /Count ${kPageCount} >>`;
  let pdf = "%PDF-1.4\n";
  const offsets: number[] = [];
  objs.forEach((o, i) => {
    offsets.push(pdf.length);
    pdf += `${i + 1} 0 obj\n${o}\nendobj\n`;
  });
  const xref = pdf.length;
  pdf += `xref\n0 ${objs.length + 1}\n0000000000 65535 f \n`;
  for (const off of offsets) {
    pdf += `${String(off).padStart(10, "0")} 00000 n \n`;
  }
  pdf += `trailer\n<< /Size ${objs.length + 1} /Root 1 0 R >>\nstartxref\n${xref}\n%%EOF\n`;
  return new TextEncoder().encode(pdf);
}

type ColumnsState = { columns: number; automatic: boolean; configured: number; shown: string };

async function columns(client: ControlClient): Promise<ColumnsState> {
  const [, raw] = await client.request(ControlCommand.TestDisplayMode, ["columns"]);
  const s = String(raw ?? "").trim();
  const m = /^OK columns=(\d+) automatic=(\d+) configured=(\d+) contentBoxes=\d+ shown=(\S*)$/.exec(s);
  if (!m) {
    throw new Error(`issue-4184: TestDisplayMode columns: ${s}`);
  }
  return {
    columns: parseInt(m[1]!, 10),
    automatic: m[2] === "1",
    configured: parseInt(m[3]!, 10),
    shown: m[4]!,
  };
}

async function mode(client: ControlClient): Promise<string> {
  const [, raw] = await client.request(ControlCommand.TestDisplayMode, ["get"]);
  const s = String(raw ?? "").trim();
  const m = /^OK mode=(.*?) presentation=/.exec(s);
  if (!m) {
    throw new Error(`issue-4184: TestDisplayMode get: ${s}`);
  }
  return m[1]!;
}

async function invoke(client: ControlClient, cmd: string): Promise<void> {
  await client.request(ControlCommand.TestInvokeCommand, [cmd]);
}

async function expectColumns(client: ControlClient, what: string, want: Partial<ColumnsState>): Promise<ColumnsState> {
  let got: ColumnsState = { columns: 0, automatic: false, configured: 0, shown: "" };
  for (let i = 0; i < 60; i++) {
    await client.waitForRenderIdle().catch(() => {});
    got = await columns(client);
    const ok = Object.entries(want).every(([k, v]) => got[k as keyof ColumnsState] === v);
    if (ok) {
      return got;
    }
    await sleep(100);
  }
  throw new Error(`issue-4184: ${what}: got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`);
}

async function expectMode(client: ControlClient, what: string, want: string): Promise<void> {
  let got = "";
  for (let i = 0; i < 60; i++) {
    got = await mode(client);
    if (got === want) {
      return;
    }
    await sleep(100);
  }
  throw new Error(`issue-4184: ${what}: mode "${got}", want "${want}"`);
}

async function testConfigureView(client: ControlClient, frame: number, pid: number) {
  const checks = [
    "Continuous",
    "Automatic Columns",
    "Step One Page",
    "Show Cover Separately",
    "Manga Mode (right to left)",
    "Fit Width",
    "Fit Page",
    "Fit Height",
    "Fit Content",
    "100%",
  ] as const;
  async function configure(
    n: number,
    toggle: (typeof checks)[number][] = [],
    finish: "apply" | "cancel" | "close" | "escape" = "apply",
    checkPreview?: () => Promise<void>,
  ) {
    sendCommand(frame, cmdId("CmdConfigureView"));
    const w = await waitToolWindow(client, pid, "configureview", { title: "Configure View" });
    if (!w) {
      throw new Error("Configure View did not open");
    }
    await sleep(150);
    const { right: width, bottom: height } = getClientRect(w);
    const scale = width / 476;
    const click = (x: number, y: number) => clickAt(w, Math.round(x * scale), Math.round(y * scale), 100);
    if (n) {
      await click(41 + (n - 1) * 56, 67);
    }
    for (const name of toggle) {
      if (USE_NG) {
        const i = checks.indexOf(name);
        await click(i < 5 ? 24 : 252, 143 + 30 * (i % 5));
      } else {
        // The original dialog uses native child windows for checkboxes.
        enumChildWindows(w, (child) => {
          if (getWindowText(child).replace("&", "") !== name) return true;
          sendMessage(child, 0x00f5 /* BM_CLICK */, 0, 0);
          return false;
        });
      }
    }
    await checkPreview?.();
    if (finish === "escape") {
      postMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
      return;
    }
    if (finish === "close") {
      await closeToolWindow(client, "configureview", w);
      return;
    }
    await click(finish === "apply" ? 432 : 363, height / scale - 24);
  }
  const manga = "Manga Mode (right to left)";
  // Cancel must restore the page a subsequent zoom follows, even when
  // several pages fit and the scroll state describes the start of the row.
  await invoke(client, "CmdToggleAutomaticColumns");
  await invoke(client, "CmdZoom50");
  await invoke(client, "CmdGoToFirstPage");
  await client.waitForRenderIdle();
  const row = (await columns(client)).shown;
  const last = row.split(",").at(-1)!;
  if (last === "1") throw new Error("Expected several automatic columns");
  await client.request(ControlCommand.TestDisplayMode, ["zoom200-at-last"]);
  await invoke(client, "CmdZoom50");
  await expectColumns(client, "before cancel", { shown: row });
  await configure(3, [], "cancel", async () => {
    await expectColumns(client, "temporary fixed columns", { configured: 3 });
  });
  await expectColumns(client, "back to automatic", { automatic: true, shown: row });
  await invoke(client, "CmdZoom200");
  await client.waitForRenderIdle();
  if (!(await columns(client)).shown.split(",").includes(last)) throw new Error("Cancel lost the zoom anchor");
  await invoke(client, "CmdSinglePageView");
  await invoke(client, "CmdZoomFitWidth");
  await invoke(client, "CmdGoToLastPage");
  await expectColumns(client, "before preview", { shown: "9" });
  const view = async () => (await client.request(ControlCommand.TestDisplayMode, ["get"]))[1];
  const initial = await view();
  await configure(
    6,
    ["Step One Page", "Show Cover Separately", manga, "Continuous", "Automatic Columns"],
    "cancel",
    async () => {
      await expectMode(client, "live preview", "continuous facing");
      if (!(await columns(client)).automatic) throw new Error("Automatic Columns should preview immediately");
    },
  );
  await expectMode(client, "cancel view", "single page");
  await expectColumns(client, "cancel view", { columns: 1, automatic: false, shown: "9" });
  if ((await view()) !== initial) throw new Error("Cancel should restore Fit Width");
  await invoke(client, "CmdGoToFirstPage");
  await configure(3, ["Fit Height", "Fit Content", "100%"], "cancel", async () => {
    if (!String(await view()).includes("zoom=100")) throw new Error("100% should preview immediately");
  });
  if ((await view()) !== initial) throw new Error("Cancel should undo zoom changes");
  await configure(8, ["Continuous", "Fit Page"]);
  if (!String(await view()).includes("zoom=fit page")) throw new Error("Apply should keep Fit Page");
  await expectMode(client, "apply view", "continuous facing");
  await expectColumns(client, "eight boxes", { columns: 8, automatic: false });
  await configure(0, ["Automatic Columns"]);
  await expectColumns(client, "automatic", { automatic: true, configured: 8 });
  await configure(3, ["Automatic Columns"], "close", async () => {
    if ((await columns(client)).configured !== 3) throw new Error("Column selection should preview immediately");
  });
  await expectColumns(client, "close restores automatic layout", { automatic: true, configured: 8 });
  await configure(2, ["Continuous"]);
  await expectMode(client, "second box", "facing");
  await expectColumns(client, "second box", { columns: 2, automatic: false });
  await configure(4, ["Step One Page", "Show Cover Separately", manga]);
  await expectMode(client, "separate cover", "book view");
  await expectColumns(client, "cover alone", { columns: 2, shown: "1" });
  await invoke(client, "CmdGoToNextPage");
  await expectColumns(client, "after cover", { shown: "2,3" });
  const { raw } = await client.layout();
  const x = (n: number) => Number(new RegExp(`page n=${n} shown=1 pos=(-?[0-9]+),`).exec(raw)?.[1]);
  if (!(x(2) > x(3))) throw new Error("Manga Mode should put page 2 to the right of page 3");
  await invoke(client, "CmdGoToNextPage");
  await expectColumns(client, "step by one", { shown: "3,4" });
  // Cancelling after unchecking Step One Page must restore the overlapping row
  // even when its start page sits inside the previewed row.
  await configure(0, ["Step One Page"], "cancel", async () => {
    if ((await columns(client)).shown !== "2,3") throw new Error("Expected unchecking Step One Page to show 2,3");
  });
  await expectColumns(client, "cancel restores overlapping row", { shown: "3,4" });
  await configure(6, ["Step One Page", manga], "escape", async () => {
    if ((await columns(client)).shown !== "1,2,3,4,5,6") throw new Error("Expected six pages in the preview");
  });
  await expectMode(client, "escape restores cover", "book view");
  await expectColumns(client, "escape restores overlapping row", { shown: "3,4" });
  await invoke(client, "CmdGoToFirstPage");
  await configure(0, ["Step One Page", manga, "Continuous"]);
  await expectMode(client, "preserve cover", "continuous book view");
  await configure(2);
  await expectMode(client, "replace book with facing", "continuous facing");
  await configure(1, ["Continuous"]);
  await expectMode(client, "first box", "single page");
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("issue-4184.pdf");
  writeFileSync(pdf, buildPdf());

  const { proc, client, frame } = await launchControlled([pdf]);
  try {
    await client.waitForRenderIdle();
    moveWindow(frame, 40, 40, 1000, 800);
    await client.waitForRenderIdle();

    // start in non-continuous single page view
    await invoke(client, "CmdSinglePageView");
    if ((await mode(client)) === "continuous") {
      await invoke(client, "CmdToggleContinuousView");
    }
    await expectMode(client, "single page", "single page");
    if (!IS_MAC) {
      await testConfigureView(client, frame, proc.pid);
    }

    // 3 columns: one row of 3 pages, paging moves a whole row
    await invoke(client, "CmdSetColumns 3");
    await expectMode(client, "three columns mode", "facing");
    await expectColumns(client, "three columns", {
      columns: 3,
      automatic: false,
      configured: 3,
      shown: "1,2,3",
    });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "three columns next", { columns: 3, shown: "4,5,6" });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "three columns last", { columns: 3, shown: "7,8,9" });
    await invoke(client, "CmdGoToNextPage");
    await sleep(200);
    await expectColumns(client, "three columns at end", { shown: "7,8,9" });
    await invoke(client, "CmdGoToPrevPage");
    await expectColumns(client, "three columns prev", { shown: "4,5,6" });

    // 4 columns
    await invoke(client, "CmdSetColumns 4");
    await expectColumns(client, "four columns", {
      columns: 4,
      automatic: false,
      configured: 4,
      shown: "1,2,3,4",
    });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "four columns next", { columns: 4, shown: "5,6,7,8" });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "four columns last", { columns: 4, shown: "9" });

    await invoke(client, "CmdToggleFacingStepOne");
    await invoke(client, "CmdGoToLastPage");
    await expectColumns(client, "step one End from partial row", { shown: "6,7,8,9" });
    await invoke(client, "CmdGoToFirstPage");
    await invoke(client, "CmdGoToLastPage");
    await expectColumns(client, "step one End", { shown: "6,7,8,9" });
    await invoke(client, "CmdGoToPrevPage");
    await expectColumns(client, "step one previous", { shown: "5,6,7,8" });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "step one next", { shown: "6,7,8,9" });
    await invoke(client, "CmdToggleFacingStepOne");

    // continuous keeps the explicit columns
    await invoke(client, "CmdToggleContinuousView");
    await expectMode(client, "continuous facing", "continuous facing");
    await expectColumns(client, "continuous four columns", {
      columns: 4,
      automatic: false,
      configured: 4,
      shown: "1,2,3,4,5,6,7,8,9",
    });

    // automatic: column count follows the zoom level
    await invoke(client, "CmdToggleAutomaticColumns");
    await invoke(client, "CmdZoomFitPage");
    const fit = await expectColumns(client, "automatic fit page", { automatic: true });
    await invoke(client, "CmdZoom50");
    const small = await expectColumns(client, "automatic 50%", { automatic: true });
    if (small.columns <= fit.columns || small.columns < 2) {
      throw new Error(`issue-4184: automatic 50% columns ${small.columns} not > fit ${fit.columns}`);
    }
    await invoke(client, "CmdZoom100");
    const hundred = await expectColumns(client, "automatic 100%", { automatic: true });
    await invoke(client, "CmdZoom200");
    const big = await expectColumns(client, "automatic 200%", { automatic: true });
    if (!(big.columns <= hundred.columns && hundred.columns <= small.columns)) {
      throw new Error(
        `issue-4184: automatic columns should fall as zoom rises: fit=${fit.columns} 50=${small.columns} 100=${hundred.columns} 200=${big.columns}`,
      );
    }

    // turning automatic off restores the fixed count
    await invoke(client, "CmdToggleAutomaticColumns");
    await expectColumns(client, "automatic off", { columns: 4, automatic: false, configured: 4 });

    // generic command with an explicit count
    await invoke(client, "CmdSetColumns 6");
    await expectColumns(client, "CmdSetColumns 6", { columns: 6, automatic: false, configured: 6 });

    // single page clears the explicit count and automatic mode
    await invoke(client, "CmdSinglePageView");
    await expectMode(client, "back to single page", "continuous");
    await expectColumns(client, "single page", { columns: 1, automatic: false, configured: 0 });

    // 2 columns (facing) and a 2-column book view still use the legacy rows
    await invoke(client, "CmdFacingView");
    await expectMode(client, "facing mode", "continuous facing");
    await expectColumns(client, "facing two columns", { columns: 2, automatic: false, configured: 0 });
    await invoke(client, "CmdToggleContinuousView");
    await expectColumns(client, "facing non-continuous 2 cols", { columns: 2, shown: "1,2" });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "facing 2 cols next", { shown: "3,4" });

    // book view keeps page 1 alone, then pairs 2-3
    await invoke(client, "CmdBookView");
    await invoke(client, "CmdGoToFirstPage");
    await expectMode(client, "book view", "book view");
    await expectColumns(client, "book cover", { columns: 2, shown: "1" });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "book pages 2-3", { shown: "2,3" });

    // automatic in non-continuous facing: zooming out adds columns and their
    // newly shown pages need real geometry (issue #4184)
    await invoke(client, "CmdToggleAutomaticColumns");
    await invoke(client, "CmdGoToFirstPage");
    await invoke(client, "CmdZoomFitPage");
    await expectColumns(client, "automatic non-continuous fit", { automatic: true });
    await invoke(client, "CmdZoom50");
    let wide = await columns(client);
    for (let i = 0; i < 60; i++) {
      await client.waitForRenderIdle().catch(() => {});
      wide = await columns(client);
      const shownCount = wide.shown.split(",").filter(Boolean).length;
      if (wide.columns >= 2 && shownCount === wide.columns) {
        break;
      }
      await sleep(100);
    }
    const shownPages = wide.shown.split(",").filter(Boolean);
    if (wide.columns < 2 || shownPages.length !== wide.columns) {
      throw new Error(`issue-4184: automatic non-continuous 50%: ${JSON.stringify(wide)}`);
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }

  const fullDir = tmpPath("issue-4184-fullscreen");
  mkdirSync(fullDir, { recursive: true });
  writeFileSync(
    join(fullDir, "SumatraPDF-settings.txt"),
    "RestoreSession = false\nDefaultDisplayMode = single page\nFullscreen [\n DisplayMode = book view\n]\n",
  );
  const full = await launchControlled(["-appdata", fullDir, pdf]);
  try {
    await full.client.waitForRenderIdle();
    await invoke(full.client, "CmdSetColumns 4");
    await invoke(full.client, "CmdGoToNextPage");
    for (const action of ["fullscreen", "presentation"]) {
      await expectColumns(full.client, "before " + action, { shown: "5,6,7,8" });
      await full.client.request(ControlCommand.TestDisplayMode, [action]);
      await expectColumns(full.client, action + " book view", { columns: 2, shown: "4,5" });
      await full.client.request(ControlCommand.TestDisplayMode, [action]);
      await expectColumns(full.client, "after " + action, { columns: 4, shown: "5,6,7,8" });
    }
    await full.client.request(ControlCommand.TestDisplayMode, ["fullscreen"]);
    await invoke(full.client, "CmdGoToFirstPage");
    await expectColumns(full.client, "navigate to cover", { shown: "1" });
    await full.client.request(ControlCommand.TestDisplayMode, ["fullscreen"]);
    await expectColumns(full.client, "keep fullscreen navigation", { shown: "1,2,3,4" });
  } finally {
    await killAndWait(full.proc);
  }

  // the column settings are persisted in the per-document FileState
  const appdata = tmpPath("issue-4184-appdata");
  rmSync(appdata, { recursive: true, force: true });
  mkdirSync(appdata, { recursive: true });
  const settingsPath = join(appdata, "SumatraPDF-settings.txt");
  writeFileSync(
    settingsPath,
    "UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\nReuseInstance = false\nRememberOpenedFiles = true\n" +
      `FileStates [\n[\nFilePath = ${pdf}\nDisplayMode = continuous facing\nZoom = fit page\nPageNo = 1\nColumns = 5\nAutomaticColumns = false\n]\n]\n`,
  );
  const second = await launchControlled(["-appdata", appdata, pdf], { saveSettings: true });
  try {
    await second.client.waitForRenderIdle();
    await expectColumns(second.client, "restored columns", { columns: 5, automatic: false, configured: 5 });
    await invoke(second.client, "CmdSetColumns 4");
    await expectColumns(second.client, "four columns before close", { columns: 4, automatic: false, configured: 4 });
    await invoke(second.client, "CmdToggleAutomaticColumns");
    await expectColumns(second.client, "automatic before close", { automatic: true, configured: 4 });
    postMessage(second.frame, WM_CLOSE, 0, 0);
    if (!(await waitForExit(second.proc))) {
      throw new Error("issue-4184: did not exit after WM_CLOSE");
    }
  } finally {
    second.client.close();
    await killAndWait(second.proc);
  }
  const saved = readFileSync(settingsPath, "utf8");
  if (!/^\s*Columns = 4$/m.test(saved) || !/^\s*AutomaticColumns = true$/m.test(saved)) {
    throw new Error(`issue-4184: column settings not saved:\n${saved}`);
  }
  const third = await launchControlled(["-appdata", appdata, pdf], { saveSettings: true });
  try {
    await third.client.waitForRenderIdle();
    await expectMode(third.client, "restored automatic mode", "continuous facing");
    const restored = await expectColumns(third.client, "restored automatic", { automatic: true, configured: 4 });
    if (restored.columns < 1 || restored.columns > 8) {
      throw new Error(`issue-4184: restored automatic columns out of range: ${restored.columns}`);
    }
  } finally {
    await third.client.quit().catch(() => {});
    await killAndWait(third.proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
