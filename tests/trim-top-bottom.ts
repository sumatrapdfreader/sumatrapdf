// View > Trim > Trim Top and Bottom / Trim Headers and Footers, and the gap
// chevron between two trimmed pages.
//
// A generated 8-page text PDF: a running header, 14 body lines and a page
// number on every page. Checks (via the TestTrim control command):
//   - off: every page's layout box is the whole page
//   - Trim Top and Bottom: zoom is unchanged, middle pages get shorter, the
//     first page keeps its top and the last page its bottom
//   - Trim Headers and Footers trims more than that
//   - Trim Empty Margins and Trim Top and Bottom exclude each other
//   - clicking a gap chevron gives that gap's two facing edges back, a second
//     click trims it again
//   - reopening the document with the setting remembered (-for-testing never
//     saves settings, so the test writes the file) gives the same layout, and
//     the second open loads the scan from the disk cache (own -appdata)
// Run: bun tests/trim-top-bottom.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { assemblePdf, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { canvasBox, clickAt, findCanvas, killAndWait, launchControlled } from "./win-automation.ts";

const kTag = "trim-top-bottom";
export const kPages = 8;
const kHardTimeoutMs = 120000 * SLOW_BUILD_FACTOR;

// letter pages: header at the top, 14 body lines, page number at the bottom
export function buildTrimPdf(): Buffer {
  const objs: string[] = [];
  objs.push("<< /Type /Catalog /Pages 2 0 R >>");
  const kids = Array.from({ length: kPages }, (_, i) => `${5 + i * 2} 0 R`).join(" ");
  objs.push(`<< /Type /Pages /Count ${kPages} /Kids [${kids}] >>`);
  objs.push("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"); // 3
  objs.push("<< >>"); // 4, unused
  const words = ["alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf", "hotel", "india", "juliet"];
  for (let p = 1; p <= kPages; p++) {
    let s = "BT /F1 9 Tf 72 760 Td (Smart Margins Running Header) Tj ET\n";
    for (let l = 0; l < 14; l++) {
      const t = `${words[(p + l) % 10]} ${words[(p * 3 + l * 7) % 10]} line ${l} of page ${p} ${words[(l * l + p) % 10]} text`;
      s += `BT /F1 11 Tf 72 ${700 - l * 20} Td (${t}) Tj ET\n`;
    }
    s += `BT /F1 9 Tf 300 30 Td (Page ${p}) Tj ET\n`;
    objs.push(
      `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> /Contents ${6 + (p - 1) * 2} 0 R >>`,
    );
    objs.push(`<< /Length ${s.length} >>\nstream\n${s}endstream`);
  }
  return Buffer.from(assemblePdf(objs), "latin1");
}

export type Box = {
  page: number;
  media: number[];
  layout: number[];
  zbox: number[];
  zoom: number;
  trimmed: number;
  header: number;
  footer: number;
};

export function parseBoxes(raw: string): Box[] {
  const out: Box[] = [];
  const nums = (s: string) => s.split(",").map(Number);
  for (const line of raw.split("\n")) {
    const m = /^page=(\d+) media=(\S+) layout=(\S+) zbox=(\S+) zoom=(\S+) trimmed=(\d+) header=(\d) footer=(\d)/.exec(
      line,
    );
    if (m) {
      out.push({
        page: +m[1]!,
        media: nums(m[2]!),
        layout: nums(m[3]!),
        zbox: nums(m[4]!),
        zoom: +m[5]!,
        trimmed: +m[6]!,
        header: +m[7]!,
        footer: +m[8]!,
      });
    }
  }
  return out;
}

type Gap = {
  above: number;
  below: number;
  bx: number;
  by: number;
  bdx: number;
  bdy: number;
  open: number;
  trimmed: number;
};

function parseGaps(raw: string): Gap[] {
  const out: Gap[] = [];
  for (const line of raw.split("\n")) {
    const m = /^above=(\d+) below=(\d+) badge=(-?\d+),(-?\d+),(\d+),(\d+) open=(\d) trimmed=(\d)/.exec(line);
    if (m) {
      out.push({
        above: +m[1]!,
        below: +m[2]!,
        bx: +m[3]!,
        by: +m[4]!,
        bdx: +m[5]!,
        bdy: +m[6]!,
        open: +m[7]!,
        trimmed: +m[8]!,
      });
    }
  }
  return out;
}

