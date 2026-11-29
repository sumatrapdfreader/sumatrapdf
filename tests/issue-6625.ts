// issue-6625.pdf is the reporter's generated Korean spacing repro.
// Source: https://github.com/sumatrapdfreader/sumatrapdf/issues/6625
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { assemblePdf, extractPageText, runStandalone, tmpPath } from "./util.ts";

function extractText(pdf: string): string {
  return extractPageText(pdf).replace(/\r/g, "").replace(/\n+/g, "\n").trim();
}

export async function testit(): Promise<void> {
  const expected = [
    "한국어는 단어 사이를 띄어 씁니다",
    "English words are fine",
    "SNS에 활용할 Ch.03",
    "PDF 파일 Chrome 보기",
  ].join("\n");
  const actual = extractText(join(import.meta.dir, "issue-6625.pdf"));
  if (actual !== expected) {
    throw new Error(`Expected:\n${expected}\nExtracted:\n${actual}`);
  }

  // Add 0.10 em between the syllables in 한글, and 0.20 em before 파일.
  // TJ adjustments are in thousandths of the font size, with negative values adding space.
  // Use the same 0.20 em gap between the two Han characters on the next line.
  const stream = "BT /F1 20 Tf 40 100 Td [<D55C> -100 <AE00> -200 <D30CC77C>] TJ 0 -60 Td [<4E2D> -200 <6587>] TJ ET";
  const pdf = tmpPath("issue-6625-letter-spacing.pdf");
  writeFileSync(
    pdf,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 250 160] /Resources << /Font << /F1 4 0 R >> >> /Contents 6 0 R >>",
      "<< /Type /Font /Subtype /Type0 /BaseFont /HYSMyeongJo-Medium /Encoding /UniKS-UCS2-H /DescendantFonts [5 0 R] >>",
      "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /HYSMyeongJo-Medium /CIDSystemInfo << /Registry (Adobe) /Ordering (Korea1) /Supplement 1 >> /DW 1000 /FontDescriptor 7 0 R >>",
      `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`,
      "<< /Type /FontDescriptor /FontName /HYSMyeongJo-Medium /Flags 6 /FontBBox [0 -200 1000 900] /ItalicAngle 0 /Ascent 900 /Descent -200 /CapHeight 700 /StemV 80 >>",
    ]),
    "latin1",
  );
  const letterSpacing = extractText(pdf);
  if (letterSpacing !== "한글 파일\n中文") {
    throw new Error(`Expected ‘한글 파일’ and ‘中文’ with letter spacing, extracted ‘${letterSpacing}’`);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
