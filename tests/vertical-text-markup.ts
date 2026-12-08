// A highlight on vertical text (one glyph under another, as in vertical CJK)
// is one quad running down the column, so its rounded ends are at the top
// and bottom. It was a quad per glyph, with rounded sides on each: a string
// of beads. Lines of horizontal text keep a quad per line. Copy and paste of
// a redaction mark (the markup that can be copied) keeps a column's quad as
// it is: through its bounding box it became a wide quad again.
//
// Run: bun tests/vertical-text-markup.ts [--no-build]

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { assemblePdf, cmdId, EXE, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { packCoords, sendMessage, sleep, WM_COMMAND } from "./winapi.ts";
import { clickAt, findCanvas, killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const name = "vertical-text-markup";

function cli(args: string[]): string {
  const p = Bun.spawnSync([EXE, "cli", ...args], { stdout: "pipe", stderr: "pipe" });
  if (p.exitCode !== 0) {
    throw new Error(`${name}: cli ${args.join(" ")}: exit ${p.exitCode}\n${p.stdout}\n${p.stderr}`);
  }
  return p.stdout.toString();
}

// "V E R T" one letter under another, and two lines of horizontal text;
// redact: with a redaction mark down the column
function writeFixture(path: string, redact = false): void {
  let content = "";
  ["V", "E", "R", "T"].forEach((g, i) => {
    content += `BT /F1 20 Tf 100 ${700 - i * 20} Td (${g}) Tj ET\n`;
  });
  content += "BT /F1 20 Tf 200 700 Td (wide line one) Tj 0 -24 Td (wide line two) Tj ET";
  const objs = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R" +
      (redact ? " /Annots [6 0 R]" : "") +
      " >>",
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
  ];
  if (redact) {
    // the quad cli annotate writes for the column: ul ur ll lr, baseline down
    objs.push(
      "<< /Type /Annot /Subtype /Redact /P 3 0 R /Rect [100 634 115 722] " +
        "/QuadPoints [115 722 115 634 100 722 100 634] >>",
    );
  }
  writeFileSync(path, assemblePdf(objs, { header: "%PDF-1.7\n" }), "latin1");
}

type Pt = { x: number; y: number };
type Quad = { ul: Pt; ur: Pt; ll: Pt; lr: Pt };

// QuadPoints of each annotation, in PDF order (ul ur ll lr, y up)
function quadsOf(pdf: string): Quad[][] {
  const plain = tmpPath(`${name}-plain.pdf`);
  cli(["decompress", pdf, "-o", plain]);
  const text = readFileSync(plain, "latin1");
  const res: Quad[][] = [];
  for (const m of text.matchAll(/\/QuadPoints\s*\[([^\]]*)\]/g)) {
    const n = m[1]!.trim().split(/\s+/).map(Number);
    const quads: Quad[] = [];
    for (let i = 0; i + 8 <= n.length; i += 8) {
      const p = (k: number) => ({ x: n[i + k]!, y: n[i + k + 1]! });
      quads.push({ ul: p(0), ur: p(2), ll: p(4), lr: p(6) });
    }
    res.push(quads);
  }
  return res;
}

function expect(what: string, ok: boolean, data: unknown): void {
  if (!ok) {
    throw new Error(`${name}: ${what}\n${JSON.stringify(data)}`);
  }
}

function expectColumn(what: string, column: Quad[]): Quad {
  expect(`${what} is one quad`, column.length === 1, column);
  const q = column[0]!;
  // its baseline runs down the page, its top is to the right
  const down = q.ll.y - q.lr.y;
  expect(`${what}'s baseline runs down all four letters`, down > 70 && Math.abs(q.ll.x - q.lr.x) < 0.5, q);
  expect(`${what}'s top is to its right`, q.ul.x - q.ll.x > 5 && Math.abs(q.ul.y - q.ll.y) < 0.5, q);
  return q;
}

type Annot = { selected: boolean; count: number; screen?: { x: number; y: number; dx: number; dy: number } };

