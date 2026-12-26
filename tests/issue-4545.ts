// One multiline highlight should paint its overlapping lines only once.
// Check the saved appearance, including a rotated pair and separate highlights.
import { writeFileSync } from "node:fs";
import { EXE, runStandalone, tmpPath } from "./util.ts";

const SCRIPT = `
var doc = new PDFDocument();
doc.insertPage(-1, doc.addPage([0, 0, 200, 200], 0, {}, ""));
var page = doc.loadPage(0);
function highlight(quads, opacity) {
  var a = page.createAnnotation("Highlight");
  a.setColor([153/255, 193/255, 241/255]);
  a.setOpacity(opacity);
  a.setQuadPoints(quads);
  a.update();
}
function lines(y) {
  return [[10,y, 100,y, 10,y+30, 100,y+30],
          [25,y+20, 85,y+20, 25,y+50, 85,y+50]];
}
highlight(lines(10), 1);
highlight(lines(75), 0.5);
highlight([[180,10, 180,100, 150,10, 150,100],
           [160,25, 160,85, 130,25, 130,85]], 1);
var separate = lines(140);
highlight([separate[0]], 1);
highlight([separate[1]], 1);
doc.save(scriptArgs[0]);

var saved = Document.openDocument(scriptArgs[0]);
var pix = saved.loadPage(0).toPixmap(Matrix.identity, ColorSpace.DeviceRGB, false, true);
var pixels = pix.getPixels();
function red(x, y) {
  return pixels[y * pix.getStride() + 3 * x];
}
function check(label, actual, expected) {
  if (Math.abs(actual - expected) > 2)
    throw new Error(label + ": red channel " + actual + ", expected " + expected);
}
check("one line", red(50, 20), 153);
check("overlapping lines", red(50, 35), 153);
check("shorter second line", red(12, 50), 255);
check("half opacity", red(50, 100), 204);
check("rotated lines", red(155, 50), 153);
check("separate annotations", red(50, 165), 92);
print("ok");
`;

export async function testit(): Promise<void> {
  const script = tmpPath("issue-4545.js");
  writeFileSync(script, SCRIPT);
  const r = Bun.spawnSync([EXE, "run", script, tmpPath("issue-4545.pdf")]);
  if (r.exitCode !== 0 || !r.stdout.toString().includes("ok")) {
    throw new Error(`issue-4545: exit ${r.exitCode}\n${r.stdout}\n${r.stderr}`);
  }
}

if (import.meta.main) await runStandalone(testit);
