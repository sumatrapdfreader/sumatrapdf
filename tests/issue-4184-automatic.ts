// Issue #4184: automatic columns keep the page being read when the zoom changes,
// center a lone column, fit rotated stacks and don't measure the content of
// every page. The toolbar's fit buttons bring back the columns.
//
// Run: bun tests/issue-4184-automatic.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { assemblePdf, makePng, makeZip, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { moveWindow, sleep } from "./winapi.ts";

type State = { columns: number; automatic: boolean; contentBoxes: number; shown: number[] };
type Page = { n: number; x: number; y: number; dx: number; dy: number };

function fail(msg: string): never {
  throw new Error(`issue-4184-automatic: ${msg}`);
}

function makePdf(sizes: [number, number, string?][]): string {
  const objs = ["<< /Type /Catalog /Pages 2 0 R >>", ""];
  const kids: string[] = [];
  for (const [dx, dy, attrs = ""] of sizes) {
    const n = objs.length + 1;
    kids.push(`${n} 0 R`);
    objs.push(`<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${dx} ${dy}] ${attrs} /Contents ${n + 1} 0 R >>`);
    const s = "0 0 0 rg 40 40 80 120 re f";
    objs.push(`<< /Length ${s.length} >>\nstream\n${s}\nendstream`);
  }
  objs[1] = `<< /Type /Pages /Count ${sizes.length} /Kids [${kids.join(" ")}] >>`;
  return assemblePdf(objs);
}

async function action(client: ControlClient, name: string): Promise<string> {
  const [, raw] = await client.request(ControlCommand.TestDisplayMode, [name]);
  const s = String(raw ?? "").trim();
  if (!s.startsWith("OK")) {
    fail(`${name}: ${s}`);
  }
  return s;
}

async function state(client: ControlClient): Promise<State> {
  const s = await action(client, "columns");
  const m = /columns=(\d+) automatic=(\d+) configured=\d+ contentBoxes=(\d+) shown=(\S*)$/.exec(s);
  if (!m) {
    fail(`columns: ${s}`);
  }
  return { columns: +m[1]!, automatic: m[2] === "1", contentBoxes: +m[3]!, shown: m[4]!.split(",").map(Number) };
}

async function invoke(client: ControlClient, ...cmds: string[]): Promise<State> {
  for (const cmd of cmds) {
    await client.request(ControlCommand.TestInvokeCommand, [cmd]);
    await client.waitForRenderIdle().catch(() => {});
  }
  return state(client);
}

async function pages(client: ControlClient): Promise<Page[]> {
  const raw = (await client.layout()).raw;
  const res: Page[] = [];
  for (const m of raw.matchAll(/page n=(\d+) shown=\d+ pos=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/g)) {
    res.push({ n: +m[1]!, x: +m[2]!, y: +m[3]!, dx: +m[4]!, dy: +m[5]! });
  }
  return res;
}

async function open(name: string, doc: string | Buffer, extra: string[] = []) {
  const dir = tmpPath(`issue-4184-automatic-${name}`);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const path = join(dir, typeof doc === "string" ? "test.pdf" : "test.cbz");
  writeFileSync(path, doc, "latin1");
  const settings = [
    "UiLanguage = en",
    "ReuseInstance = false",
    "RestoreSession = false",
    "CheckForUpdates = false",
    "RememberOpenedFiles = false",
    "DefaultDisplayMode = single page",
    "DefaultZoom = 100%",
    ...extra,
    "",
  ];
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), settings.join("\n"));
  const res = await launchControlled(["-appdata", dir, path]);
  await res.client.waitForRenderIdle();
  moveWindow(res.frame, 40, 40, 1000, 800);
  await sleep(300);
  await res.client.waitForRenderIdle();
  return res;
}

