// CSS in HTML and EPUB files: the alpha of rgba() is 0..1 (it was read as 0..255,
// so opaque text was invisible) and @import loads the sheet it names (it was ignored).
//
// Run: bun tests/css-rgba-import.ts [--no-build]

import { spawnSync } from "node:child_process";
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { EXE, loadPng, pngPixel, runStandalone, tmpPath } from "./util.ts";

const name = "css-rgba-import";

type Rgb = [number, number, number];

function block(attrs: string): string {
  return `<div ${attrs}><p>&#160;</p></div>`;
}

// Draws one page with a single colored block and returns the block's color.
function blockColor(dir: string, head: string, attrs: string): Rgb {
  const html = join(dir, "test.html");
  const png = join(dir, "test.png");
  writeFileSync(html, `<html><head>${head}</head><body>${block(attrs)}</body></html>`);
  const res = spawnSync(EXE, ["draw", "-r", "72", "-o", png, html, "1"], { encoding: "utf8", timeout: 30_000 });
  if (res.status !== 0) {
    throw new Error(`${name}: draw failed (${res.status}): ${res.stderr || res.stdout}`);
  }
  const img = loadPng(png);
  for (let y = 0; y < img.h; y++) {
    const c = pngPixel(img, img.w >> 1, y);
    if (c.some((v) => v < 250)) {
      return c;
    }
  }
  return [255, 255, 255];
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(join(dir, "sub"), { recursive: true });
  const errors: string[] = [];
  const check = (what: string, head: string, attrs: string, want: Rgb) => {
    const got = blockColor(dir, head, attrs);
    if (got.some((v, i) => Math.abs(v - want[i]!) > 6)) {
      errors.push(`${what}: got ${got}, want ${want}`);
    }
  };

  const bg = (color: string) => `style="background-color:${color}"`;
  const red: Rgb = [255, 0, 0];
  const white: Rgb = [255, 255, 255];
  check("rgba alpha 1", "", bg("rgba(255,0,0,1)"), red);
  check("rgba alpha 100%", "", bg("rgba(255,0,0,100%)"), red);
  check("rgba alpha 0.5", "", bg("rgba(255,0,0,0.5)"), [255, 127, 127]);
  check("rgba alpha 0", "", bg("rgba(255,0,0,0)"), white);

  const css = (file: string, text: string) => writeFileSync(join(dir, file), text);
  const link = (file: string) => `<link rel="stylesheet" type="text/css" href="${file}"/>`;
  const a = `class="a"`;
  css("red.css", ".a { background-color: #ff0000; }");
  css("url.css", `@charset "utf-8"; /* c */ @import url("red.css");\n.b { color: blue; }`);
  check("@import url()", link("url.css"), a, red);
  css("bare.css", "@import url( red.css ) screen;");
  check("@import url() without quotes", link("bare.css"), a, red);
  css("sub/up.css", "@import '../red.css';");
  css("nested.css", '@import "sub/up.css";');
  check("nested @import, relative to each sheet", link("nested.css"), a, red);
  css("override.css", '@import "red.css"; .a { background-color: #0000ff; }');
  check("the importing sheet wins", link("override.css"), a, [0, 0, 255]);
  css("print.css", '@import "red.css" print;');
  check("@import for print", link("print.css"), a, white);
  css("loop1.css", '@import "loop2.css"; @import "loop1.css";');
  css("loop2.css", '@import "loop1.css"; @import "missing.css"; @import "red.css";');
  check("sheets that import each other", link("loop1.css"), a, red);
  check("@import in <style>", `<style>@import "red.css";</style>`, a, red);

  if (errors.length > 0) {
    throw new Error(`${name}:\n${errors.join("\n")}`);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
