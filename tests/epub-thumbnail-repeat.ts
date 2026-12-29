// PdfPreview.dll makes thumbnails of several ebooks in one process, one after
// another. Releasing the last one shuts GDI+ down; the next must not use a font
// cached before that, which crashed the process Windows makes thumbnails in.
//
// Run: bun tests/epub-thumbnail-repeat.ts [--no-build]
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join } from "node:path";
import { IS_WIN } from "./host.ts";
import { compileC, hasMsvc } from "./msvc.ts";
import { EXE_FROM_ARGV, ROOT, USE_NG, runStandalone } from "./util.ts";

export async function testit(): Promise<void> {
  // The runner stages the reader without PdfPreview.dll. Use the original build directory.
  const exe = EXE_FROM_ARGV || process.env.SUMATRA_TEST_EXE || join(ROOT, "out", "dbg64", "SumatraPDF.exe");
  if (!IS_WIN || USE_NG || basename(exe).toLowerCase() === "sumatrapdf-static.exe") {
    console.log("SKIP epub-thumbnail-repeat: requires the Windows build with PdfPreview.dll");
    return;
  }
  if (!hasMsvc()) {
    console.log("SKIP epub-thumbnail-repeat: install the Visual Studio C++ tools to build the COM host");
    return;
  }

  const cwd = mkdtempSync(join(tmpdir(), "epub-thumbnail-repeat-"));
  try {
    const host = join(cwd, "host.exe");
    compileC(join(import.meta.dir, "epub-thumbnail-repeat.cpp"), host, "epub-thumbnail-repeat");
    const args = [join(dirname(exe), "PdfPreview.dll"), join(ROOT, "docs", "test", "test.epub"), "20"];
    const result = Bun.spawnSync([host, ...args], { cwd, timeout: 60000 });
    if (result.exitCode !== 0) {
      throw new Error(`Thumbnail host failed (${result.exitCode}): ${result.stderr.toString()}`);
    }
  } finally {
    rmSync(cwd, { recursive: true, force: true, maxRetries: 3 });
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
