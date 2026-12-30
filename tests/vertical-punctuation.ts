// Non-embedded Japanese CID fonts can have vertical punctuation only in
// OpenType vert, without the corresponding Unicode presentation forms.
// Run: bun tests/vertical-punctuation.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { existsSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { assemblePdf, EXE, runStandalone, tmpPath } from "./util.ts";

const marks = "。、ー「」…！？";

// One character per page so the ink bounds measure just that glyph.
function makePdf(font: string, vertical: boolean) {
  const pages = Array.from(vertical ? marks : "ー");
  const kids = pages.map((_, i) => `${6 + i * 2} 0 R`).join(" ");
  const encoding = vertical ? "UniJIS-UTF16-V" : "UniJIS-UTF16-H";
  const objects = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count ${pages.length} /Kids [${kids}] >>`,
    `<< /Type /Font /Subtype /Type0 /BaseFont /${font} /Encoding /${encoding} /DescendantFonts [4 0 R] >>`,
    `<< /Type /Font /Subtype /CIDFontType0 /BaseFont /${font} ` +
      "/CIDSystemInfo << /Registry (Adobe) /Ordering (Japan1) /Supplement 4 >> /FontDescriptor 5 0 R /DW 1000 >>",
    `<< /Type /FontDescriptor /FontName /${font} /Flags 6 /FontBBox [0 -200 1000 900] ` +
      "/Ascent 880 /Descent -120 /CapHeight 700 /StemV 80 /ItalicAngle 0 >>",
  ];
  for (const mark of pages) {
    const origin = vertical ? "50 82" : "18 26";
    const text = `BT /F1 64 Tf ${origin} Td <${mark.charCodeAt(0).toString(16)}> Tj ET`;
    objects.push(
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] " +
        `/Resources << /Font << /F1 3 0 R >> >> /Contents ${objects.length + 2} 0 R >>`,
      `<< /Length ${text.length} >>\nstream\n${text}\nendstream`,
    );
  }
  const path = tmpPath(`${font}-${encoding}.pdf`);
  writeFileSync(path, assemblePdf(objects), "latin1");
  return path;
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const fonts = join(process.env.WINDIR ?? "C:\\Windows", "Fonts");
  const available = (name: string) => existsSync(join(fonts, name + ".ttc"));
  // MS Gothic exercises OpenType vert. Yu Gothic, the fallback when
  // MS Mincho is absent, also encodes Unicode presentation forms.
  const cases = ["MS-Gothic", "MS-Mincho"].filter((font) => available(font.replace("-", "")) || available("YuGothR"));
  if (!cases.length) {
    console.log("vertical-punctuation: skipped, no Japanese fonts");
    return;
  }
  await withControlledSumatra(EXE, async (client) => {
    async function bounds(path: string, page: number) {
      const [code, raw] = await client.request(ControlCommand.TestRenderPageColors, [path, page, 100, 1]);
      const box = /box=(\d+),(\d+),(\d+),(\d+)/.exec(String(raw));
      assert(code === 0 && box, String(raw));
      const x = Number(box[1]),
        y = Number(box[2]),
        right = Number(box[3]),
        bottom = Number(box[4]);
      const w = right - x,
        h = bottom - y;
      assert(w > 0 && h > 0, path + " page " + page + " blank");
      return { x, y, w, h };
    }
    for (const font of cases) {
      const path = makePdf(font, true);
      for (let i = 0; i < marks.length; i++) {
        const { x, y, w, h } = await bounds(path, i + 1);
        const mark = marks[i]!;
        const msg = font + " " + mark + " " + JSON.stringify({ x, y, w, h });
        // A missing glyph is a large square. Horizontal commas and stops
        // sit at the lower left, vertical ones at the upper right.
        if ("。、".includes(mark)) assert(x >= 50 && y < 50 && w < 32 && h < 32, msg);
        else if ("「」".includes(mark)) assert(w > h && w > 28 && (mark === "「" ? y > 50 : y < 50), msg);
        else assert(h > w && h > 30, msg);
      }
      const { w, h } = await bounds(makePdf(font, false), 1);
      assert(w > h && w > 30, font + " horizontal prolonged sound mark");
    }
  });
}
if (import.meta.main) await runStandalone(testit);
