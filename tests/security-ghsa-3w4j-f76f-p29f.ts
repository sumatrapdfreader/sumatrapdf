// Regression test for GHSA-3w4j-f76f-p29f. The DVI engine runs dvipdfmx /
// dvips / Ghostscript. Looking them up must not search the current directory:
// started by double-clicking a document, that is the document's folder, and a
// dvipdfmx.exe planted next to a DVI file (named .pdf: the type comes from the
// content) would run as soon as the document opens. A relative %PATH% entry
// ("." here) is the current directory too.
//
// The planted files are not programs: if one is picked, launching it fails and
// the log names it. The log line "dvi: tools ..." says what was found.
//
// Run: bun tests/security-ghsa-3w4j-f76f-p29f.ts [--no-build]

import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { dviConverterAvailable, makeBlankDvi } from "./dvi-open.ts";
import { IS_WIN } from "./host.ts";
import { EXE, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { sleep } from "./winapi.ts";
import { killAndWait } from "./win-automation.ts";

const kPlanted = ["dvipdfmx.exe", "xdvipdfmx.exe", "dvips.exe", "gswin32c.exe", "gswin64c.exe"];

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    return;
  }
  const dir = tmpPath("ghsa-3w4j-f76f-p29f");
  rmSync(dir, { recursive: true, force: true });
  const docDir = join(dir, "doc");
  mkdirSync(docDir, { recursive: true });
  const doc = join(docDir, "paper.pdf");
  writeFileSync(doc, makeBlankDvi());
  for (const name of kPlanted) {
    writeFileSync(join(docDir, name), "planted: not a program");
  }
  const logPath = join(dir, "log.txt");

  // as a double-click starts it: the document's folder is the current directory
  const proc = Bun.spawn([EXE, "-for-testing", "-log-to-file", logPath, doc], {
    cwd: docDir,
    env: { ...process.env, PATH: `.;${process.env.PATH ?? ""}` },
    stdout: "ignore",
    stderr: "ignore",
  });
  let log = "";
  try {
    const deadline = Date.now() + 30000 * SLOW_BUILD_FACTOR;
    for (;;) {
      log = existsSync(logPath) ? readFileSync(logPath, "utf8") : "";
      // the old build has no "dvi: tools" line, only the failed launch
      if (/dvi: tools /.test(log) || log.includes(docDir)) {
        // give a planted converter time to be launched (and fail)
        await sleep(1500);
        log = readFileSync(logPath, "utf8");
        break;
      }
      if (proc.exitCode !== null || Date.now() > deadline) {
        break;
      }
      await sleep(100);
    }
  } finally {
    if (proc.exitCode === null) {
      await killAndWait(proc);
    }
  }

  for (const line of log.split(/\r?\n/)) {
    if (/^dvi: /.test(line) && line.toLowerCase().includes(docDir.toLowerCase())) {
      throw new Error(`ghsa-3w4j-f76f-p29f: a converter from the document's folder was picked:\n${line}`);
    }
  }
  const tools = /^dvi: tools .*$/m.exec(log)?.[0];
  if (!tools) {
    throw new Error(`ghsa-3w4j-f76f-p29f: the DVI engine never looked for its converters (log: ${logPath})`);
  }
  // a real converter on PATH is still found
  if (dviConverterAvailable() && /pdfmx='' dvips=''/.test(tools)) {
    throw new Error(`ghsa-3w4j-f76f-p29f: the installed converter was not found: ${tools}`);
  }
  rmSync(dir, { recursive: true, force: true });
}

if (import.meta.main) {
  await runStandalone(testit);
}
