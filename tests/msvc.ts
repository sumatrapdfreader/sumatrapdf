// Compile small C helpers with MSVC from tests. `cl` is only on PATH in a
// developer prompt, so locate vcvarsall.bat and run cl through it.

import { spawnSync, type SpawnSyncReturns } from "node:child_process";
import { existsSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { envBeforeVcvars } from "../cmd/helper/ng-toolchain.ts";
import { ROOT, tmpPath } from "./util.ts";

// vcvarsall.bat of the latest Visual Studio with the C++ tools, or "" if none
export function vcvarsPath(): string {
  const vswhere = join(
    process.env["ProgramFiles(x86)"] ?? "C:\\Program Files (x86)",
    "Microsoft Visual Studio",
    "Installer",
    "vswhere.exe",
  );
  if (!existsSync(vswhere)) {
    return "";
  }
  const found = spawnSync(
    vswhere,
    ["-latest", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
    { encoding: "utf8" },
  );
  const root = found.stdout.trim();
  if (found.status !== 0 || !root) {
    return "";
  }
  const bat = join(root, "VC", "Auxiliary", "Build", "vcvarsall.bat");
  return existsSync(bat) ? bat : "";
}

// whether compileC() can work here
export function hasMsvc(): boolean {
  return vcvarsPath() !== "";
}

// compiles one C file into exe (x64, static CRT). Throws if MSVC is missing or
// the compile fails; check hasMsvc() first to skip instead.
export function compileC(src: string, exe: string, name: string): void {
  const vcvars = vcvarsPath();
  if (!vcvars) {
    throw new Error(`${name}: vcvarsall.bat is not installed`);
  }
  const obj = exe.replace(/\.exe$/i, "") + ".obj";
  const r = runCl(vcvars, "x64", `/nologo /MT "${src}" /Fe"${exe}" /Fo"${obj}"`, name);
  if (r.status !== 0) {
    throw new Error(`${name}: cl failed (${r.status})\n${r.stdout}\n${r.stderr}`);
  }
}

// runs `cl <clArgs>` for arch in a vcvars environment; name keys the temp .bat
export function runCl(vcvars: string, arch: "x64" | "x86", clArgs: string, name: string): SpawnSyncReturns<string> {
  const bat = tmpPath(`${name}-${arch}.bat`);
  writeFileSync(
    bat,
    [
      `@echo off`,
      `call "${vcvars}" ${arch} >nul`,
      `if errorlevel 1 exit /b 1`,
      `cl ${clArgs}`,
      `exit /b %ERRORLEVEL%`,
      ``,
    ].join("\r\n"),
  );
  return spawnSync("cmd.exe", ["/d", "/c", bat], { cwd: ROOT, encoding: "utf8", env: envBeforeVcvars() });
}
