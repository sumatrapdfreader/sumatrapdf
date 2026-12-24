// Issue #4184: changing the column layout keeps the page being read, and the
// columns survive tab switches, reloads, duplicates, presentations and a
// cancelled Configure View preview.
//
// Run: bun tests/issue-4184-layout.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { assemblePdf, cmdId, makePng, makeZip, runStandalone, tmpPath } from "./util.ts";
import { clickAt, killAndWait, launchControlled, sendCommand, waitToolWindow } from "./win-automation.ts";
import {
  ensureModifierKeysUp,
  getClientRect,
  isWindowVisible,
  moveWindow,
  postMessage,
  sendCopyDataW,
  sleep,
  VK_ESCAPE,
  WM_CHAR,
  WM_KEYDOWN,
} from "./winapi.ts";

type State = { columns: number; automatic: boolean; shown: string };

const kCopyDataDdeW = 0x44646557;

function fail(msg: string): never {
  throw new Error(`issue-4184-layout: ${msg}`);
}

function makePdf(nPages: number, dx: number, dy: number): string {
  const kids = Array.from({ length: nPages }, (_, i) => `${3 + i} 0 R`);
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count ${nPages} /Kids [${kids.join(" ")}] >>`,
    ...kids.map(() => `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${dx} ${dy}] >>`),
  ]);
}

async function action(client: ControlClient, name: string): Promise<string> {
  const s = String((await client.request(ControlCommand.TestDisplayMode, [name]))[1] ?? "").trim();
  if (!s.startsWith("OK")) {
    fail(`${name}: ${s}`);
  }
  return s;
}

async function state(client: ControlClient): Promise<State> {
  await client.waitForRenderIdle().catch(() => {});
  const s = await action(client, "columns");
  const m = /columns=(\d+) automatic=(\d+) .*shown=(\S*)$/.exec(s);
  if (!m) {
    fail(`columns: ${s}`);
  }
  return { columns: +m[1]!, automatic: m[2] === "1", shown: m[3]! };
}

async function mode(client: ControlClient): Promise<string> {
  return /mode=(.+?) presentation=/.exec(await action(client, "get"))?.[1] ?? "";
}

async function invoke(client: ControlClient, ...cmds: string[]): Promise<State> {
  for (const cmd of cmds) {
    await client.request(ControlCommand.TestInvokeCommand, [cmd]);
    await client.waitForRenderIdle().catch(() => {});
  }
  return state(client);
}

async function expect(client: ControlClient, what: string, want: Partial<State>): Promise<void> {
  let got = await state(client);
  for (let i = 0; i < 40; i++) {
    if (Object.entries(want).every(([k, v]) => got[k as keyof State] === v)) {
      return;
    }
    await sleep(100);
    got = await state(client);
  }
  fail(`${what}: got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`);
}

type Opened = Awaited<ReturnType<typeof launchControlled>> & { paths: string[] };

async function withDocs(
  name: string,
  docs: (string | Buffer)[],
  fn: (o: Opened) => Promise<void>,
  extra: string[] = [],
): Promise<void> {
  const dir = tmpPath(`issue-4184-layout-${name}`);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const paths = docs.map((doc, i) => {
    const path = join(dir, typeof doc === "string" ? `${i}.pdf` : `${i}.cbz`);
    writeFileSync(path, doc, "latin1");
    return path;
  });
  const settings = [
    "UiLanguage = en",
    "ReuseInstance = false",
    "RestoreSession = false",
    "CheckForUpdates = false",
    "RememberOpenedFiles = false",
    "DefaultDisplayMode = facing",
    "DefaultZoom = fit page",
    ...extra,
    "",
  ];
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), settings.join("\n"));
  const res = await launchControlled(["-appdata", dir, ...paths]);
  try {
    await res.client.waitForRenderIdle();
    moveWindow(res.frame, 40, 40, 1000, 800);
    await sleep(300);
    await fn({ ...res, paths });
  } finally {
    await res.client.quit().catch(() => {});
    await killAndWait(res.proc);
  }
}

async function testComic(): Promise<void> {
  const png = makePng(100, 150, [40, 0, 50]);
  const doc = makeZip(Array.from({ length: 12 }, (_, i) => ({ name: `${10 + i}.png`, data: png })));
  await withDocs("comic", [doc], async ({ client }) => {
    await expect(client, "comic", { columns: 2, shown: "1,2" });
    await invoke(client, "CmdSetColumns 4");
    await expect(client, "comic, 2 to 4 columns", { columns: 4, shown: "1,2,3,4" });
    await invoke(client, "CmdSetColumns 2");
    await expect(client, "comic, 4 to 2 columns", { columns: 2, shown: "1,2" });
  });
}

async function testEnd(): Promise<void> {
  await withDocs("end", [makePdf(5, 200, 300)], async ({ client }) => {
    await invoke(client, "CmdToggleFacingStepOne", "CmdGoToNextPage", "CmdGoToNextPage");
    await expect(client, "stepping one page", { shown: "3,4" });
    await invoke(client, "CmdGoToLastPage");
    await expect(client, "End from an overlapping row", { shown: "4,5" });
  });
}

// at some of these widths a column fits only without the vertical scrollbar
async function testScrollbar(): Promise<void> {
  const doc = makePdf(12, 200, 2000);
  await withDocs(
    "scrollbar",
    [doc],
    async ({ client, frame }) => {
      await invoke(client, "CmdZoom100", "CmdToggleAutomaticColumns");
      for (let dx = 800; dx < 1160; dx += 8) {
        moveWindow(frame, 40, 40, dx, 800);
        await sleep(60);
        let prev = (await invoke(client, "CmdGoToFirstPage")).shown.split(",").map(Number);
        while (prev.at(-1)! < 12) {
          const s = await invoke(client, "CmdGoToNextPage");
          const row = s.shown.split(",").map(Number);
          if (row[0] !== prev.at(-1)! + 1) {
            fail(`Next Page at width ${dx} went from ${prev} to ${row}`);
          }
          prev = row;
        }
      }
    },
    ["Scrollbars = windows"],
  );
}

async function testKeepsPage(): Promise<void> {
  await withDocs("page", [makePdf(20, 200, 300)], async ({ client }) => {
    async function at456() {
      await invoke(client, "CmdSetColumns 3", "CmdGoToFirstPage", "CmdGoToNextPage");
      await expect(client, "3 columns", { columns: 3, shown: "4,5,6" });
    }
    await at456();
    await invoke(client, "CmdSinglePageView");
    await expect(client, "3 columns to single page", { shown: "4" });
    await at456();
    await invoke(client, "CmdZoomFitPageAndSinglePage");
    await expect(client, "3 columns to the Fit Page button", { shown: "4" });

    await invoke(client, "CmdBookView", "CmdGoToFirstPage", "CmdGoToNextPage", "CmdGoToNextPage");
    await expect(client, "book view", { shown: "4,5" });
    await invoke(client, "CmdSetColumns 3");
    await expect(client, "book view to 3 columns", { shown: "4,5,6" });

    await invoke(client, "CmdZoom100", "CmdToggleAutomaticColumns", "CmdGoToFirstPage");
    const s = await invoke(client, "CmdGoToNextPage");
    const first = +s.shown.split(",")[0]!;
    const start = first - ((first - 1) % 3);
    await invoke(client, "CmdSetColumns 3");
    await expect(client, `automatic at ${s.shown} to 3 columns`, { shown: `${start},${start + 1},${start + 2}` });
  });
}

async function testKeyB(): Promise<void> {
  await withDocs("key-b", [makePdf(20, 200, 300)], async ({ client, frame }) => {
    const pressB = async () => {
      await ensureModifierKeysUp();
      postMessage(frame, WM_CHAR, "b".charCodeAt(0), 1);
      await sleep(200);
    };
    await pressB();
    if ((await mode(client)) !== "book view") {
      fail(`B in facing view: ${await mode(client)}`);
    }
    await invoke(client, "CmdSetColumns 4");
    await pressB();
    await expect(client, "B with 4 columns", { columns: 4 });
    await invoke(client, "CmdToggleAutomaticColumns");
    await pressB();
    await expect(client, "B with automatic columns", { automatic: true });
  });
}

async function testPresentation(): Promise<void> {
  await withDocs("presentation", [makePdf(20, 200, 300)], async ({ client }) => {
    await invoke(client, "CmdSetColumns 4");
    for (const automatic of [false, true]) {
      if (automatic) {
        await invoke(client, "CmdToggleAutomaticColumns");
      }
      await action(client, "presentation");
      await expect(client, "presentation", { columns: 1 });
      await invoke(client, "CmdToggleContinuousView");
      await action(client, "presentation");
      await expect(client, "after presentation", automatic ? { automatic } : { automatic, columns: 4 });
    }
  });
}

async function testDuplicate(): Promise<void> {
  await withDocs(
    "duplicate",
    [makePdf(20, 200, 300)],
    async ({ client }) => {
      await invoke(client, "CmdSetColumns 4", "CmdDuplicateInNewTab");
      await expect(client, "duplicated tab", { columns: 4, shown: "1,2,3,4" });
    },
    ["RememberStatePerDocument = false"],
  );
}

async function testSetView(): Promise<void> {
  await withDocs("dde", [makePdf(20, 200, 300)], async ({ client, frame, paths }) => {
    await invoke(client, "CmdSetColumns 4");
    if (!sendCopyDataW(frame, kCopyDataDdeW, `[SetView("${paths[0]}", "facing", -1)]`)) {
      fail("SetView wasn't delivered");
    }
    await expect(client, "SetView facing", { columns: 2, shown: "1,2" });
  });
}

async function testPreview(): Promise<void> {
  await withDocs("preview", [makePdf(20, 200, 300), makePdf(3, 200, 300)], async ({ client, frame, proc, paths }) => {
    async function preview(columns: number): Promise<number> {
      sendCommand(frame, cmdId("CmdConfigureView"));
      const w = await waitToolWindow(client, proc.pid!, "configureview", { title: "Configure View" });
      if (!w) {
        fail("Configure View did not open");
      }
      await sleep(150);
      const scale = getClientRect(w).right / 476;
      await clickAt(w, Math.round((41 + (columns - 1) * 56) * scale), Math.round(67 * scale), 100);
      await expect(client, "preview", { columns });
      return w;
    }
    const gone = async (w: number, what: string) => {
      for (let i = 0; i < 50; i++) {
        if (!isWindowVisible(w)) {
          return;
        }
        await sleep(100);
      }
      fail(`Configure View is still open after ${what}`);
    };
    const { count } = await client.selectTab();
    const tab = count - 2;
    await client.selectTab(tab);
    await expect(client, "first tab", { columns: 2 });

    let w = await preview(5);
    await client.selectTab(tab + 1);
    await gone(w, "a tab switch");
    await client.selectTab(tab);
    await expect(client, "preview left by switching tabs", { columns: 2, shown: "1,2" });

    w = await preview(5);
    writeFileSync(paths[0]!, makePdf(21, 200, 300), "latin1");
    await gone(w, "a reload");
    await expect(client, "preview left by a reload", { columns: 2, shown: "1,2" });

    // a cancelled preview doesn't forget what the Fit Page button replaced
    await invoke(client, "CmdSetColumns 4", "CmdZoomFitPageAndSinglePage");
    w = await preview(3);
    postMessage(w, WM_KEYDOWN, VK_ESCAPE, 0);
    await gone(w, "Esc");
    await expect(client, "cancelled preview", { columns: 1 });
    await invoke(client, "CmdZoomFitPageAndSinglePage");
    await expect(client, "Fit Page unchecked", { columns: 4 });

    // changing layout manually clears the Fit Page button's saved layout
    await invoke(client, "CmdZoomFitPageAndSinglePage", "CmdSetColumns 3");
    await invoke(client, "CmdZoomFitPageAndSinglePage", "CmdZoomFitPageAndSinglePage");
    await expect(client, "Fit Page restores latest layout", { columns: 3 });
  });
}

const tests: [string, () => Promise<void>][] = [
  ["comic", testComic],
  ["end", testEnd],
  ["scrollbar", testScrollbar],
  ["page", testKeepsPage],
  ["keyb", testKeyB],
  ["presentation", testPresentation],
  ["duplicate", testDuplicate],
  ["setview", testSetView],
];

export async function testit(): Promise<void> {
  const all = IS_MAC ? tests : [...tests, ["preview", testPreview] as (typeof tests)[number]];
  const errors: string[] = [];
  for (const [name, fn] of all) {
    try {
      await fn();
    } catch (e) {
      errors.push(`${name}: ${(e as Error).message}`);
    }
  }
  if (errors.length > 0) {
    throw new Error(errors.join("\n"));
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
