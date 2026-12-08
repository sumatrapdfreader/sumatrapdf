// jbig2_image_resize() must reject a height whose buffer size wraps.
// Compiles the vendored decoder; does not build SumatraPDF.

import { spawnSync } from "node:child_process";
import { mkdirSync } from "node:fs";
import { join } from "node:path";
import { runCl, vcvarsPath } from "./msvc.ts";
import { ROOT, runStandalone, tmpPath } from "./util.ts";

function compileAndRun(vcvars: string, arch: "x64" | "x86"): void {
  const out = tmpPath(`jbig2-resize-${arch}.exe`);
  const objDir = tmpPath(`jbig2-resize-${arch}`);
  const src = join(ROOT, "tests", "jbig2-resize-overflow.c");
  const dec = join(ROOT, "ext", "a-jbig2dec", "jbig2dec.c");
  const inc = join(ROOT, "ext", "a-jbig2dec");
  mkdirSync(objDir, { recursive: true });
  // /Fo takes a directory. A trailing backslash would escape the closing quote.
  const built = runCl(
    vcvars,
    arch,
    `/nologo /O1 /D_CRT_SECURE_NO_WARNINGS /DHAVE_STRING_H=1 /DJBIG_NO_MEMENTO /wd4018 /wd4100 /wd4146 /wd4244 /wd4267 /wd4456 /wd4701 /I"${inc}" /Fo"${objDir}/" /Fe"${out}" "${src}" "${dec}"`,
    "jbig2-resize",
  );
  if (built.status !== 0) {
    throw new Error(`cl ${arch} failed (${built.status})\n${built.stdout}\n${built.stderr}`);
  }
  const ran = spawnSync(out, [], { encoding: "utf8" });
  if (ran.status !== 0) {
    throw new Error(`${arch}: ${ran.stdout}${ran.stderr}`);
  }
}

export async function testit(): Promise<void> {
  const vcvars = vcvarsPath();
  if (!vcvars) {
    console.log("jbig2 resize: skip, vcvarsall.bat is not installed");
    return;
  }
  compileAndRun(vcvars, "x64");
  compileAndRun(vcvars, "x86");
}

if (import.meta.main) {
  await runStandalone(testit);
}
