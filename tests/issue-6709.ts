// #6709: named destinations in a /Names /Dests tree went nowhere when the
// catalog also had an old-style /Dests dictionary (a DIN VDE standard: every
// link in the tree, one unrelated "hit" in /Dests). mupdf looked only in the
// dictionary when there was one; now a name it lacks is looked up in the tree.
//
// Run:  bun tests/issue-6709.ts [--no-build]   (or via tests/run-almost-all.ts)

import { writeFileSync } from "node:fs";
import { EXE, assemblePdf, runStandalone, tmpPath } from "./util";

// each link on page 1 and the 0-based page it must reach
const SCRIPT = `
var doc = Document.openDocument(scriptArgs[0]);
var links = doc.loadPage(0).getLinks();
var got = [];
for (var i = 0; i < links.length; i++) {
  var uri = links[i].getURI();
  got.push(uri.replace("#nameddest=", "") + ":" + doc.resolveLinkDestination(uri).page);
}
print("links " + got.join(" "));
`;

// pages 1-3; sec2 and sec3 are in a name tree split over two /Kids leaves,
// hit (to page 3) is the catalog's /Dests dictionary's only entry
function makePdf(): string {
  const page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] >>";
  const link = (y: number, dest: string) =>
    `<< /Type /Annot /Subtype /Link /Rect [20 ${y} 200 ${y + 20}] /Border [0 0 0] /A << /S /GoTo /D ${dest} >> >>`;
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /Names << /Dests 6 0 R >> /Dests << /hit [5 0 R /Fit] >> >>",
    "<< /Type /Pages /Count 3 /Kids [3 0 R 4 0 R 5 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Annots [9 0 R 10 0 R 11 0 R] >>",
    page,
    page,
    "<< /Kids [7 0 R 8 0 R] >>",
    "<< /Limits [(sec2) (sec2)] /Names [(sec2) [4 0 R /Fit]] >>",
    "<< /Limits [(sec3) (sec3)] /Names [(sec3) [5 0 R /Fit]] >>",
    link(200, "(sec2)"),
    link(150, "(sec3)"),
    link(100, "/hit"),
  ]);
}

export async function testit(): Promise<void> {
  const script = tmpPath("issue-6709.js");
  const pdf = tmpPath("issue-6709.pdf");
  writeFileSync(script, SCRIPT);
  writeFileSync(pdf, makePdf(), "latin1");

  const r = Bun.spawnSync([EXE, "run", script, pdf]);
  const out = r.stdout.toString() + r.stderr.toString();
  const m = /links (.*)/.exec(out);
  if (r.exitCode !== 0 || !m) {
    throw new Error(`issue-6709: exit ${r.exitCode}\n${out}`);
  }
  const got = m[1]!.trim().split(/\s+/).sort().join(" ");
  const want = "hit:2 sec2:1 sec3:2";
  if (got !== want) {
    throw new Error(`issue-6709: links resolve to '${got}', want '${want}'`);
  }
  console.log("issue-6709: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
