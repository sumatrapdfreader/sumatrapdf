// Run: bun tests/thumbnail-exe-lock.ts [--no-build]
import { copyFileSync, mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join } from "node:path";
import { IS_WIN } from "./host.ts";
import { compileC, hasMsvc } from "./msvc.ts";
import { EXE_FROM_ARGV, ROOT, USE_NG, runStandalone } from "./util.ts";

export async function testit(): Promise<void> {
  // The runner stages the reader without PdfPreview.dll. Use the original build directory.
  const exe = EXE_FROM_ARGV || process.env.SUMATRA_TEST_EXE || join(ROOT, "out", "dbg64", "SumatraPDF.exe");
  if (!IS_WIN || USE_NG || basename(exe).toLowerCase() === "sumatrapdf-static.exe") {
    console.log("SKIP thumbnail-exe-lock: requires the Windows build with PdfPreview.dll");
    return;
  }
  if (!hasMsvc()) {
    console.log("SKIP thumbnail-exe-lock: install the Visual Studio C++ tools to build the COM host");
    return;
  }

  // The host must stay alive through both replacement checks. A separate process
  // lets us remove the copies even if the old DLL leaks its EXE mapping.
  const cwd = mkdtempSync(join(tmpdir(), "thumbnail-exe-lock-"));
  try {
    const host = join(cwd, "host.exe");
    compileC(join(import.meta.dir, "thumbnail-exe-lock.cpp"), host, "thumbnail-exe-lock");
    copyFileSync(exe, join(cwd, "SumatraPDF.exe"));
    for (const file of ["PdfPreview.dll", "libsumatrapdf.dll"]) {
      copyFileSync(join(dirname(exe), file), join(cwd, file));
    }
    const result = Bun.spawnSync([host, join(ROOT, "docs", "test", "links.pdf")], { cwd, timeout: 60000 });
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
