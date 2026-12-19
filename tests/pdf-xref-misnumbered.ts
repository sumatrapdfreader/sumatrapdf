// A PDF whose xref numbers its objects 0..5 while the file's objects are
// 10..14, with /Root 11 0 R past the xref's /Size (an ACDSee PDF slide show
// is like this). Chrome opens it; mupdf found no catalog and 0 pages, since an
// object number past the xref resolves to null without a repair. Now an xref
// without the catalog is repaired (ext/patches/0126).
//
// Run:  bun tests/pdf-xref-misnumbered.ts [--no-build]   (or via tests/run-almost-all.ts)

import { writeFileSync } from "node:fs";
import { EXE, runStandalone, tmpPath } from "./util";

const SCRIPT = `
var doc = Document.openDocument(scriptArgs[0]);
print("pages " + doc.countPages());
var b = doc.loadPage(0).getBounds();
print("bounds " + b.join(" "));
`;

// objects 10..14, listed in the xref as 1..5 at the right offsets
export function makePdf(): string {
  const content = "0 0 1 rg 20 20 160 160 re f\n";
  const objs: [number, string][] = [
    [10, "<< /Producer (xref numbering repro) >>"],
    [11, "<< /Type /Catalog /Pages 12 0 R >>"],
    [12, "<< /Type /Pages /Count 1 /Kids [13 0 R] >>"],
    [13, "<< /Type /Page /Parent 12 0 R /MediaBox [0 0 200 200] /Contents 14 0 R >>"],
    [14, `<< /Length ${content.length} >>\nstream\n${content}endstream`],
  ];
  let body = "%PDF-1.4\n";
  const offsets: number[] = [];
  for (const [num, dict] of objs) {
    offsets.push(body.length);
    body += `${num} 0 obj\n${dict}\nendobj\n`;
  }
  const xrefStart = body.length;
  const size = objs.length + 1;
  body += `xref\n0 ${size}\n0000000000 65535 f \n`;
  for (const off of offsets) {
    body += `${String(off).padStart(10, "0")} 00000 n \n`;
  }
  body += `trailer\n<< /Size ${size} /Root 11 0 R /Info 10 0 R >>\nstartxref\n${xrefStart}\n%%EOF\n`;
  return body;
}

export async function testit(): Promise<void> {
  const script = tmpPath("pdf-xref-misnumbered.js");
  const pdf = tmpPath("pdf-xref-misnumbered.pdf");
  writeFileSync(script, SCRIPT);
  writeFileSync(pdf, makePdf(), "latin1");

  const r = Bun.spawnSync([EXE, "run", script, pdf]);
  const out = r.stdout.toString() + r.stderr.toString();
  const pages = /pages (\d+)/.exec(out)?.[1];
  const bounds = /bounds (.*)/.exec(out)?.[1]?.trim();
  if (r.exitCode !== 0 || pages !== "1" || bounds !== "0 0 200 200") {
    throw new Error(`pdf-xref-misnumbered: exit ${r.exitCode}, want 1 page of 200x200\n${out}`);
  }
  console.log("pdf-xref-misnumbered: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
