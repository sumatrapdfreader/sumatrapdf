// "Remove PDF Permissions..." writes a copy of a PDF without the restrictions
// its owner password sets (no printing, copying etc.). It's offered only for a
// PDF that has some.
//
// Run: bun tests/pdf-remove-permissions.ts [--no-build] [-ng]

import { existsSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { cmdId, EXE, makeTopBottomPdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";
import { runToolDialog, type Tool } from "./pdf-tools-unsaved-annots.ts";

const name = "pdf-remove-permissions";
const kOwner = "owner";
const kUser = "user";
const tool: Tool = {
  cmd: "CmdPdfRemovePermissions",
  title: "Remove PDF Permissions",
  ngName: "pdfremovepermissions",
};

function clean(args: string[]): void {
  const p = Bun.spawnSync([EXE, "clean", ...args]);
  if (p.exitCode !== 0) {
    throw new Error(`${name}: clean ${args.join(" ")} failed: ${p.stderr.toString()}`);
  }
}

async function visibility(client: ControlClient, cmd: string): Promise<string> {
  const raw = String((await client.request(ControlCommand.TestCommandVisibility, [cmd, "menu"]))[1] ?? "");
  return /vis=(\w+)/.exec(raw)?.[1] ?? raw;
}

// opens src and checks which commands it offers; runs the tool if it has restrictions
async function check(dir: string, src: string, launchArgs: string[], wantDecrypt: string, wantRemove: string) {
  const { proc, client, frame } = await launchControlled([...launchArgs, src]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    const got = `${await visibility(client, "CmdPdfDecrypt")} ${await visibility(client, tool.cmd)}`;
    if (got !== `${wantDecrypt} ${wantRemove}`) {
      throw new Error(`${name}: ${src}: decrypt, remove = ${got}, want ${wantDecrypt} ${wantRemove}`);
    }
    if (wantRemove !== "show") {
      return;
    }
    const before = new Set(readdirSync(dir));
    sendCommand(frame, cmdId(tool.cmd));
    await runToolDialog(proc.pid!, client, tool);
    const out = await pollUntil(
      () => readdirSync(dir).find((f) => !before.has(f) && f.endsWith(".pdf")),
      (f) => !!f && existsSync(join(dir, f)) && readFileSync(join(dir, f), "latin1").includes("%%EOF"),
      { timeoutMs: 30000 * SLOW_BUILD_FACTOR, error: () => `${name}: no output in ${dir}` },
    );
    if (/\/Encrypt\b/.test(readFileSync(join(dir, out!), "latin1"))) {
      throw new Error(`${name}: ${out} is still encrypted`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const plain = join(dir, "plain.pdf");
  const restricted = join(dir, "restricted.pdf");
  const both = join(dir, "both.pdf");
  const passwordOnly = join(dir, "password-only.pdf");
  writeFileSync(plain, makeTopBottomPdf(2));
  clean(["-E", "aes-256", "-O", kOwner, "-P", "0", plain, restricted]);
  clean(["-E", "aes-256", "-U", kUser, "-O", kOwner, "-P", "0", plain, both]);
  clean(["-E", "aes-256", "-U", kUser, "-O", kOwner, "-P", "-1", plain, passwordOnly]);

  await check(dir, plain, [], "hide", "hide");
  await check(dir, passwordOnly, ["-pwd", kUser], "show", "hide");
  await check(dir, restricted, [], "show", "show");
  await check(dir, both, ["-pwd", kUser], "show", "show");
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
