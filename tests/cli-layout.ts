// Run: bun tests/cli-layout.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { existsSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { assemblePdf, EXE, loadPng, pngPixel, runStandalone, tmpPath } from "./util.ts";

// Inherited resources, a nonzero crop origin, an outline pointing at the
// first page and a square on that page.
export function pdf(
  texts: string[],
  labels: string[],
  width = 200,
  height = 300,
  rotation = 0,
  mark = false,
  prefixOnly = false,
) {
  const pageRefs = texts.map((_, i) => 7 + 2 * i + " 0 R");
  const nums = labels.map((p, i) => `${i} << /P (${p}) ${prefixOnly ? "" : "/S /D"} >>`).join(" ");
  const objs = [
    "<< /Type /Catalog /Pages 2 0 R /Outlines 3 0 R /PageLabels << /Nums [" + nums + "] >> >>",
    `<< /Type /Pages /Count ${texts.length} /Kids [${pageRefs.join(" ")}] /Resources << /Font << /F1 5 0 R >> >> >>`,
    "<< /Type /Outlines /First 4 0 R /Last 4 0 R /Count 1 >>",
    "<< /Title (First) /Parent 3 0 R /Dest [7 0 R /XYZ 30 270 null] >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    "<< /Type /Annot /Subtype /Square /Rect [30 220 70 260] /C [1 0 0] /IC [1 0 0] /F 4 /Contents (Review) >>",
  ];
  for (const [i, word] of texts.entries()) {
    const content = "BT /F1 12 Tf 30 " + (height - 20) + " Td (" + word + ") Tj ET\n";
    const annots = mark && !i ? "/Annots [6 0 R]" : "";
    objs.push(`<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${width + 20} ${height + 40}]
      /CropBox [10 20 ${width + 10} ${height + 20}] /Rotate ${rotation} /Contents ${8 + 2 * i} 0 R ${annots} >>`);
    objs.push("<< /Length " + content.length + " >>\nstream\n" + content + "endstream");
  }
  return Buffer.from(assemblePdf(objs), "latin1");
}

function cli(args: string[], expected = 0) {
  const r = Bun.spawnSync([EXE, "cli", ...args, "--json"], { stdout: "pipe", stderr: "pipe" });
  assert.equal(r.exitCode, expected, args.join(" ") + "\n" + r.stdout + r.stderr);
  return JSON.parse(r.stdout.toString());
}

export function pageText(path: string): string[] {
  return cli(["text", path]).pages.map((p: any) => p.text.trim().replace(/\s+/g, " "));
}

export function size(path: string, w: number, h: number) {
  const { width, height } = cli(["info", path]).pageSize;
  assert.ok(Math.abs(width - w) < 0.2 && Math.abs(height - h) < 0.2, JSON.stringify({ path, width, height, w, h }));
}

function rect(path: string) {
  const { annotations } = cli(["annotations", path]);
  assert.equal(annotations[0].contents, "Review");
  return annotations[0].rect;
}

function checkSquare(path: string, x: number, y: number) {
  const img = path + ".png";
  cli(["render", path, "--dpi", "72", "-o", img]);
  const png = loadPng(img);
  assert.deepEqual(pngPixel(png, x, y), [255, 0, 0], path);
  assert.deepEqual(pngPixel(png, 5, 5), [255, 255, 255], path);
}

export function pageLabels(path: string): string[] {
  return cli(["labels", path]).labels.map((p: { label: string }) => p.label);
}

