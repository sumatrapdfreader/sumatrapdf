// Copying a selection joins the wrapped lines of a paragraph with a space and
// keeps a line break where a paragraph or a heading ends (#5793; UserJot
// "Selecting multiline text without carriage returns"). A short line in
// ragged-right text is a wrap, not a paragraph end: the next line's first
// word didn't fit on it.
//
// Run: bun tests/copy-join-lines.ts [--no-build]

import { mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { assemblePdf, cmdId, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";
import { getClipboardText } from "./winapi.ts";

const kLeading = 12;

// lines of 10pt Helvetica at 72 pt from the left; "" adds a paragraph gap
function makePdf(lines: string[]): string {
  let y = 700;
  let ops = "BT /F1 10 Tf\n";
  for (const l of lines) {
    if (l === "") {
      y -= 14;
      continue;
    }
    ops += `1 0 0 1 72 ${y} Tm (${l}) Tj\n`;
    y -= kLeading;
  }
  ops += "ET\n";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>",
    `<< /Length ${ops.length} >>\nstream\n${ops}endstream`,
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
  ]);
}

// what our OCR and Tesseract put under a scan: invisible text in GlyphLessFont,
// each line sized by its ink, so a line without descenders is smaller, and each
// word stretched to its width
function makeOcrPdf(lines: string[]): string {
  let y = 700;
  let ops = "BT 3 Tr\n";
  for (const l of lines) {
    if (l === "") {
      y -= 15;
      continue;
    }
    const drop = /[gjpqy,;]/.test(l) ? 2.6 : 0;
    const size = 8.2 + drop;
    ops += `/F1 ${size} Tf\n`;
    let x = 72;
    for (const word of l.split(" ")) {
      const wide = [...word].reduce((n, c) => n + (/[ijlt.,1]/.test(c) ? 3 : /[mw]/.test(c) ? 8 : 5.5), 0);
      const tz = Math.round((wide / word.length / size) * 100);
      ops += `${tz} Tz 1 0 0 1 ${x.toFixed(2)} ${y - drop} Tm (${word}) Tj\n`;
      x += wide + 3;
    }
    y -= 15;
  }
  ops += "ET\n";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>",
    `<< /Length ${ops.length} >>\nstream\n${ops}endstream`,
    `<< /Type /Font /Subtype /TrueType /BaseFont /GlyphLessFont /FirstChar 32 /LastChar 126 /Widths [${"1000 ".repeat(95)}] /Encoding /WinAnsiEncoding >>`,
  ]);
}

function makeCjkPdf(lines: string[], font: string, encoding: string, ordering: string): string {
  let ops = "BT /F1 12 Tf\n";
  lines.forEach((l, i) => {
    const hex = [...l].map((c) => c.charCodeAt(0).toString(16).padStart(4, "0")).join("");
    ops += `1 0 0 1 72 ${700 - i * 15} Tm <${hex}> Tj\n`;
  });
  ops += "ET\n";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>",
    `<< /Length ${ops.length} >>\nstream\n${ops}endstream`,
    `<< /Type /Font /Subtype /Type0 /BaseFont /${font} /Encoding /${encoding} /DescendantFonts [6 0 R] >>`,
    `<< /Type /Font /Subtype /CIDFontType0 /BaseFont /${font} /CIDSystemInfo << /Registry (Adobe) /Ordering (${ordering}) /Supplement 1 >> /DW 1000 /FontDescriptor 7 0 R >>`,
    `<< /Type /FontDescriptor /FontName /${font} /Flags 4 /FontBBox [-25 -254 1000 880] /ItalicAngle 0 /Ascent 880 /Descent -120 /CapHeight 880 /StemV 93 >>`,
  ]);
}

const makeChinesePdf = (lines: string[]) => makeCjkPdf(lines, "STSong-Light", "UniGB-UCS2-H", "GB1");
const makeKoreanPdf = (lines: string[]) => makeCjkPdf(lines, "HYSMyeongJo-Medium", "UniKS-UCS2-H", "Korea1");

type Case = { name: string; lines: string[]; want: string[]; make?: (lines: string[]) => string };

