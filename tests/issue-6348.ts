// #6348: a Cambria Math subset whose FontDescriptor ascent/descent is the
// font-wide bbox (3117 / -2464, about 5.6em) made every glyph that tall, so
// the selection bar covered the next line. #6710: the same with a 2.86em box
// (Source Han Sans CN's 1808 / -1048). A font box past 2em gives each glyph
// a 1em box, grown to its ink when that is taller: a period is not a sliver.
// A copy of the font with Ascent 800 / Descent -200 keeps its 1em box.
//
// Fixture: tests/issue-6348.pdf, built by tests/issue-6348-make.ts.
//
// Run:  bun tests/issue-6348.ts [--no-build]

import { join } from "node:path";
import { EXE, runStandalone } from "./util.ts";

const PDF = join(import.meta.dir, "issue-6348.pdf");

function heightsOf(boxes: number[][], cp: number): number[] {
  return boxes.filter((b) => b[0] === cp).map((b) => b[1]);
}

export async function testit(): Promise<void> {
  const p = Bun.spawnSync([EXE, "-for-testing", "-extract-text", "1", PDF], { stdout: "pipe", stderr: "pipe" });
  const raw = p.stdout.toString() + p.stderr.toString();
  const m = /boxh on page 1:(.*)/.exec(raw);
  if (!m) {
    throw new Error(`no boxh line (debug build?). out=${raw.slice(0, 500).replace(/\s+/g, " ")}`);
  }
  const boxes = m[1]
    .trim()
    .split(/\s+/)
    .filter((s) => s.length > 0)
    .map((s) => {
      const [cp, dy] = s.split(":").map((n) => parseInt(n, 10));
      return [cp, dy];
    });

  const dots = heightsOf(boxes, 46);
  const parens = heightsOf(boxes, 40);
  const aitches = heightsOf(boxes, 72);
  if (dots.length < 3 || parens.length < 3 || aitches.length < 1) {
    throw new Error(`expected three periods, three parens, one H; got ${m[1].trim()}`);
  }

  // Neither tall descriptor may survive: 5.6em is a ~73pt bar, 2.86em ~37pt.
  for (const dy of boxes.map((b) => b[1])) {
    if (dy > 30) {
      throw new Error(`glyph box still uses the font bbox: ${m[1].trim()}`);
    }
  }
  // Each period, tall font or not, gets the 1em (13pt) box, not its few-pt ink.
  for (const dy of dots) {
    if (dy < 10 || dy > 18) {
      throw new Error(`period box is not 1em: ${dots.join(",")}`);
    }
  }
  for (const dy of parens) {
    if (dy < 8 || dy > 24) {
      throw new Error(`paren box out of range: ${parens.join(",")}`);
    }
  }
  if (aitches[0] < 8 || aitches[0] > 18) {
    throw new Error(`Helvetica H changed size: ${aitches[0]}`);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
