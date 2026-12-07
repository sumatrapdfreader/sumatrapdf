// Forward search to a line whose SyncTeX records span pages (a paragraph
// broken across pages, a running header) must pick the page the line is on,
// not just the first page with a record. Exercises the real parser and
// SourceToDoc on generated .synctex data, without a TeX installation.
//
// Ported from the gaoqiangks/sumatrapdf fork (c66aaa0524, 05882654d1,
// bf43651e1b).
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makeTopBottomPdf, runStandalone, tmpPath } from "./util.ts";

function textBox(y: number, left: number, middle: number, right: number): string {
  return [
    `(1,${right}:200,${y}:2000,80,20`,
    `x1,${left}:250,${y}`,
    `x1,${middle}:1200,${y}`,
    `x1,${right}:2200,${y}`,
    ")",
  ].join("\n");
}

function sheet(page: number, boxes: string[]): string {
  return [`{${page}`, "[1,1:0,5000:4000,5000,0", ...boxes, "]", `}${page}`].join("\n");
}

export async function testit(): Promise<void> {
  const dir = mkdtempSync(tmpPath("synctex-page-break-"));
  try {
    const pdf = join(dir, "doc.pdf");
    const src = join(dir, "doc.tex");
    writeFileSync(pdf, makeTopBottomPdf(2));
    const sheets = [
      sheet(1, [
        textBox(1000, 3, 3, 5),
        textBox(1500, 8, 8, 8),
        textBox(2000, 12, 12, 12),
        textBox(3000, 22, 22, 22),
        textBox(3800, 30, 30, 30),
        textBox(4200, 31, 31, 31),
      ]),
      sheet(2, [
        textBox(600, 5, 5, 5),
        textBox(1000, 7, 7, 7),
        textBox(1500, 8, 8, 8),
        textBox(2000, 9, 9, 9),
        textBox(2500, 12, 12, 12),
        textBox(2800, 20, 20, 20),
        textBox(3000, 22, 22, 22),
        textBox(3200, 24, 24, 24),
        textBox(3600, 29, 29, 29),
        textBox(3800, 30, 30, 30),
        textBox(4200, 31, 31, 31),
        textBox(4500, 32, 32, 32),
      ]),
    ];
    writeFileSync(
      join(dir, "doc.synctex"),
      [
        "SyncTeX Version:1",
        `Input:1:${src}`,
        "Output:pdf",
        "Magnification:1000",
        "Unit:8192",
        "X Offset:0",
        "Y Offset:0",
        "Content:",
        ...sheets,
        "Postamble:",
        "Count:76",
        "Post scriptum:",
        "",
      ].join("\n"),
    );

    // Line 5 only matches the edge of the page-1 box. Line 8 also matches a
    // running header, but lines 7 and 9 agree. Line 12 is genuinely ambiguous.
    await withControlledSumatra(
      EXE,
      async (client) => {
        for (const [line, expected] of [
          [5, 2],
          [8, 2],
          [12, 1],
          [3, 1],
          [22, 2], // Unmapped lines 21 and 23 separate the two page-2 neighbours.
          [21, 2], // The parser substitutes line 22, which also appears on page 1.
          [30, 1], // Line 31 is ambiguous: do not look past it to line 32.
        ]) {
          const [, result] = await client.request(ControlCommand.TestSynctex, [pdf, src, line]);
          if (!new RegExp(`ret=0 page=${expected} nrects=[1-9]`).test(String(result))) {
            throw new Error(`line ${line}: expected page ${expected}, got ${result}`);
          }
        }
      },
      ["-lang", "en", "-appdata", dir, pdf],
    );
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

if (import.meta.main) await runStandalone(testit);
