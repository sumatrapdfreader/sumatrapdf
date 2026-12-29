// `SumatraPDF convert` (mupdf's muconvert): a -U stylesheet that can't be read
// must be reported, not abort the process with a crash dump
import { existsSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { EXE, runStandalone, tmpPath } from "./util.ts";

function run(args: string[]): { code: number; out: string } {
  const p = Bun.spawnSync([EXE, ...args]);
  return { code: p.exitCode ?? -1, out: p.stdout.toString() + p.stderr.toString() };
}

export async function testit(): Promise<void> {
  const dir = tmpPath("tool-convert");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const html = join(dir, "hello.html");
  writeFileSync(html, "<html><body><p>Hello</p></body></html>");
  const css = join(dir, "user.css");
  writeFileSync(css, "p { color: red }");

  const pdf = join(dir, "ok.pdf");
  const ok = run(["convert", "-U", css, "-o", pdf, html]);
  if (ok.code !== 0 || !existsSync(pdf)) {
    throw new Error(`tool-convert: convert -U failed (exit ${ok.code}):\n${ok.out}`);
  }

  const bad = run(["convert", "-U", join(dir, "missing.css"), "-o", join(dir, "bad.pdf"), html]);
  if (bad.code !== 1 || /uncaught error/.test(bad.out) || !bad.out.includes("missing.css")) {
    throw new Error(`tool-convert: a missing stylesheet was not reported (exit ${bad.code}):\n${bad.out}`);
  }

  console.log("tool-convert: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