const cases: Case[] = [
  {
    name: "justified paragraphs",
    lines: [
      "The quick brown fox jumps over the lazy dog near the riverbank today",
      "while the farmer watches from the old wooden fence beside the barn",
      "and the sun sets.",
      "",
      "A second paragraph starts here after a clear gap between the blocks",
      "and continues on this line with more words to fill the full width up",
      "to its end.",
    ],
    want: [
      "The quick brown fox jumps over the lazy dog near the riverbank today while the farmer watches from the old wooden fence beside the barn and the sun sets.",
      "A second paragraph starts here after a clear gap between the blocks and continues on this line with more words to fill the full width up to its end.",
    ],
  },
  {
    // the second line is short because "internationalization" didn't fit after it
    name: "ragged right",
    lines: [
      "The quick brown fox jumps over the lazy dog near the riverbank today",
      "while the farmer watches from the old fence by the barn",
      "internationalization of farming is the topic for the long afternoon",
      "and the sun sets.",
    ],
    want: [
      "The quick brown fox jumps over the lazy dog near the riverbank today while the farmer watches from the old fence by the barn internationalization of farming is the topic for the long afternoon and the sun sets.",
    ],
  },
  {
    name: "heading",
    lines: [
      "Chapter One",
      "The quick brown fox jumps over the lazy dog near the riverbank today",
      "while the farmer watches from the old wooden fence beside the barn.",
    ],
    want: [
      "Chapter One",
      "The quick brown fox jumps over the lazy dog near the riverbank today while the farmer watches from the old wooden fence beside the barn.",
    ],
  },
  {
    // no gap between the paragraphs: the short last line ends the first one
    name: "paragraphs without a gap",
    lines: [
      "The quick brown fox jumps over the lazy dog near the riverbank today",
      "and the sun sets.",
      "A second paragraph follows at once on the next line with no spacing",
      "and ends here.",
    ],
    want: [
      "The quick brown fox jumps over the lazy dog near the riverbank today and the sun sets.",
      "A second paragraph follows at once on the next line with no spacing and ends here.",
    ],
  },
  {
    // no spaces between words, so none where a line wraps
    name: "chinese",
    make: makeChinesePdf,
    lines: [
      "中文段落的第一行文字需要填满整个版面宽度才会自动换行到下面",
      "第二行文字继续同一个段落的内容并且在行尾写着英文 computer",
      "science 这个词组换行时要留空格后面的中文则不要空格直到结束",
      "最后一行。",
    ],
    want: [
      "中文段落的第一行文字需要填满整个版面宽度才会自动换行到下面第二行文字继续同一个段落的内容并且在行尾写着英文 computer science 这个词组换行时要留空格后面的中文则不要空格直到结束最后一行。",
    ],
  },
  {
    // Korean has spaces between words
    name: "korean",
    make: makeKoreanPdf,
    lines: ["한국어 문단의 첫 번째 줄은 전체 너비를 채워야 합니다 그래서", "다음 줄로 이어집니다."],
    want: ["한국어 문단의 첫 번째 줄은 전체 너비를 채워야 합니다 그래서 다음 줄로 이어집니다."],
  },
  {
    // "beside the barn" has no descenders: smaller, so further from the next line
    name: "ocr paragraphs",
    make: makeOcrPdf,
    lines: [
      "Chapter One",
      "The quick brown fox jumps over the lazy dog near the riverbank today",
      "while the farmer watches from the old wooden fence beside the barn",
      "and the evening sun sets slowly.",
      "",
      "A second section starts here after a clear space between the blocks",
      "and continues on this line with more words to fill the full width up",
      "to its end.",
    ],
    want: [
      "Chapter One",
      "The quick brown fox jumps over the lazy dog near the riverbank today while the farmer watches from the old wooden fence beside the barn and the evening sun sets slowly.",
      "A second section starts here after a clear space between the blocks and continues on this line with more words to fill the full width up to its end.",
    ],
  },
  {
    name: "ocr list",
    make: makeOcrPdf,
    lines: [
      "First item in the list",
      "Second item",
      "Third item is a little better",
      "1. Numbered item that is long",
      "2. Numbered item that is long",
    ],
    want: [
      "First item in the list",
      "Second item",
      "Third item is a little better",
      "1. Numbered item that is long",
      "2. Numbered item that is long",
    ],
  },
];

async function copyPage(file: string): Promise<string> {
  const { proc, client, frame } = await launchControlled([file]);
  try {
    await client.waitForRenderIdle();
    await client.seedTextSelection(1);
    sendCommandSync(frame, cmdId("CmdCopySelection"));
    return (await getClipboardText(2000)).replace(/[\r\n]+$/, "");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath("copy-join-lines");
  mkdirSync(dir, { recursive: true });
  const failed: string[] = [];
  for (const c of cases) {
    const file = join(dir, `${c.name.replaceAll(" ", "-")}.pdf`);
    writeFileSync(file, (c.make ?? makePdf)(c.lines), "latin1");
    const got = await copyPage(file);
    const want = c.want.join("\r\n");
    if (got !== want) {
      failed.push(`${c.name}:\n  got  ${JSON.stringify(got)}\n  want ${JSON.stringify(want)}`);
    }
  }
  if (failed.length > 0) {
    throw new Error(`copy-join-lines:\n${failed.join("\n")}`);
  }
  console.log("copy-join-lines: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
