// A running elevated viewer must not prevent a normal viewer from becoming
// the reuse target, or cause the same session to be restored twice (#6819).
// Run: bun tests/issue-6819.ts [--no-build]

import { dlopen, ptr } from "bun:ffi";
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { IS_WIN } from "./host.ts";
import { EXE, ROOT, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, waitForExit } from "./win-automation.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const dir = tmpPath("issue-6819");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const args = ["-appdata", dir];
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const kernel = dlopen("kernel32.dll", {
    CreateFileMappingW: { args: ["i64", "ptr", "u32", "u32", "u32", "ptr"], returns: "ptr" },
    OpenFileMappingW: { args: ["u32", "i32", "ptr"], returns: "ptr" },
    CloseHandle: { args: ["ptr"], returns: "i32" },
  }).symbols;
  const key = (resolve(EXE) + "|" + resolve(dir)).toLowerCase();
  const hash = Bun.hash.murmur32v2(Buffer.from(key), 5381).toString(16).padStart(8, "0");
  const name = (level: string) => Buffer.from(`SumatraPDF-${hash}-${level}\0`, "utf16le");
  function registered(level: string): boolean {
    const handle = kernel.OpenFileMappingW(4 /* FILE_MAP_READ */, 0, ptr(name(level)));
    if (!handle) return false;
    kernel.CloseHandle(handle);
    return true;
  }

  async function launch() {
    writeFileSync(
      join(dir, "SumatraPDF-settings.txt"),
      "CheckForUpdates = false\nNoHomeTab = true\nReuseInstance = true\nRestoreSession = true\n" +
        `SessionData [\n  [\n    TabStates [\n      [\n        FilePath = ${pdf}\n      ]\n    ]\n  ]\n]\n`,
    );
    return launchControlled([...args, join(ROOT, "tests", "issue-1189.pdf")], { saveSettings: true });
  }

  // Verify that the session normally restores and detect our elevation.
  const probe = await launch();
  let other: string;
  try {
    await probe.client.waitForRenderIdle();
    if ((await probe.client.selectTab()).count !== 2) throw new Error("expected saved and requested documents");
    const normal = registered("normal");
    if (normal === registered("elevated")) throw new Error("expected exactly one reuse target");
    other = normal ? "elevated" : "normal";
  } finally {
    await killAndWait(probe.proc);
  }

  // Simulate the other viewer's registration without prompting for UAC.
  let mapping = kernel.CreateFileMappingW(-1n, null, 4 /* PAGE_READWRITE */, 0, 4, ptr(name(other)));
  if (!mapping) throw new Error("could not simulate other registration");
  let viewer: Awaited<ReturnType<typeof launch>> | undefined;
  try {
    viewer = await launch();
    const { client } = viewer;
    await client.waitForRenderIdle();
    if ((await client.selectTab()).count !== 1) throw new Error("restored the other viewer's session");
    async function openFile(file: string, count: number) {
      const child = Bun.spawn([EXE, ...args, file], { stdout: "ignore", stderr: "ignore" });
      if (!(await waitForExit(child, 5000))) {
        await killAndWait(child);
        throw new Error("file opened in a separate process");
      }
      await client.waitForRenderIdle();
      if ((await client.selectTab()).count !== count) throw new Error("file did not reach reuse target");
    }
    await openFile(join(ROOT, "tests", "issue-2423.pdf"), 2);
    kernel.CloseHandle(mapping);
    mapping = null;
    await openFile(pdf, 3);
  } finally {
    if (mapping) kernel.CloseHandle(mapping);
    if (viewer) await killAndWait(viewer.proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
