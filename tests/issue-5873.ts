// Test for https://github.com/sumatrapdfreader/sumatrapdf/issues/5873
//
// Distiller-produced Type1 PDFs (Literaturnaya / Academy) often ship a
// ToUnicode CMap that identity-maps 0xC0-0xFF to Latin-1 U+00C0-U+00FF, derived
// from Latin Encoding glyph names, while the content stream uses Windows-1251
// codes for Cyrillic. mupdf then extracts mojibake ("ÏÐÅÄÈÑËÎÂÈÅ" instead of
// "ПРЕДИСЛОВИЕ"). Only apply this workaround to Type1 fonts with matching
// Latin-1 high bytes. A Cyrillic title alone can also occur in FineReader PDFs.
//
// Fixture: tests/issue-5873.pdf (copy of the bug report PDF).
//
// Run:  bun tests/issue-5873.ts [--no-build]   (or via tests/run-almost-all.ts)

import assert from "node:assert/strict";
import { existsSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { assemblePdf, extractPageText, runStandalone, tmpPath } from "./util.ts";

const PDF = join(import.meta.dir, "issue-5873.pdf");
// ПРЕДИСЛОВИЕ
const TARGET_TITLE = "\u041F\u0420\u0415\u0414\u0418\u0421\u041B\u041E\u0412\u0418\u0415";
// Назначение
const TARGET_WORD = "\u041D\u0430\u0437\u043D\u0430\u0447\u0435\u043D\u0438\u0435";
// mojibake of the title if the bug is back (Latin-1 reading of CP1251 bytes)
const MOJIBAKE_TITLE = "\u00CF\u00D0\u00C5\u00C4\u00C8\u00D1\u00CB\u00CE\u00C2\u00C8\u00C5";

// FineReader assigns low codes to Cyrillic letters. Unused high codes retain
// WinAnsi glyph names, which used to trigger the CP1251 workaround.
function checkToUnicode(subtype: "TrueType" | "Type1", script: "Latin" | "Cyrillic") {
  const latin = script === "Latin";
  const font = subtype === "TrueType" ? "ArialMT" : "Helvetica";
  const codes = latin ? "C0C1C2C3C4C5" : "010203040506";
  const ops = `BT /F1 14 Tf 50 700 Td <${codes}> Tj ET\n`;
  // Even an identity Latin-1 map is legitimate in a TrueType font.
  const mappings = latin
    ? "1 beginbfrange <C0> <FF> <00C0> endbfrange"
    : `6 beginbfchar
<01> <041F> <02> <0440> <03> <0438> <04> <0432> <05> <0435> <06> <0442>
endbfchar`;
  const cmap = `/CIDInit /ProcSet findresource begin 12 dict begin begincmap
/CMapName /Test def /CMapType 2 def
1 begincodespacerange <00> <FF> endcodespacerange
${mappings}
endcmap CMapName currentdict /CMap defineresource pop end end\n`;
  const first = latin ? 192 : 1;
  const stream = (s: string) => `<< /Length ${s.length} >>\nstream\n${s}endstream`;
  const pdf = assemblePdf(
    [
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>",
      stream(ops),
      `<< /Type /Font /Subtype /${subtype} /BaseFont /${font}
        /FirstChar ${first} /LastChar ${first + 5} /Widths [600 600 600 600 600 600]
        /Encoding << /BaseEncoding /WinAnsiEncoding /Differences [1 /uni041F /uni0440 /uni0438 /uni0432 /uni0435 /uni0442] >>
        /ToUnicode 6 0 R >>`,
      stream(cmap),
      "<< /Title <FEFF041A043D043804330430> >>", // Книга
    ],
    { trailerExtras: "/Info 7 0 R" },
  );
  const path = tmpPath(`issue-5873-${subtype}-${script}.pdf`);
  writeFileSync(path, pdf);
  const expected = latin ? "ÀÁÂÃÄÅ" : "Привет";
  assert.equal(extractPageText(path, 1).trim(), expected, `${subtype} lost its ToUnicode mapping`);
}

export async function testit(): Promise<void> {
  checkToUnicode("TrueType", "Cyrillic");
  checkToUnicode("Type1", "Cyrillic");
  checkToUnicode("TrueType", "Latin");
  if (!existsSync(PDF)) {
    console.log(`SKIP issue-5873: fixture not found: ${PDF}`);
    return;
  }

  const text = extractPageText(PDF);
  console.log(`extracted ${text.length} chars`);

  if (text.includes(MOJIBAKE_TITLE)) {
    throw new Error(`mupdf still extracts Latin-1 mojibake for Russian title (issue #5873 regressed)`);
  }
  if (!text.includes(TARGET_TITLE)) {
    throw new Error(`mupdf text extraction is missing '${TARGET_TITLE}' (issue #5873)`);
  }
  if (!text.includes(TARGET_WORD)) {
    throw new Error(`mupdf text extraction is missing '${TARGET_WORD}' (issue #5873)`);
  }
  console.log(`PASS: mupdf extracts Russian text correctly (issue #5873)`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