function check(cond: boolean, msg: string): void {
  if (!cond) {
    throw new Error(`${kTag}: ${msg}`);
  }
}

// Launches the app on the PDF, runs fn, then makes sure only that process is gone.
// A hard timeout kills it too, so a hang cannot outlive the test.
async function withApp<T>(
  appdata: string,
  pdf: string,
  fn: (a: Awaited<ReturnType<typeof launchControlled>>) => Promise<T>,
): Promise<T> {
  const app = await launchControlled(["-appdata", appdata, "-view", "continuous", "-zoom", "70", pdf]);
  const dog = setTimeout(() => {
    console.error(`${kTag}: hard timeout`);
    app.proc.kill();
    process.exit(1);
  }, kHardTimeoutMs);
  try {
    await app.client.waitForRenderIdle();
    await app.client.setNotificationsEnabled(false);
    return await fn(app);
  } finally {
    clearTimeout(dog);
    app.client.close();
    await killAndWait(app.proc);
  }
}

function helpers(client: Awaited<ReturnType<typeof launchControlled>>["client"]) {
  const req = async (op: string) => String((await client.request(ControlCommand.TestTrim, [op]))[1] ?? "");
  const boxes = async () => parseBoxes(await req("boxes"));
  const invoke = async (c: string) => {
    await client.request(ControlCommand.TestInvokeCommand, [c]);
    await client.waitForRenderIdle();
  };
  const waitScan = async (headers: boolean, what = "") => {
    const deadline = Date.now() + 15000 * SLOW_BUILD_FACTOR;
    let s = "";
    while (Date.now() < deadline) {
      s = await req("scan");
      if (s.includes("state=done") && (!headers || s.includes("headers=1"))) {
        await client.waitForRenderIdle();
        return s;
      }
      await Bun.sleep(100);
    }
    throw new Error(`${kTag}: scan never finished (${what}): ${s}`);
  };
  return { req, boxes, invoke, waitScan };
}

