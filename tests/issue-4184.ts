// Test for issue #4184: multi-column page layout.
//
// Generates a 9-page PDF and checks fixed 3 / 4 column rows in non-continuous
// facing view, row navigation, liquid columns that follow the zoom level, and
// CmdSetColumns <n>.

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, waitForExit } from "./win-automation.ts";
import { moveWindow, postMessage, sleep, WM_CLOSE } from "./winapi.ts";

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

type ColumnsState = { columns: number; liquid: boolean; configured: number; shown: string };

async function columns(client: ControlClient): Promise<ColumnsState> {
  const [, raw] = await client.request(ControlCommand.TestDisplayMode, ["columns"]);
  const s = String(raw ?? "").trim();
  const m = /^OK columns=(\d+) liquid=(\d+) configured=(\d+) shown=(\S*)$/.exec(s);
  if (!m) {
    throw new Error(`issue-4184: TestDisplayMode columns: ${s}`);
  }
  return {
    columns: parseInt(m[1]!, 10),
    liquid: m[2] === "1",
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
  let got: ColumnsState = { columns: 0, liquid: false, configured: 0, shown: "" };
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

    // 3 columns: one row of 3 pages, paging moves a whole row
    await invoke(client, "CmdThreeColumns");
    await expectMode(client, "three columns mode", "facing");
    await expectColumns(client, "three columns", {
      columns: 3,
      liquid: false,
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
    await invoke(client, "CmdFourColumns");
    await expectColumns(client, "four columns", {
      columns: 4,
      liquid: false,
      configured: 4,
      shown: "1,2,3,4",
    });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "four columns next", { columns: 4, shown: "5,6,7,8" });
    await invoke(client, "CmdGoToNextPage");
    await expectColumns(client, "four columns last", { columns: 4, shown: "9" });

    // continuous keeps the explicit columns
    await invoke(client, "CmdToggleContinuousView");
    await expectMode(client, "continuous facing", "continuous facing");
    await expectColumns(client, "continuous four columns", {
      columns: 4,
      liquid: false,
      configured: 4,
      shown: "1,2,3,4,5,6,7,8,9",
    });

    // liquid: column count follows the zoom level
    await invoke(client, "CmdToggleLiquidColumns");
    await invoke(client, "CmdZoomFitPage");
    const fit = await expectColumns(client, "liquid fit page", { liquid: true });
    await invoke(client, "CmdZoom50");
    const small = await expectColumns(client, "liquid 50%", { liquid: true });
    if (small.columns <= fit.columns || small.columns < 2) {
      throw new Error(`issue-4184: liquid 50% columns ${small.columns} not > fit ${fit.columns}`);
    }
    await invoke(client, "CmdZoom100");
    const hundred = await expectColumns(client, "liquid 100%", { liquid: true });
    await invoke(client, "CmdZoom200");
    const big = await expectColumns(client, "liquid 200%", { liquid: true });
    if (!(big.columns <= hundred.columns && hundred.columns <= small.columns)) {
      throw new Error(
        `issue-4184: liquid columns should fall as zoom rises: fit=${fit.columns} 50=${small.columns} 100=${hundred.columns} 200=${big.columns}`,
      );
    }

    // turning liquid off restores the fixed count
    await invoke(client, "CmdToggleLiquidColumns");
    await expectColumns(client, "liquid off", { columns: 4, liquid: false, configured: 4 });

    // generic command with an explicit count
    await invoke(client, "CmdSetColumns 6");
    await expectColumns(client, "CmdSetColumns 6", { columns: 6, liquid: false, configured: 6 });

    // single page clears the explicit count and liquid mode
    await invoke(client, "CmdSinglePageView");
    await expectMode(client, "back to single page", "continuous");
    await expectColumns(client, "single page", { columns: 1, liquid: false, configured: 0 });

    // 2 columns (facing) and a 2-column book view still use the legacy rows
    await invoke(client, "CmdFacingView");
    await expectMode(client, "facing mode", "continuous facing");
    await expectColumns(client, "facing two columns", { columns: 2, liquid: false, configured: 0 });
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

    // liquid in non-continuous facing: zooming out adds columns and their
    // newly shown pages need real geometry (issue #4184)
    await invoke(client, "CmdToggleLiquidColumns");
    await invoke(client, "CmdGoToFirstPage");
    await invoke(client, "CmdZoomFitPage");
    await expectColumns(client, "liquid non-continuous fit", { liquid: true });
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
      throw new Error(`issue-4184: liquid non-continuous 50%: ${JSON.stringify(wide)}`);
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }

  // the column settings are persisted in the per-document FileState
  const appdata = tmpPath("issue-4184-appdata");
  rmSync(appdata, { recursive: true, force: true });
  mkdirSync(appdata, { recursive: true });
  const settingsPath = join(appdata, "SumatraPDF-settings.txt");
  writeFileSync(
    settingsPath,
    "UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\nReuseInstance = false\nRememberOpenedFiles = true\n" +
      `FileStates [\n[\nFilePath = ${pdf}\nDisplayMode = continuous facing\nZoom = fit page\nPageNo = 1\nColumns = 5\nLiquidColumns = false\n]\n]\n`,
  );
  const second = await launchControlled(["-appdata", appdata, pdf], { saveSettings: true });
  try {
    await second.client.waitForRenderIdle();
    await expectColumns(second.client, "restored columns", { columns: 5, liquid: false, configured: 5 });
    await invoke(second.client, "CmdFourColumns");
    await expectColumns(second.client, "four columns before close", { columns: 4, liquid: false, configured: 4 });
    await invoke(second.client, "CmdToggleLiquidColumns");
    await expectColumns(second.client, "liquid before close", { liquid: true, configured: 4 });
    postMessage(second.frame, WM_CLOSE, 0, 0);
    if (!(await waitForExit(second.proc))) {
      throw new Error("issue-4184: did not exit after WM_CLOSE");
    }
  } finally {
    second.client.close();
    await killAndWait(second.proc);
  }
  const saved = readFileSync(settingsPath, "utf8");
  if (!/^\s*Columns = 4$/m.test(saved) || !/^\s*LiquidColumns = true$/m.test(saved)) {
    throw new Error(`issue-4184: column settings not saved:\n${saved}`);
  }
  const third = await launchControlled(["-appdata", appdata, pdf], { saveSettings: true });
  try {
    await third.client.waitForRenderIdle();
    await expectMode(third.client, "restored liquid mode", "continuous facing");
    const restored = await expectColumns(third.client, "restored liquid", { liquid: true, configured: 4 });
    if (restored.columns < 1 || restored.columns > 8) {
      throw new Error(`issue-4184: restored liquid columns out of range: ${restored.columns}`);
    }
  } finally {
    await third.client.quit().catch(() => {});
    await killAndWait(third.proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
