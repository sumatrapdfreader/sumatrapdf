// NG Home scales text and row pitch together. A long first filename must
// leave room for the directory, size and actions in list view.
import { copyFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, waitForHome } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { ROOT, USE_NG, cmdId, pollUntil, runStandalone, tmpPath, waitForDpiFrame, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, ngType, sendCommandSync } from "./win-automation.ts";

const count = 18;

function makeHistory(size: number): string {
  const name = `home-font-${size}`;
  const folder = tmpPath(name);
  const paths = Array.from({ length: count }, (_, i) =>
    join(folder, i ? `doc-${i}.pdf` : "long-name-".repeat(8) + "0.pdf"),
  );
  const states = paths.map((p, i) => `\t[\n\t\tFilePath = ${p}\n\t\tOpenCount = ${count - i}\n\t]`);
  const dir = writeAppdata(
    name,
    `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
RememberOpenedFiles = true
ShowTips = false
UIFontSize = ${size}
HomePageViewMode = thumbnails
FileStates [
${states.join("\n")}
]`,
  );
  for (const p of paths) copyFileSync(join(ROOT, "ext", "a-zlib", "zlib.3.pdf"), p);
  return dir;
}

function bottom(r: number[]): number {
  return r[1]! + r[3]!;
}

async function checkSize(size: number) {
  const { proc, client, frame } = await launchControlled([
    "-appdata",
    makeHistory(size),
    "-window-pos",
    "900x700@20x20",
  ]);
  try {
    const grid = await waitForHome(
      client,
      (h) => h.entries === count && h.lastCaption[3]! > 0 && h.thumbsArea[3]! > 0,
      "missing grid",
    );
    if (grid.search[0]! + grid.search[2]! > grid.open[0]!) throw new Error(`header overlaps: ${grid.raw}`);
    sendCommandSync(frame, cmdId("CmdGoToLastPage"));
    await waitForHome(
      client,
      (h) =>
        h.entries === count &&
        bottom(h.lastCaption) <= bottom(h.thumbsArea) + 1 &&
        bottom(h.lastCaption) > h.thumbsArea[1]!,
      "End clipped the final caption",
    );
    sendCommandSync(frame, cmdId("CmdGoToFirstPage"));
    await client.homeSelection("list");
    const rows = await pollUntil(
      async () => {
        const [code, text] = await client.request(ControlCommand.TestHomeListRows, []);
        return code === 0 ? String(text) : "";
      },
      (s) => s.startsWith("OK"),
      { error: "home list never finished layout" },
    );
    const sizes = [...rows.matchAll(/sizeRect=(-?\d+),(-?\d+),(\d+),(\d+)/g)].map((m) => m.slice(1).map(Number));
    const path = /pathRect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(rows);
    if (!path || sizes.length !== count) throw new Error(rows);
    const [sizeX, sizeY, sizeW, meta] = sizes[0]!;
    const [, pathX, , pathW] = path.map(Number);
    if (pathW! < 2 || pathX! + pathW! > sizeX! || sizeX! + sizeW! + 40 > grid.views[0]! + grid.views[2]!) {
      throw new Error(`No room for directory or actions at ${size}: ${rows.slice(0, 350)}`);
    }
    const pitch = sizes[1]![1]! - sizeY!;
    if (pitch < meta!) throw new Error(`Metadata clipped at ${size}`);
    if (size === 24 && !IS_MAC) {
      // The explicit size stays fixed as the window moves between DPIs.
      for (const dpi of [120, 144, 72]) {
        sendCommandSync(frame, cmdId("CmdDebugToggleDpiOverride"));
        await waitForDpiFrame(client, dpi, (fields) => fields.home === size);
        await waitForHome(client, (h) => h.search[3] === grid.search[3], "explicit search height changed with DPI");
      }
    }
    sendCommandSync(frame, cmdId("CmdFindFirst"));
    await waitForHome(client, (h) => h.searchFocus, "search did not focus");
    await ngType(client, "long");
    await waitForHome(client, (h) => h.entries === 1 && h.path.includes("long-name-"), "search did not filter");
    return { search: grid.search[3]!, caption: grid.lastCaption[3]!, pitch, meta: meta! };
  } finally {
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!USE_NG) return;
  const normal = await checkSize(0);
  const small = await checkSize(9);
  const large = await checkSize(24);
  const capped = await checkSize(60);
  if (
    small.pitch !== normal.pitch ||
    small.caption !== normal.caption ||
    small.meta >= normal.meta ||
    large.pitch <= normal.pitch ||
    large.caption <= normal.caption ||
    large.meta <= normal.meta ||
    large.search <= small.search ||
    capped.search !== 98
  ) {
    throw new Error(JSON.stringify({ normal, small, large, capped }));
  }
}
if (import.meta.main) await runStandalone(testit);
