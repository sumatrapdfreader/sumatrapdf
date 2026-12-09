// The Antigravity chat against a stand-in agy (tests/agy-provider.c), found via
// ANTIGRAVITY_CLI_PATH:
// - a new chat must not pass --conversation: agy only resumes with it, so a
//   made-up id failed with 'conversation "<id>" not found' (#6685)
// - the CLI gets NO_COLOR / AGY_CLI_DISABLE_AUTO_UPDATE and not CLAUDECODE
// - through an npm .cmd shim the prompt reaches agy verbatim instead of being
//   reinterpreted by cmd.exe (quotes, %VAR%, &)
import { mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { compileC, hasMsvc } from "./msvc.ts";
import { EXE, ROOT, runStandalone, tmpPath, writeAppdata } from "./util.ts";

// AIChatBackend::AntiGravity in src/shared/AIChatTypes.h
const kAntiGravity = 3;

// what npm's cmd-shim writes for a package whose bin is a native executable
const kShim = '@ECHO off\r\nSETLOCAL\r\n"%dp0%\\node_modules\\agy-mock\\bin\\agy.exe"   %*\r\n';

async function chat(exe: string, dir: string, prompt: string): Promise<string> {
  const appdata = writeAppdata("agy-provider-settings", "");
  let text = "";
  await withControlledSumatra(
    EXE,
    async (client) => {
      const res = await client.request(ControlCommand.TestAIChat, [kAntiGravity, join(dir, "document.pdf"), prompt]);
      text = `exit=${res[0]}\n${res[1]}`;
    },
    ["-appdata", appdata],
    { env: { ...process.env, ANTIGRAVITY_CLI_PATH: exe, CLAUDECODE: "1", NO_COLOR: "0" } },
  );
  return text;
}

export async function testit(): Promise<void> {
  if (process.platform !== "win32") return;
  if (!hasMsvc()) {
    console.log("Skipping agy mock test: vcvarsall.bat is not installed");
    return;
  }
  const dir = tmpPath("agy-provider");
  const binDir = join(dir, "node_modules", "agy-mock", "bin");
  mkdirSync(binDir, { recursive: true });
  const exe = join(binDir, "agy.exe");
  compileC(join(ROOT, "tests/agy-provider.c"), exe, "agy-provider");
  const shim = join(dir, "agy.cmd");
  writeFileSync(shim, kShim);

  const failures: string[] = [];
  const text = await chat(exe, dir, "tom tat");
  if (!text.startsWith("exit=0") || text.includes("not found")) failures.push(`new chat failed:\n${text}`);
  for (const want of ["NO_COLOR=1", "UPDATE=true", "CLAUDECODE=-", "reading the file: ", "\n\ntom tat"]) {
    if (!text.includes(want)) failures.push(`missing ${JSON.stringify(want)}:\n${text}`);
  }

  const tricky = 'say "hi" & echo %PATH% ^ 100% \\"x\\"';
  const viaShim = await chat(shim, dir, tricky);
  if (!viaShim.startsWith("exit=0") || !viaShim.includes(`\n\n${tricky}`)) {
    failures.push(`prompt changed going through the npm shim:\n${viaShim}`);
  }
  if (failures.length) throw new Error(failures.join("\n\n"));
  console.log("agy-provider: OK");
}

if (import.meta.main) await runStandalone(testit);
