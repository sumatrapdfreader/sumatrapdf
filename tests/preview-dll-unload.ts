// The host of PdfPreview.dll can unload it as soon as the last thumbnail is
// done. A comic book is still unpacking its next page on a thread then, which
// crashed the host: the thread has to keep the DLL loaded until it exits.
// Unloading also has to free the fonts and other caches of the DLL.
//
// Run: bun tests/preview-dll-unload.ts [--no-build]
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join } from "node:path";
import { IS_WIN } from "./host.ts";
import { compileC, hasMsvc } from "./msvc.ts";
import { EXE_FROM_ARGV, makeZip, ROOT, USE_NG, runStandalone } from "./util.ts";

const CBX_CLSID = "{C29D3E2B-8FF6-4033-A4E8-54221D859D74}";
const EPUB_CLSID = "{80C4E4B1-2B0F-40D5-95AF-BE7B57FEA4F9}";
const FB2_CLSID = "{D5878036-E863-403E-A62C-7B9C7453336A}";

function makeBmp(dx: number, dy: number): Buffer {
  const stride = (dx * 3 + 3) & ~3;
  const b = Buffer.alloc(54 + stride * dy, 0x90);
  b.fill(0, 0, 54);
  b.write("BM");
  b.writeUInt32LE(b.length, 2);
  b.writeUInt32LE(54, 10);
  b.writeUInt32LE(40, 14);
  b.writeInt32LE(dx, 18);
  b.writeInt32LE(dy, 22);
  b.writeUInt16LE(1, 26);
  b.writeUInt16LE(24, 28);
  return b;
}

export async function testit(): Promise<void> {
  // The runner stages the reader without PdfPreview.dll. Use the original build directory.
  const exe = EXE_FROM_ARGV || process.env.SUMATRA_TEST_EXE || join(ROOT, "out", "dbg64", "SumatraPDF.exe");
  if (!IS_WIN || USE_NG || basename(exe).toLowerCase() === "sumatrapdf-static.exe") {
    console.log("SKIP preview-dll-unload: requires the Windows build with PdfPreview.dll");
    return;
  }
  if (!hasMsvc()) {
    console.log("SKIP preview-dll-unload: install the Visual Studio C++ tools to build the COM host");
    return;
  }

  const cwd = mkdtempSync(join(tmpdir(), "preview-dll-unload-"));
  try {
    const host = join(cwd, "host.exe");
    compileC(join(import.meta.dir, "preview-dll-unload.cpp"), host, "preview-dll-unload");
    // the second page is big, so unpacking it outlasts the first one's thumbnail
    const cbz = join(cwd, "comic.cbz");
    writeFileSync(
      cbz,
      makeZip([
        { name: "p1.bmp", data: makeBmp(60, 80) },
        { name: "p2.bmp", data: makeBmp(8000, 6000) },
      ]),
    );
    const dll = join(dirname(exe), "PdfPreview.dll");
    const runs: [string, string, string][] = [
      [CBX_CLSID, cbz, "3"],
      [EPUB_CLSID, join(ROOT, "docs", "test", "test.epub"), "20"],
      [FB2_CLSID, join(ROOT, "tests", "issue-5792.fb2"), "20"],
    ];
    for (const [clsid, file, count] of runs) {
      const result = Bun.spawnSync([host, dll, clsid, file, count], { cwd, timeout: 60000 });
      if (result.exitCode !== 0) {
        throw new Error(
          `Thumbnail host failed for ${basename(file)} (${result.exitCode}): ${result.stderr.toString()}`,
        );
      }
    }
  } finally {
    rmSync(cwd, { recursive: true, force: true, maxRetries: 3 });
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
