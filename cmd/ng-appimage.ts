// Builds the ng release and packs it as an AppImage: one file that runs on
// any distribution and replaces itself with the next version (see
// src/ng/UpdateSelf_linux.cpp). Built like the .tar.xz: libstdc++ and libgcc
// linked statically, on the oldest supported glibc (Ubuntu 22.04); the GUI
// libraries stay the system's.
//
//   bun cmd/ng-appimage.ts [-rev <n>] [-clean] [-no-build]
//
// Output, in out/<linux out dir>/rel/:
//   SumatraPDF-<ver>-x86_64.AppImage            the app
//   SumatraPDF-<ver>-x86_64.debug               its symbols, for crash reports
//
// appimagetool and the runtime it prepends are pinned and checked by sha256.
// appimagetool is itself an AppImage: APPIMAGE_EXTRACT_AND_RUN lets it run
// without FUSE, which a container doesn't have.

import {
  chmodSync,
  copyFileSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  rmSync,
  symlinkSync,
} from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import {
  buildRelease,
  binName,
  pkgUsage,
  printSizes,
  run,
  runPkgMain,
  stageUsr,
  type PkgOptions,
} from "./helper/ng-linux-pkg";
import { maxRev, ngVersion } from "./helper/ng-version";
import { root } from "./helper/ng-compile";

const tools = {
  appimagetool: {
    url: "https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage",
    sha256: "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0",
  },
  runtime: {
    url: "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64",
    sha256: "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d",
  },
};

function sha256Of(path: string): string {
  return new Bun.CryptoHasher("sha256").update(readFileSync(path)).digest("hex");
}

// downloads a pinned tool into dir once; throws when its sha256 is not the pinned one
async function fetchTool(dir: string, name: string, t: { url: string; sha256: string }): Promise<string> {
  const path = join(dir, name);
  if (!existsSync(path) || sha256Of(path) !== t.sha256) {
    console.log(`> download ${t.url}`);
    const rsp = await fetch(t.url);
    if (!rsp.ok) throw new Error(`${t.url}: HTTP ${rsp.status}`);
    await Bun.write(path, rsp);
    const got = sha256Of(path);
    if (got !== t.sha256) {
      rmSync(path, { force: true });
      throw new Error(`${t.url}: sha256 is ${got}, expected ${t.sha256}`);
    }
  }
  chmodSync(path, 0o755);
  return path;
}

async function main(opts: PkgOptions): Promise<void> {
  const arch = run(["uname", "-m"]).trim();
  if (arch !== "x86_64") throw new Error(`AppImages are built for x86_64 only, this is ${arch}`);
  // appimagetool runs `file` on the AppDir and quits without it; say so before
  // the build, not after it
  if (!Bun.which("file")) throw new Error("appimagetool needs the `file` command: install the file package");
  const { out, exe } = await buildRelease(opts, true);
  const ver = ngVersion(opts.rev).ver;
  const stem = `SumatraPDF-${ver}-${arch}`;
  const appImage = join(out, `${stem}.AppImage`);
  const debug = join(out, `${stem}.debug`);

  const toolsDir = join(root, "out", "appimage-tools");
  mkdirSync(toolsDir, { recursive: true });
  const appimagetool = await fetchTool(toolsDir, "appimagetool-x86_64.AppImage", tools.appimagetool);
  const runtime = await fetchTool(toolsDir, "runtime-x86_64", tools.runtime);

  const tmp = mkdtempSync(join(tmpdir(), "sumatrapdf-appimage-"));
  try {
    const appDir = join(tmp, "SumatraPDF.AppDir");
    mkdirSync(appDir);
    stageUsr(exe, appDir, debug, "appimage");
    // what appimagetool wants at the top: the entry point, the .desktop file
    // and its icon. The app finds package.txt next to usr/bin, so AppRun is
    // a link, not a wrapper
    symlinkSync(`usr/bin/${binName}`, join(appDir, "AppRun"));
    copyFileSync(join(appDir, "usr/share/applications/sumatrapdf.desktop"), join(appDir, "sumatrapdf.desktop"));
    copyFileSync(join(appDir, "usr/share/icons/hicolor/256x256/apps/sumatrapdf.png"), join(appDir, "sumatrapdf.png"));
    symlinkSync("sumatrapdf.png", join(appDir, ".DirIcon"));

    rmSync(appImage, { force: true });
    console.log(`> ${appimagetool} --runtime-file ${runtime} ${appDir} ${appImage}`);
    const p = Bun.spawnSync([appimagetool, "--no-appstream", "--runtime-file", runtime, appDir, appImage], {
      env: { ...process.env, ARCH: arch, APPIMAGE_EXTRACT_AND_RUN: "1" },
      cwd: tmp,
      stdout: "inherit",
      stderr: "inherit",
    });
    if (p.exitCode !== 0) throw new Error(`appimagetool failed with exit code ${p.exitCode}`);
    chmodSync(appImage, 0o755);
  } finally {
    rmSync(tmp, { recursive: true, force: true });
  }
  printSizes([appImage, debug]);
}

const usage = pkgUsage("ng-appimage.ts", "Builds the ng release and packs it as an AppImage.");
await runPkgMain("ng-appimage", usage, main, maxRev);
