// The host of PdfPreview.dll can unload it as soon as the last thumbnail is
// done. A comic book is still unpacking its next page on a thread then, which
// crashed the host: the thread has to keep the DLL loaded until it exits.
//
// Run: bun tests/preview-dll-unload.ts [--no-build]
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join } from "node:path";
import { IS_WIN } from "./host.ts";
import { compileC, hasMsvc } from "./msvc.ts";
import { EXE_FROM_ARGV, makeZip, ROOT, USE_NG, runStandalone } from "./util.ts";

const CBX_CLSID = "{C29D3E2B-8FF6-4033-A4E8-54221D859D74}";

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
    const result = Bun.spawnSync([host, join(dirname(exe), "PdfPreview.dll"), CBX_CLSID, cbz, "3"], {
      cwd,
      timeout: 60000,
    });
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
