// Lint: repo conventions that used to be prose in agents.md.
//
// Each check prints what to do when it fails, so the rule lives here and not in
// instructions. Allowlists hold violations that predate a check; don't add to
// them without a reason.
//
// Run standalone: bun tests/lint-repo-rules.ts  (also runs in run-almost-all.ts)

import { createHash } from "node:crypto";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";

const root = join(import.meta.dir, "..");

function read(rel: string): string {
  return readFileSync(join(root, rel), "utf-8");
}

function gitFiles(...patterns: string[]): string[] {
  const r = Bun.spawnSync(["git", "ls-files", "--", ...patterns], { cwd: root });
  return r.stdout.toString().split("\n").filter(Boolean);
}

function includesOf(text: string): string[] {
  return [...text.matchAll(/^\s*#\s*include\s+["<]([^">]+)[">]/gm)].map((m) => m[1]!);
}

// STL headers; src/ uses the types in src/base/ instead
const stlHeaders = new Set([
  "vector",
  "string",
  "string_view",
  "map",
  "unordered_map",
  "set",
  "unordered_set",
  "memory",
  "algorithm",
  "functional",
  "list",
  "deque",
  "optional",
  "variant",
  "sstream",
  "iostream",
  "fstream",
]);
const stlAllowed = new Set(["src/base/Base.h"]);

function checkCpp(out: string[]): void {
  for (const f of gitFiles("src/*.cpp", "src/*.c", "src/*.h")) {
    const text = read(f);
    const incs = includesOf(text);
    const isSource = !f.endsWith(".h");

    if (f.endsWith(".h") && /^\s*#\s*pragma\s+once/m.test(text)) {
      out.push(`${f}: #pragma once - use the include order instead (Base.h first, then base, project, own header)`);
    }
    if (/^\s*using\s+namespace\s+gpui\b/m.test(text)) {
      out.push(`${f}: 'using namespace gpui' - qualify with gp:: or gpc::`);
    }
    if (!stlAllowed.has(f)) {
      for (const inc of incs) {
        if (stlHeaders.has(inc)) {
          out.push(`${f}: #include <${inc}> - use src/base/ types instead of the STL`);
        }
      }
    }
    if (!isSource || incs.length === 0) {
      continue;
    }

    // The ng version takes the owning window before the title (#6811).
    if (/\bShowTextInWindow(?:Dialog)?\(\s*(?:(?:win|nullptr)\s*,\s*)?StrL\("[A-Za-z]/.test(text)) {
      out.push(`${f}: translate the ShowTextInWindow title with Tr()`);
    }
    if (f === "src/shared/RenderCache.cpp" && /->Create\(\s*StrL\("[A-Za-z]/.test(text)) {
      out.push(`${f}: translate the DebugTextWnd title with Tr()`);
    }

    const first = incs[0]!;
    if (incs.includes("gui/GpuiBridge.h") && first !== "gui/GpuiBridge.h") {
      out.push(`${f}: include gui/GpuiBridge.h first in files that use GPUI and base (first is ${first})`);
      continue;
    }
    if (incs.some((i) => i.startsWith("base/")) && first !== "base/Base.h" && first !== "gui/GpuiBridge.h") {
      out.push(`${f}: include base/Base.h first; other headers rely on it (first is ${first})`);
    }
  }
}

// shared files that only the original Windows app compiles
function isWinOnly(path: string): boolean {
  return /_win\.cpp$/.test(path);
}

function checkSharedRegistered(out: string[]): void {
  const ngShared = read("cmd/helper/ng-shared.ts");
  const ngTargets = read("cmd/helper/ng-targets.ts");
  for (const f of gitFiles("src/shared/*.cpp")) {
    if (f.split("/").length !== 3 || isWinOnly(f)) {
      continue;
    }
    const name = f.split("/").pop()!;
    if (!ngShared.includes(name)) {
      out.push(`${f}: not listed in cmd/helper/ng-shared.ts`);
    }
    if (!ngTargets.includes(name)) {
      out.push(`${f}: not listed in cmd/helper/ng-targets.ts`);
    }
  }
}

// Tests that are deliberately not in any suite, with the reason
const unregisteredTests: Record<string, string> = {
  "issue-6000": "toolbar tooltip needs a live pointer; see run-almost-all.ts header",
  "ai-chat": "calls a real AI provider",
  "ai-chat-replay": "debug helper for the chat webview",
  "wasm-font-download": "wasm build, run by hand",
  "issue-chm-lzx": "builds its own ASan exe",
  "custom-ai-no-model": "predates lint-repo-rules",
  "fit-width-percent-zoom-step": "predates lint-repo-rules",
  "issue-5064": "predates lint-repo-rules",
  "issue-5633": "needs a LaTeX install",
  "issue-5866": "predates lint-repo-rules",
  "restored-tab-close-toc": "predates lint-repo-rules",
};

// Tests whose shape predates the standalone runner
const noStandaloneRunner = new Set(["issue-chm-lzx"]);

// Fixtures named issue-<n>* that another test uses
const sharedFixtures = new Set(["issue-5702", "issue-5712", "issue-5846", "issue-6007"]);

const suiteFiles = ["tests/run-almost-all.ts", "tests/run-all.ts", "tests/run-pre-release.ts"];

function isTestScript(name: string, text: string): boolean {
  if (/^(run-|ad-hoc-|lint-)/.test(name)) {
    return false;
  }
  return /^issue-\d+$/.test(name) || /export\s+async\s+function\s+testit\s*\(/.test(text);
}

function checkTests(out: string[]): void {
  const suites = suiteFiles.map(read).join("\n");
  const dir = join(root, "tests");
  const names = readdirSync(dir);
  for (const file of names) {
    if (!file.endsWith(".ts")) {
      continue;
    }
    const name = file.slice(0, -3);
    const text = readFileSync(join(dir, file), "utf-8");
    if (!isTestScript(name, text)) {
      continue;
    }
    if (!/export\s+async\s+function\s+testit\s*\(\s*\)\s*:\s*Promise<void>/.test(text)) {
      out.push(`tests/${file}: export 'async function testit(): Promise<void>' and throw on failure`);
    }
    if (/^issue-\d+$/.test(name) && !noStandaloneRunner.has(name) && !/runStandalone\(\s*testit/.test(text)) {
      out.push(`tests/${file}: end with 'if (import.meta.main) { await runStandalone(testit); }' (tests/util.ts)`);
    }
    const ref = new RegExp(`["'\`/]${name.replace(/[-.]/g, "\\$&")}(\\.ts)?["'\`]`);
    if (!ref.test(suites) && !unregisteredTests[name]) {
      out.push(
        `tests/${file}: not registered - add it to tests/run-almost-all.ts (or slowTests in tests/run-all.ts if inherently slow; ` +
          `rename to ad-hoc-${name}.ts if it needs corpora, network or git)`,
      );
    }
  }

  for (const file of names) {
    const m = /^(issue-\d+)[.-]/.exec(file);
    if (!m || file.endsWith(".ts") || sharedFixtures.has(m[1]!)) {
      continue;
    }
    if (!existsSync(join(dir, `${m[1]}.ts`))) {
      out.push(`tests/${file}: fixture without tests/${m[1]}.ts - name fixtures after the test that uses them`);
    }
  }

  const almost = read("tests/run-almost-all.ts");
  const list = almost.slice(almost.indexOf("export const tests"));
  const firstEntry = /\[\s*"([^"]+)"/.exec(list);
  if (firstEntry?.[1] !== "issue-5978") {
    out.push(`tests/run-almost-all.ts: issue-5978 must stay the first test (found ${firstEntry?.[1]})`);
  }
}

function checkSettingsGolden(out: string[]): void {
  const path = "docs/test/SumatraPDF-settings.txt";
  const data = readFileSync(join(root, path));
  if (data[0] !== 0xef || data[1] !== 0xbb || data[2] !== 0xbf) {
    out.push(`${path}: lost its UTF-8 BOM`);
  }
  const text = data.toString("utf-8");
  if (/(^|[^\r])\n/.test(text)) {
    out.push(`${path}: has LF line endings; it must be CRLF`);
  }
}

// Command ids are persisted in user shortcuts: existing ids never change.
function checkCommandIds(out: string[]): void {
  const golden = read("tests/lint-repo-rules-command-ids.txt");
  const header = read("src/shared/Commands.h");
  const current = new Map<string, number>();
  for (const m of header.matchAll(/^\s*(Cmd\w+)\s*=\s*(\d+),/gm)) {
    current.set(m[1]!, parseInt(m[2]!, 10));
  }
  for (const line of golden.split("\n")) {
    const [name, id] = line.trim().split(/\s+/);
    if (!name || !id) {
      continue;
    }
    const now = current.get(name);
    if (now !== undefined && now !== parseInt(id, 10)) {
      out.push(
        `src/shared/Commands.h: ${name} moved from ${id} to ${now} - append new commands at the end of cmd/gen-commands.ts ` +
          `and keep removed ones as empty slots`,
      );
    }
  }
}

// ext/a-* are generated by cmd/amalgam.ts, which records their hashes
function checkAmalgams(out: string[]): void {
  const manifest = read("ext/a-checksums.txt");
  for (const line of manifest.split("\n")) {
    const [sha1, path] = line.trim().split(/\s+/);
    if (!sha1 || !path || sha1.startsWith("#")) {
      continue;
    }
    const full = join(root, path);
    if (!existsSync(full)) {
      out.push(`${path}: listed in ext/a-checksums.txt but missing - regenerate with bun cmd/amalgam.ts`);
      continue;
    }
    const actual = createHash("sha1").update(readFileSync(full)).digest("hex");
    if (actual !== sha1) {
      out.push(`${path}: hand-edited - change the rules in cmd/amalgam.ts and regenerate with bun cmd/amalgam.ts`);
    }
  }
}

// cmd/gen-flags.ts: [EnumName, cli-name, ...]
function flagNames(): string[] {
  const src = read("cmd/gen-flags.ts");
  const start = src.indexOf("const args = [");
  const body = src.slice(start, src.indexOf("];", start));
  return [...body.matchAll(/"\w+",\s*"([^"]+)"/g)].map((m) => m[1]!);
}

// Ablation evals showed agents add flags without parse tests and log secret flag values.
function checkFlags(out: string[]): void {
  const names = flagNames();
  const unitTests = gitFiles("*_ut.cpp").map(read).join("\n");
  const allowed = new Set(
    read("tests/lint-repo-rules-untested-flags.txt")
      .split("\n")
      .map((l) => l.trim())
      .filter((l) => l && !l.startsWith("#")),
  );
  const logRedaction = read("src/shared/SumatraLog.cpp");
  for (const name of names) {
    const tested = [`"-${name}"`, `-${name} `, `-${name}"`].some((s) => unitTests.includes(s));
    if (!tested && !allowed.has(name)) {
      out.push(`cmd/gen-flags.ts: -${name} has no unit test - parse it in src/shared/tests/SumatraCommon_ut.cpp`);
    }
    if (/key|secret|token|password/i.test(name) && !logRedaction.includes(name)) {
      out.push(
        `cmd/gen-flags.ts: -${name} carries a secret - redact it in CommandLineForLog (src/shared/SumatraLog.cpp)`,
      );
    }
  }
}

export async function testit(): Promise<void> {
  const out: string[] = [];
  checkFlags(out);
  checkCpp(out);
  checkSharedRegistered(out);
  checkTests(out);
  checkSettingsGolden(out);
  checkCommandIds(out);
  checkAmalgams(out);
  if (out.length > 0) {
    throw new Error(`repo rule violations:\n${out.join("\n")}`);
  }
  console.log("PASS: repo rules");
}

if (import.meta.main) {
  // pure static lint - no app build needed
  try {
    await testit();
  } catch (e) {
    console.error(`❌ ${(e as Error)?.message ?? e}`);
    process.exit(1);
  }
}
