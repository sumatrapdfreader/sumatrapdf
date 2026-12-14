// #6712: Acrobat draws a click with the ink tool as a 0.5pt circle stroked
// 11pt wide (and filled with "B", in the default black). A stroke wider than
// the curve it follows covers it, a solid dot, but mupdf joined the inner sides
// inside the flattened curve straight across; they folded back and cut a hole:
// a hollow ring round a black dot. A ring whose stroke is narrower than the
// circle must keep its hole.
//
// Run:  bun tests/issue-6712.ts [--no-build]   (or via tests/run-almost-all.ts)

import { writeFileSync } from "node:fs";
import { EXE, assemblePdf, runStandalone, tmpPath } from "./util";

// pixel colors at 10x: the dot centre, 3pt and 5pt from it in four directions;
// the ring's centre and a point on it
const SCRIPT = `
var doc = Document.openDocument(scriptArgs[0]);
var pix = doc.loadPage(0).toPixmap(Matrix.scale(10, 10), ColorSpace.DeviceRGB, false, true);
var h = pix.getHeight();
function px(x, y) {
  var p = pix.getPixels();
  var i = (h - Math.round(y * 10)) * pix.getStride() + Math.round(x * 10) * 3;
  return p[i] + "," + p[i + 1] + "," + p[i + 2];
}
var dot = [];
[[0, 0], [3, 0], [-3, 0], [0, 3], [0, -3], [5, 0], [0, -5]].forEach(function (d) {
  dot.push(px(30 + d[0], 30 + d[1]));
});
print("dot " + dot.join(" "));
print("ring " + px(90, 30) + " " + px(98, 30));
`;

// a circle of radius r round (cx, cy) as four Beziers
function circle(cx: number, cy: number, r: number): string {
  const k = 0.5523 * r;
  return [
    `${cx} ${cy + r} m`,
    `${cx + k} ${cy + r} ${cx + r} ${cy + k} ${cx + r} ${cy} c`,
    `${cx + r} ${cy - k} ${cx + k} ${cy - r} ${cx} ${cy - r} c`,
    `${cx - k} ${cy - r} ${cx - r} ${cy - k} ${cx - r} ${cy} c`,
    `${cx - r} ${cy + k} ${cx - k} ${cy + r} ${cx} ${cy + r} c h`,
  ].join(" ");
}

function makePdf(): string {
  // the ink annotation as Acrobat writes it, in its own 23x23 form
  const ap = `0 0 1 RG 1 J 11 w ${circle(11.5, 11.5, 0.5)} B`;
  // page content: a ring of radius 8 with a 3pt stroke keeps its hole
  const content = `0 0 1 RG 3 w ${circle(90, 30, 8)} S`;
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 60] /Contents 4 0 R /Annots [5 0 R] >>",
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
    "<< /Type /Annot /Subtype /Ink /Rect [18.5 18.5 41.5 41.5] /InkList [[30 30 30 30 30 30]] " +
      "/BS << /W 11 >> /C [0 0 1] /AP << /N 6 0 R >> >>",
    `<< /Type /XObject /Subtype /Form /BBox [0 0 23 23] /Length ${ap.length} >>\nstream\n${ap}\nendstream`,
  ]);
}

export async function testit(): Promise<void> {
  const script = tmpPath("issue-6712.js");
  const pdf = tmpPath("issue-6712.pdf");
  writeFileSync(script, SCRIPT);
  writeFileSync(pdf, makePdf(), "latin1");

  const r = Bun.spawnSync([EXE, "run", script, pdf]);
  const out = r.stdout.toString() + r.stderr.toString();
  const dot = /dot (.*)/.exec(out)?.[1]?.trim().split(" ");
  const ring = /ring (.*)/.exec(out)?.[1]?.trim().split(" ");
  if (r.exitCode !== 0 || !dot || !ring) {
    throw new Error(`issue-6712: exit ${r.exitCode}\n${out}`);
  }
  const blue = "0,0,255";
  if (dot.some((c) => c !== blue)) {
    throw new Error(`issue-6712: the ink dot is not solid blue: ${dot.join(" ")}`);
  }
  if (ring[0] !== "255,255,255" || ring[1] !== blue) {
    throw new Error(`issue-6712: the ring lost its hole or its stroke: centre ${ring[0]}, ring ${ring[1]}`);
  }
  console.log("issue-6712: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
