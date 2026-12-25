// EngineeringDrawingEnhance = auto skipped every PDF with a producer that never
// makes drawings (iText, Word, ...), also drawings that were only stamped or
// merged with such a tool. Pages of thousands of hairline strokes are a
// drawing whatever the producer; a few rules in a text document are not.
//
// Run: bun tests/cad-blacklisted-producer.ts [--no-build] [-ng]

import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { assemblePdf, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

const NAME = "cad-blacklisted-producer";

// a page of thin gray lines, with info as the document's Info dictionary
function makePdf(strokes: number, info: string): string {
  let s = "0.5 G 0.05 w\n";
  for (let i = 0; i < strokes; i++) {
    const y = 10 + (i % 700);
    const x = 10 + Math.floor(i / 700) * 200;
    s += `${x} ${y} m ${x + 150} ${y} l S\n`;
  }
  const pdf = assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1200 800] /Contents 4 0 R >>",
    `<< /Length ${s.length} >>\nstream\n${s}endstream`,
    `<< ${info} >>`,
  ]);
  const res = pdf.replace("/Root 1 0 R", "/Root 1 0 R /Info 5 0 R");
  if (res === pdf) {
    throw new Error(`${NAME}: no trailer to add /Info to`);
  }
  return res;
}

async function detected(label: string, pdf: string, appdata: string): Promise<boolean> {
  const path = tmpPath(`${NAME}-${label}.pdf`);
  writeFileSync(path, pdf, "latin1");
  const logPath = join(appdata, `${label}.log`);
  const { proc, client } = await launchControlled(["-appdata", appdata, "-log-to-file", logPath, path]);
  try {
    await client.waitForRenderIdle();
  } finally {
    client.close();
    await killAndWait(proc);
  }
  const lines = readFileSync(logPath, "utf8").split("\n");
  const line = lines.find((l) => l.includes("CAD enhance"));
  console.log(`${NAME}: ${label}: ${line?.trim() ?? "(not logged)"}`);
  return line?.includes("CAD enhance detect") ?? false;
}

export async function testit(): Promise<void> {
  const appdata = writeAppdata(`${NAME}-appdata`, "UiLanguage = en\nEngineeringDrawingEnhance = auto");
  const cases: [label: string, strokes: number, info: string, want: boolean][] = [
    ["no-producer", 2500, "", true],
    ["itext-drawing", 2500, "/Producer (iTextSharp 5.5.13)", true],
    ["itext-rules", 300, "/Producer (iTextSharp 5.5.13)", false],
    // pdfFactory is on the list of CAD converters, but prints Word documents too
    ["word-printed", 300, "/Creator (Microsoft Word) /Producer (pdfFactory 7)", false],
  ];
  const wrong: string[] = [];
  for (const [label, strokes, info, want] of cases) {
    if ((await detected(label, makePdf(strokes, info), appdata)) !== want) {
      wrong.push(`${label} should ${want ? "" : "not "}be taken for a drawing`);
    }
  }
  if (wrong.length > 0) {
    throw new Error(`${NAME}: ${wrong.join("; ")}`);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