async function testToolbar(): Promise<void> {
  const uniform = Array.from({ length: 24 }, (): [number, number] => [200, 300]);
  const { proc, client } = await open("toolbar", makePdf(uniform));
  try {
    // the toolbar's fit buttons restore the fixed count when unchecked
    for (const cmd of ["CmdZoomFitWidthAndContinuous", "CmdZoomFitPageAndSinglePage"]) {
      let s = await invoke(client, "CmdSinglePageView", "CmdSetColumns 4");
      if (s.columns !== 4) {
        fail(`four columns: ${JSON.stringify(s)}`);
      }
      s = await invoke(client, cmd);
      if (s.columns !== 1) {
        fail(`${cmd} on: ${JSON.stringify(s)}`);
      }
      s = await invoke(client, cmd);
      if (s.columns !== 4) {
        fail(`${cmd} off: want 4 columns, got ${JSON.stringify(s)}`);
      }
      await invoke(client, "CmdZoom50", "CmdToggleAutomaticColumns", cmd);
      s = await invoke(client, cmd);
      if (!s.automatic || s.columns < 3) {
        fail(`${cmd} off: want automatic columns, got ${JSON.stringify(s)}`);
      }
      await invoke(client, "CmdToggleAutomaticColumns");
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }
}

async function testAnchor(): Promise<void> {
  const uniform = Array.from({ length: 24 }, (): [number, number] => [200, 300]);
  const { proc, client, frame } = await open("anchor", makePdf(uniform));
  try {
    // zooming in at a page keeps it, even when it no longer shares a row with
    // the row's first page
    let s = await invoke(client, "CmdGoToFirstPage", "CmdToggleAutomaticColumns", "CmdZoom50");
    if (s.columns < 3 || s.shown[0] !== 1) {
      fail(`automatic at 50%: ${JSON.stringify(s)}`);
    }
    const last = s.shown[s.shown.length - 1]!;
    await action(client, "zoom200-at-last");
    s = await state(client);
    if (s.columns >= last || !s.shown.includes(last)) {
      fail(`zooming in at page ${last} shows ${JSON.stringify(s)}`);
    }
    // out and in again without a point: still the same page
    s = await invoke(client, "CmdZoom50");
    if (!s.shown.includes(last)) {
      fail(`zooming out from page ${last} shows ${JSON.stringify(s)}`);
    }
    s = await invoke(client, "CmdZoom200");
    if (!s.shown.includes(last)) {
      fail(`zooming back in lost page ${last}: ${JSON.stringify(s)}`);
    }

    // Explicit navigation replaces the old anchor, even at a row boundary.
    await invoke(client, "CmdZoom50", "CmdGoToNextPage", "CmdGoToFirstPage");
    s = await invoke(client, "CmdZoom200");
    if (s.shown[0] !== 1) {
      fail(`zoom after Home returned to a stale anchor: ${JSON.stringify(s)}`);
    }

    // Anchor the last visible page again before narrowing the window.
    await invoke(client, "CmdZoom50");
    await action(client, "zoom200-at-last");
    s = await invoke(client, "CmdZoom50");
    const wide = s.columns;
    moveWindow(frame, 40, 40, 420, 800);
    for (let i = 0; i < 50 && s.columns === wide; i++) {
      await sleep(100);
      s = await state(client);
    }
    if (s.columns >= wide || !s.shown.includes(last)) {
      fail(`narrow window lost page ${last}: ${JSON.stringify(s)}`);
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }
}

// turned on at Fit Width, automatic columns keep the zoom instead of going to one
// column, and a wider window gets more of them
async function testFitWidth(): Promise<void> {
  const uniform = Array.from({ length: 24 }, (): [number, number] => [200, 300]);
  for (const continuous of [false, true]) {
    const { proc, client, frame } = await open("fit-width", makePdf(uniform));
    try {
      if (continuous) {
        await invoke(client, "CmdToggleContinuousView");
      }
      for (const [cmd, want] of [
        ["CmdSinglePageView", 1],
        ["CmdFacingView", 2],
        ["CmdSetColumns 4", 4],
      ] as [string, number][]) {
        moveWindow(frame, 40, 40, 700, 800);
        await sleep(300);
        await invoke(client, cmd, "CmdZoomFitWidth");
        const before = await pages(client);
        let s = await invoke(client, "CmdToggleAutomaticColumns");
        const after = await pages(client);
        if (!s.automatic || s.columns !== want) {
          fail(`${cmd} at Fit Width, continuous=${continuous}: ${JSON.stringify(s)}`);
        }
        if (Math.abs(before[0]!.dx - after[0]!.dx) > 4) {
          fail(`${cmd} at Fit Width: page width ${before[0]!.dx} became ${after[0]!.dx}`);
        }
        moveWindow(frame, 40, 40, 1500, 800);
        for (let i = 0; i < 50 && s.columns <= want; i++) {
          await sleep(100);
          s = await state(client);
        }
        if (s.columns <= want) {
          fail(`${cmd}: a wider window still has ${s.columns} columns`);
        }
      }
      // Fit Visible fills the cross-axis like Fit Width, so turning on
      // Automatic Columns keeps the current zoom instead of refitting one page.
      moveWindow(frame, 40, 40, 700, 800);
      await sleep(300);
      await invoke(client, "CmdFacingView", "CmdZoomFitVisible");
      const beforeVis = await pages(client);
      const sVis = await invoke(client, "CmdToggleAutomaticColumns");
      const afterVis = await pages(client);
      if (!sVis.automatic || Math.abs(beforeVis[0]!.dx - afterVis[0]!.dx) > 4) {
        fail(
          `CmdFacingView at Fit Visible, continuous=${continuous}: width ${beforeVis[0]!.dx} -> ${afterVis[0]!.dx}, ${JSON.stringify(sVis)}`,
        );
      }
    } finally {
      await client.quit().catch(() => {});
      await killAndWait(proc);
    }
  }
}

// A lone page at the end of a comic can be wider than any column in a
// complete row. It must not push the other rows off screen.
async function testFixedFits(comic: boolean): Promise<void> {
  const sizes = Array.from({ length: 13 }, (_, i): [number, number] => [i % 3 === 0 ? 550 : 400, 800]);
  const doc = comic
    ? makeZip(sizes.map(([w, h], i) => ({ name: `${i}.png`, data: makePng(w, h, [40, 0, 50]) })))
    : makePdf(sizes);
  const { proc, client } = await open("fits", doc);
  try {
    for (const continuous of [false, true]) {
      if (continuous) await invoke(client, "CmdToggleContinuousView");
      for (const count of [2, 3, 4]) {
        // Check the three-column row in right-to-left reading order.
        if (count >= 3) await invoke(client, "CmdToggleMangaMode");
        await invoke(client, `CmdSetColumns ${count}`, "CmdGoToFirstPage");
        for (const fit of [
          "FitWidth",
          "FitPage",
          "FitByOrientation",
          "ShrinkToFit",
          "FitHeight",
          "FitContent",
          "FitVisible",
        ]) {
          const s = await invoke(client, "CmdZoom" + fit, "CmdGoToFirstPage");
          const { raw } = await client.layout();
          const canvas = /item name=canvas visible=1 rect=-?\d+,-?\d+,(\d+),(\d+)/.exec(raw);
          const row = [...raw.matchAll(/page n=(\d+) shown=1 pos=\S+ screen=(-?\d+),(-?\d+),(\d+),(\d+)/g)].slice(
            0,
            count,
          );
          const what = `${comic ? "CBZ" : "PDF"} continuous=${continuous} columns=${count} ${fit}`;
          if (!canvas || s.columns !== count || row.length !== count) fail(`${what}: missing row`);
          const width = Number(canvas[1]);
          const height = Number(canvas[2]);
          const content = fit === "FitContent" || fit === "FitVisible";
          for (const m of row) {
            const [n, x, , dx, dy] = m.slice(1).map(Number) as [number, number, number, number, number];
            // Solid images have 25% margins. The PDF paints x=40..120.
            const pageWidth = sizes[n - 1]![0];
            const left = content ? x + dx * (comic ? 0.25 : 40 / pageWidth) : x;
            const right = content ? x + dx * (comic ? 0.75 : 120 / pageWidth) : x + dx;
            if (fit !== "FitHeight" && (left < -2 || right > width + 2)) {
              fail(`${what}: page ${n} spans ${left}..${right} in ${width}`);
            }
            if (["FitPage", "FitHeight", "ShrinkToFit"].includes(fit) && dy > height + 1) {
              fail(`${what}: page ${n} height ${dy} exceeds ${height}`);
            }
          }
        }
      }
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }
}

async function testFixedGaps(): Promise<void> {
  const pdf = makePdf(Array.from({ length: 9 }, (): [number, number] => [612, 792]));
  const { proc, client } = await open("gaps", pdf, ["FixedPageUI [", "PageSpacing = 12 4", "]"]);
  try {
    for (const count of [4, 8]) {
      await invoke(client, `CmdSetColumns ${count}`, "CmdZoomFitWidth");
      const { raw } = await client.layout();
      const width = Number(/item name=canvas visible=1 rect=-?\d+,-?\d+,(\d+),/.exec(raw)?.[1]);
      const last = (await pages(client)).find((p) => p.n === count);
      if (!width || !last || last.x + last.dx > width) {
        fail(`Fit Width clipped column ${count}: ${JSON.stringify(last)}, viewport ${width}`);
      }
      const s = await invoke(client, "CmdToggleAutomaticColumns");
      if (s.columns !== count) {
        fail(`Fit Width to automatic changed ${count} columns to ${s.columns}`);
      }
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }
}

async function testFitContent(): Promise<void> {
  const uniform = Array.from({ length: 60 }, (): [number, number] => [200, 300]);
  const { proc, client } = await open("content", makePdf(uniform));
  try {
    const s = await invoke(client, "CmdFacingView", "CmdToggleAutomaticColumns", "CmdZoomFitContent");
    if (s.contentBoxes > 10) {
      fail(`Fit Content measured the content of ${s.contentBoxes} of 60 pages`);
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }
}

async function testCentered(): Promise<void> {
  const { proc, client } = await open(
    "mixed",
    makePdf([
      [200, 300],
      [600, 300],
      [200, 300],
    ]),
  );
  try {
    const s = await invoke(client, "CmdToggleContinuousView", "CmdToggleAutomaticColumns", "CmdZoom100");
    const ps = await pages(client);
    if (s.columns !== 1 || ps.length !== 3) {
      fail(`mixed widths: ${JSON.stringify(s)} ${JSON.stringify(ps)}`);
    }
    const mids = ps.map((p) => p.x + p.dx / 2);
    if (Math.abs(mids[0]! - mids[1]!) > 1 || Math.abs(mids[2]! - mids[1]!) > 1) {
      fail(`one automatic column isn't centered: ${JSON.stringify(ps)}`);
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }
}

async function testMixedRows(): Promise<void> {
  // The first three displayed widths are 90, 120 and 90 points, despite
  // intrinsic rotation, an offset crop box and a non-default PDF user unit.
  const pdf = makePdf([
    [480, 90, "/Rotate 90"],
    [700, 600, "/CropBox [40 60 160 540]"],
    [45, 240, "/UserUnit 2"],
    [700, 300],
    [120, 300],
    [90, 300],
  ]);
  const { proc, client } = await open("mixed-rows", pdf, ["ContinuousScrollFollowsRotation = true"]);
  try {
    async function expectRow(want: string, ...commands: string[]) {
      const s = await invoke(client, ...commands);
      if (s.shown.join(",") !== want) {
        fail(`${commands}: expected ${want}, got ${JSON.stringify(s)}`);
      }
    }
    await expectRow("1,2,3", "CmdToggleAutomaticColumns");
    await expectRow("4", "CmdGoToNextPage");
    await expectRow("5,6", "CmdGoToNextPage");
    await expectRow("4", "CmdGoToPrevPage");
    await expectRow("1,2,3", "CmdGoToPrevPage");
    // At the same zoom a quarter turn changes the width of every page.
    await expectRow("1", "CmdRotateRight");
    await expectRow("1,2,3", "CmdRotateLeft");
    await expectRow("2,3", "CmdToggleFacingStepOne", "CmdGoToNextPage");
    await expectRow("5,6", "CmdGoToLastPage");
    await invoke(client, "CmdGoToFirstPage", "CmdToggleFacingStepOne", "CmdToggleContinuousView");
    const ps = await pages(client);
    const [a, b, c, d, e, f] = ps;
    if (
      !a ||
      !b ||
      !c ||
      !d ||
      !e ||
      !f ||
      a.dx !== c.dx ||
      a.dy !== b.dy ||
      a.dy !== c.dy ||
      a.y !== b.y ||
      b.y !== c.y ||
      c.y >= d.y ||
      d.y >= e.y ||
      e.y !== f.y ||
      a.x + a.dx > b.x ||
      b.x + b.dx > c.x ||
      Math.abs(a.x + c.x + c.dx - 2 * d.x - d.dx) > 2 ||
      Math.abs(e.x + f.x + f.dx - 2 * d.x - d.dx) > 2
    ) {
      fail(`mixed continuous rows: ${JSON.stringify(ps)}`);
    }
    await invoke(client, "CmdToggleMangaMode");
    const rtl = await pages(client);
    if (rtl[0]!.x <= rtl[1]!.x || rtl[1]!.x <= rtl[2]!.x || rtl[4]!.x <= rtl[5]!.x) {
      fail(`mixed RTL: ${JSON.stringify(rtl)}`);
    }
    await invoke(client, "CmdToggleMangaMode", "CmdRotateRight");
    const rotated = await pages(client);
    if (
      rotated[0]!.x !== rotated[2]!.x ||
      rotated[2]!.x === rotated[3]!.x ||
      rotated[3]!.x === rotated[4]!.x ||
      rotated[4]!.x !== rotated[5]!.x ||
      rotated[0]!.y + rotated[0]!.dy > rotated[1]!.y
    ) {
      fail(`mixed rotated rows: ${JSON.stringify(rotated)}`);
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }
}

async function testRotated(): Promise<void> {
  const tall = Array.from({ length: 12 }, (): [number, number] => [200, 700]);
  const { proc, client } = await open("rotated", makePdf(tall), ["ContinuousScrollFollowsRotation = true"]);
  try {
    // rotated, a page is 700 wide and 200 high at 72 dpi: several fit one above
    // the other but not side by side
    const s = await invoke(
      client,
      "CmdToggleContinuousView",
      "CmdZoom50",
      "CmdRotateRight",
      "CmdToggleAutomaticColumns",
    );
    const ps = await pages(client);
    const row = ps.filter((p) => p.x === ps[0]!.x);
    const dy = Math.max(...row.map((p) => p.y + p.dy)) - Math.min(...row.map((p) => p.y));
    if (s.columns < 3 || row.length !== s.columns || dy > 800) {
      fail(`rotated: ${JSON.stringify(s)} row of ${row.length}, ${dy} high`);
    }
    await invoke(client, "CmdSetColumns 4", "CmdZoomFitPage");
    const stack = (await pages(client)).slice(0, 4);
    const height = Math.max(...stack.map((p) => p.y + p.dy)) - Math.min(...stack.map((p) => p.y));
    if (height < 600 || height > 800 || stack.some((p) => p.dx > 1000)) {
      fail(`rotated Fit Page should fit the full stack: ${JSON.stringify(stack)}`);
    }
    await invoke(client, "CmdZoomFitHeight");
    const fitted = (await pages(client)).slice(0, 4);
    if (fitted.some((p) => p.dy < 150 || p.dy > 200)) {
      fail(`rotated Fit Height should divide the height among the pages: ${JSON.stringify(fitted)}`);
    }
  } finally {
    await client.quit().catch(() => {});
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await testFixedFits(true);
  await testFixedFits(false);
  await testToolbar();
  await testAnchor();
  await testFitWidth();
  await testFixedGaps();
  await testFitContent();
  await testCentered();
  await testMixedRows();
  await testRotated();
}

if (import.meta.main) {
  await runStandalone(testit);
}