export async function testit(): Promise<void> {
  const dir = tmpPath(kTag);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "doc.pdf");
  writeFileSync(pdf, buildTrimPdf());
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });

  let layoutBefore: number[] = [];
  await withApp(appdata, pdf, async ({ client, frame }) => {
    const { req, boxes, invoke, waitScan } = helpers(client);
    const b0 = await boxes();
    check(b0.length === kPages, `${b0.length} pages, want ${kPages}`);
    check(
      b0.every((b) => b.layout[3] === 792 && b.trimmed === 0),
      "off: layout is not the whole page",
    );

    await invoke("CmdToggleTrimTopBottom");
    const s1 = await waitScan(false, "top/bottom");
    check(s1.includes("cache=0"), `first scan should not be a cache hit: ${s1}`);
    const b1 = await boxes();
    check(
      b1.every((b, i) => b.zoom === b0[i]!.zoom),
      "Trim Top and Bottom changed the zoom",
    );
    check(
      b1.every((b) => b.zbox[3] === 792),
      "zoom box is not the whole page",
    );
    check(
      b1.slice(1, -1).every((b) => b.layout[3] < 792 - 30),
      "middle pages not shorter",
    );
    check(b1[0]!.layout[1] === 0, "first page lost its top");
    const last = b1[kPages - 1]!;
    check(last.layout[1] + last.layout[3] === 792, "last page lost its bottom");
    check(
      b1.slice(1, -1).every((b) => b.trimmed === 3),
      "middle pages not trimmed on both edges",
    );
    const h1 = b1[2]!.layout[3];

    await invoke("CmdToggleTrimHeadersFooters");
    await waitScan(true, "headers");
    const b2 = await boxes();
    check(
      b2.every((b, i) => b.zoom === b0[i]!.zoom),
      "Trim Headers and Footers changed the zoom",
    );
    check(b2[2]!.header === 1 && b2[2]!.footer === 1, "page 3: header and footer not detected");
    check(b2[2]!.layout[3] < h1, "Trim Headers and Footers does not trim more");

    // exclusive with Trim Empty Margins
    await invoke("CmdToggleTrimEmptyMargins");
    const b3 = await boxes();
    check(b3[2]!.layout[2] < 612 && b3[2]!.layout[3] < h1, "Trim Empty Margins does not crop all sides");
    await invoke("CmdToggleTrimTopBottom");
    const b4 = await boxes();
    check(
      b4[2]!.layout[2] === 612 && Math.abs(b4[2]!.layout[3] - h1) < 0.01,
      "Trim Top and Bottom did not replace Trim Empty Margins",
    );

    // gap chevron, on Trim Top and Bottom alone
    await invoke("CmdToggleTrimHeadersFooters"); // headers/footers off again
    await Bun.sleep(300);
    const canvas = findCanvas(frame);
    const box = await canvasBox(client, canvas);
    const gaps = parseGaps(await req("gaps"));
    const g = gaps.find((x) => x.above && x.below && x.trimmed === 1 && x.open === 0);
    check(!!g, "no trimmed gap with a chevron");
    const row = (b: Box[], p: number) => JSON.stringify(b.find((x) => x.page === p)!.layout);
    const before = await boxes();
    const click = async (gap: Gap) => {
      await clickAt(canvas, box.x + gap.bx + (gap.bdx >> 1), box.y + gap.by + (gap.bdy >> 1), 400);
      await client.waitForRenderIdle();
      await Bun.sleep(300);
    };
    const find = async () => parseGaps(await req("gaps")).find((x) => x.above === g!.above && x.below === g!.below);
    await click(g!);
    const after = await boxes();
    const g1 = await find();
    check(!!g1 && g1.open === 1, "gap did not open on a chevron click");
    check(
      row(after, g!.above) !== row(before, g!.above) && row(after, g!.below) !== row(before, g!.below),
      "chevron click did not restore both facing edges",
    );
    const other = g!.above + 2 <= kPages ? g!.above + 2 : g!.above - 2;
    check(row(after, other) === row(before, other), "chevron click changed a page not next to the gap");
    await click(g1!);
    const again = await boxes();
    const g2 = await find();
    check(
      row(again, g!.above) === row(before, g!.above) && row(again, g!.below) === row(before, g!.below),
      "second chevron click did not trim again",
    );
    check(!!g2 && g2.open === 0 && g2.trimmed === 1, "gap not trimmed after the second click");

    // leave Trim Top and Bottom + Trim Headers and Footers on and note the layout
    if ((await boxes())[2]!.header !== 1) {
      await invoke("CmdToggleTrimHeadersFooters");
    }
    await waitScan(true, "headers again");
    check((await boxes())[2]!.header === 1, "headers/footers not on before closing");
    layoutBefore = (await boxes()).map((b) => b.layout[3]!);
  });

  // -for-testing does not save settings: write what a closed session would
  // have remembered, as trim-empty-margins-restore does
  writeFileSync(
    join(appdata, "SumatraPDF-settings.txt"),
    [
      "UiLanguage = en",
      "CheckForUpdates = false",
      "RestoreSession = false",
      "RememberStatePerDocument = true",
      "FileStates [",
      "\t[",
      `\t\tFilePath = ${pdf}`,
      "\t\tTrimTopBottom = true",
      "\t\tTrimHeadersFooters = true",
      "\t\tPageNo = 1",
      "\t]",
      "]",
      "",
    ].join("\n"),
  );

  // reopen: the setting is remembered and the scan comes from the cache
  await withApp(appdata, pdf, async ({ client }) => {
    const { boxes, waitScan } = helpers(client);
    const s = await waitScan(true);
    check(s.includes("cache=1"), `second open should hit the scan cache: ${s}`);
    const lay = (await boxes()).map((b) => b.layout[3]);
    check(
      JSON.stringify(lay) === JSON.stringify(layoutBefore),
      `reopened layout differs from the one before: ${lay} vs ${layoutBefore}`,
    );
    check(lay[2]! < 792 - 30, "setting not remembered after reopening");
  });
  rmSync(dir, { recursive: true, force: true });
  console.log(`${kTag}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