export function testit() {
  const root = mkdtempSync(tmpPath("cli-layout-"));
  const file = (name: string) => join(root, name + ".pdf");
  const src = file("pages");
  const labels = ["A", "B", "C", "D", "E", "F", "G", "H"];
  const original = pdf(
    labels.map((s) => "Old" + s),
    labels,
    200,
    300,
    0,
    true,
  );
  writeFileSync(src, original);
  const rev = file("revision");
  writeFileSync(rev, pdf(["NewB", "NewA", "NewZ"], ["b", "A", "Z"], 400, 600));
  assert.deepEqual(rect(src), [20, 60, 40, 40]);

  const roman = file("roman");
  cli(["page-labels", src, "--pages", "2-5", "--style", "r", "--prefix", "Sec-", "--start", "4", "-o", roman]);
  assert.deepEqual(pageLabels(roman), ["A1", "Sec-iv", "Sec-v", "Sec-vi", "Sec-vii", "F1", "G1", "H1"]);
  assert.deepEqual(pageText(roman), pageText(src));
  assert.deepEqual(rect(roman), rect(src));
  const cover = file("cover");
  cli(["page-labels", roman, "--pages", "3-3", "--style", "none", "--prefix", "Cover", "-o", cover]);
  assert.deepEqual(pageLabels(cover), ["A1", "Sec-iv", "Cover", "Sec-vi", "Sec-vii", "F1", "G1", "H1"]);
  const reset = file("reset");
  cli(["page-labels", cover, "--pages", "1-8", "--style", "reset", "-o", reset]);
  assert.deepEqual(
    pageLabels(reset),
    labels.map((_, i) => String(i + 1)),
  );
  const letter = file("letter");
  cli(["page-labels", reset, "--pages", "1-3", "--style", "A", "--start", "26", "--restart", "-o", letter]);
  assert.deepEqual(pageLabels(letter), ["Z", "AA", "BB", "1", "2", "3", "4", "5"]);
  const legacy = file("legacy");
  cli(["page-labels", letter, "--pages", "5", "--prefix", "A-", "--start", "10", "-o", legacy]);
  assert.deepEqual(pageLabels(legacy), ["Z", "AA", "BB", "1", "A-10", "A-11", "A-12", "A-13"]);
  const json = join(root, "flow.json");
  cli(["export", roman, "--pages", "3", "-o", json]);
  assert.equal(JSON.parse(readFileSync(json, "utf8")).blocks[0].label, "Sec-v");
  const handout = file("handout");
  cli(["nup", src, "--sheet", "400x600", "--margin", "0", "--gutter", "0", "-o", handout]);
  size(handout, 400, 600);
  assert.deepEqual(pageText(handout), ["OldA OldB OldC OldD", "OldE OldF OldG OldH"]);
  assert.equal(cli(["images", handout, "-o", join(root, "images")]).count, 0);
  const words = cli(["words", handout, "--pages", "1"]).words;
  assert.deepEqual(
    words.map((w: any) => w.rect[0]),
    [20, 220, 20, 220],
  );
  assert.equal(words[2].rect[1] - words[0].rect[1], 300);
  checkSquare(handout, 40, 80);
  for (const [order, expected] of [
    ["col", "OldA OldC OldB OldD"],
    ["rtl", "OldB OldA OldD OldC"],
  ] as const) {
    const out = file(order);
    cli(["nup", src, "--pages", "1-4", "--order", order, "-o", out]);
    assert.deepEqual(pageText(out), [expected]);
  }
  for (const n of [2, 6, 9, 16]) {
    const out = file("nup" + n);
    const result = cli(["nup", src, "--per-sheet", String(n), "--landscape", "--no-auto-rotate", "-o", out]);
    assert.equal(result.pages, Math.ceil(8 / n));
    assert.deepEqual(
      pageText(out).join(" ").split(" "),
      labels.map((s) => "Old" + s),
    );
  }
  const booklet = file("booklet");
  cli(["booklet", src, "--sheet", "letter", "-o", booklet]);
  size(booklet, 792, 612);
  assert.deepEqual(pageText(booklet), ["OldH OldA", "OldB OldG", "OldF OldC", "OldD OldE"]);
  const rtl = file("rtl-booklet");
  cli(["booklet", src, "--rtl", "--pages", "3,2,1", "-o", rtl]);
  assert.deepEqual(pageText(rtl), ["OldC", "OldA OldB"]);
  const one = file("one");
  cli(["booklet", src, "--pages", "1", "-o", one]);
  assert.deepEqual(pageText(one), ["OldA", ""]);

  const larger = file("larger");
  cli(["resize", src, "--size", "500x600", "--pages", "1", "-o", larger]);
  size(larger, 500, 600);
  assert.deepEqual(rect(larger), [90, 120, 80, 80]);
  checkSquare(larger, 130, 160);
  assert.equal(cli(["words", larger, "--pages", "2"]).words[0].rect[0], 20);
  assert.equal(cli(["toc", larger]).toc[0].page, 1);
  const centered = file("centered");
  cli(["resize", src, "--size", "400x600", "--fit", "center", "-o", centered]);
  assert.deepEqual(rect(centered), [120, 210, 40, 40]);
  const margin = file("expanded");
  cli(["margins", src, "--all", "10", "--left", "50", "--bottom", "0", "-o", margin]);
  size(margin, 260, 310);
  assert.deepEqual(rect(margin), [70, 70, 40, 40]);
  checkSquare(margin, 90, 90);
  assert.deepEqual(pageText(margin), pageText(src));
  const rotated = file("rotated");
  writeFileSync(rotated, pdf(["Turned"], ["A"], 200, 300, 90));
  const turn = file("turned");
  cli(["resize", rotated, "--size", "210x297mm", "--landscape", "-o", turn]);
  size(turn, 841.89, 595.28);
  assert.deepEqual(pageText(turn), ["Turned"]);
  const imposed = file("imposed");
  cli(["nup", rotated, "--sheet", "400x600", "--margin", "0", "--gutter", "0", "-o", imposed]);
  assert.deepEqual(pageText(imposed), ["Turned"]);
  const box = cli(["words", imposed]).words[0].rect;
  assert.ok(box[2] > box[3]);

  const preview = cli(["replace-pages", src, rev, "--dry-run", "--append-unmatched"]);
  assert.deepEqual(
    preview.changes.map((p: any) => [p.base, p.revised]),
    [
      [1, 2],
      [2, 1],
      [null, 3],
    ],
  );
  const updated = file("updated");
  const written = cli(["replace-pages", src, rev, "--append-unmatched", "-o", updated]);
  assert.equal(written.pages, 9);
  assert.deepEqual(written.changes, preview.changes);
  assert.deepEqual(pageText(updated), ["NewA", "NewB", "OldC", "OldD", "OldE", "OldF", "OldG", "OldH", "NewZ"]);
  assert.deepEqual(rect(updated), [40, 120, 80, 80]);
  checkSquare(updated, 80, 160);
  assert.equal(cli(["labels", updated]).labels[8].label, "Z1");
  assert.equal(cli(["toc", updated]).toc[0].page, 1);
  const index = file("index");
  cli(["replace-pages", src, rev, "--match", "index", "-o", index]);
  assert.deepEqual(pageText(index).slice(0, 3), ["NewB", "NewA", "NewZ"]);

  // Drawing numbers can be prefixes without a numbering style. These are
  // hidden in the toolbar but are significant even in long drawing sets.
  const drawings = file("drawings");
  const prefixes = ["Étage", "Ground", "Ground", ...Array.from({ length: 14 }, (_, i) => "Sheet" + i)];
  writeFileSync(
    drawings,
    pdf(
      prefixes.map((_, i) => "D" + i),
      prefixes,
      200,
      300,
      0,
      false,
      true,
    ),
  );
  const edits = file("edits");
  writeFileSync(edits, pdf(["Floor1", "Upper", "Floor2"], ["Ground", " étage ", "Ground"], 200, 300, 0, false, true));
  const matches = cli(["replace-pages", drawings, edits, "--dry-run"]);
  assert.deepEqual(
    matches.changes.map((p: any) => p.revised),
    [2, 1, 3],
  );
  assert.equal(cli(["labels", drawings]).labels[0].label, "Étage");

  const bad = file("invalid");
  for (const args of [
    ["nup", src, "--per-sheet", "3"],
    ["booklet", src, "--margin", "500"],
    ["resize", src, "--size", "0x0"],
    ["margins", src, "--top", "-5"],
    ["replace-pages", src, rev, "--dry-run"],
    ["nup", src, "--pages", "10"],
    ["page-labels", src, "--pages", "3-2"],
    ["page-labels", src, "--pages", "0"],
    ["page-labels", src, "--pages", "2-"],
    ["page-labels", src, "--style", "abc"],
    ["page-labels", src, "--style", "none"],
    ["page-labels", src, "--start", "0"],
    ["page-labels", src, "--start", "123abc"],
  ]) {
    cli([...args, "-o", bad], 2);
  }
  assert.ok(!existsSync(bad));
  cli(["replace-pages", src, rev, "-o", src], 2);
  assert.deepEqual(readFileSync(src), original);
  console.log("cli-layout: OK");
}

if (import.meta.main) await runStandalone(testit);