async function annotState(client: ControlClient): Promise<Annot> {
  const res = await client.request(ControlCommand.TestMarkupAnnots, []);
  const raw = String(res[1] ?? "");
  const m = /type=Redact [^\n]* screen=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/.exec(raw);
  return {
    selected: /state selected=1/.test(raw),
    count: +(/annotations=(\d+)/.exec(raw)?.[1] ?? -1),
    screen: m ? { x: +m[1]!, y: +m[2]!, dx: +m[3]!, dy: +m[4]! } : undefined,
  };
}

// Edit PDF mode: select the column's redaction mark, copy it, paste it to
// the right and save
async function copyPasteColumn(): Promise<string> {
  const dir = tmpPath(`${name}-app`);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(join(dir, "appdata"), { recursive: true });
  const pdf = join(dir, "column.pdf");
  writeFixture(pdf, true);
  writeFileSync(
    join(dir, "appdata", "SumatraPDF-settings.txt"),
    "UiLanguage = en\nRestoreSession = false\nShowStartPage = false\nCheckForUpdates = false\n",
  );
  const args = ["-appdata", join(dir, "appdata"), "-view", "single page", "-zoom", "fit page", pdf];
  const { proc, client, frame } = await launchControlled(args);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    const canvas = findCanvas(frame);
    sendCommandSync(frame, cmdId("CmdToggleEditPDF"));
    let st = await annotState(client);
    const deadline = Date.now() + 5_000;
    while (!st.selected) {
      if (st.screen) {
        const { x, y, dx, dy } = st.screen;
        await clickAt(canvas, x + Math.floor(dx / 2), y + Math.floor(dy / 2), 0);
      }
      await sleep(50);
      st = await annotState(client);
      if (Date.now() > deadline) {
        throw new Error(`${name}: could not select the column's redaction mark\n${JSON.stringify(st)}`);
      }
    }
    const at = st.screen!;
    sendCommandSync(frame, cmdId("CmdCopySelection"));
    sendMessage(frame, WM_COMMAND, cmdId("CmdPasteClipboardImage"), packCoords(at.x + 3 * at.dx, at.y));
    while ((st = await annotState(client)).count !== 2) {
      if (Date.now() > deadline + 5_000) {
        throw new Error(`${name}: paste did not add a redaction mark\n${JSON.stringify(st)}`);
      }
      await sleep(50);
    }
    sendCommandSync(frame, cmdId("CmdSaveAnnotations"));
    const saveDeadline = Date.now() + 5_000;
    while (quadsOf(pdf).length !== 2) {
      if (Date.now() > saveDeadline) {
        throw new Error(`${name}: the pasted redaction mark was not saved`);
      }
      await sleep(100);
    }
    return pdf;
  } finally {
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const src = tmpPath(`${name}.pdf`);
  writeFixture(src);
  const marked = tmpPath(`${name}-marked.pdf`);
  const both = tmpPath(`${name}-both.pdf`);
  cli(["annotate", src, "highlight", "--text", "V E R T", "-o", marked]);
  cli(["annotate", marked, "highlight", "--text", "wide line one wide line two", "-o", both]);
  const annots = quadsOf(both);
  expect("two highlights", annots.length === 2, annots);

  const [column, lines] = annots as [Quad[], Quad[]];
  const q = expectColumn("the column", column);

  expect("a quad per line of horizontal text", lines.length === 2, lines);
  for (const l of lines) {
    const flat = Math.abs(l.ll.y - l.lr.y) < 0.5 && l.lr.x - l.ll.x > 50 && l.ul.y > l.ll.y;
    expect("a horizontal line's quad runs left to right, top up", flat, l);
  }

  if (USE_NG) {
    return;
  }
  const pasted = quadsOf(await copyPasteColumn());
  const copies = pasted.map((c) => expectColumn("a pasted column", c));
  const moved = copies.find((c) => Math.abs(c.ll.x - q.ll.x) > 10);
  expect(
    "the copy is next to the column",
    moved !== undefined && Math.abs(moved.ll.y - moved.lr.y - (q.ll.y - q.lr.y)) < 0.5,
    copies,
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
