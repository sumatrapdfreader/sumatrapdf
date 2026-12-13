// Checks a commit message against the repo's commit conventions.
//
//   bun cmd/lint-commit-msg.ts            check HEAD
//   bun cmd/lint-commit-msg.ts <rev>      check a commit
//   bun cmd/lint-commit-msg.ts -file <f>  check a message file (e.g. from a commit-msg hook)

import { existsSync, readFileSync } from "node:fs";

const maxSubject = 72;
const maxBody = 72;

export function lintCommitMsg(msg: string): string[] {
  const lines = msg
    .replace(/\r\n/g, "\n")
    .split("\n")
    .filter((l) => !l.startsWith("#"));
  while (lines.length > 0 && lines[lines.length - 1]!.trim() === "") {
    lines.pop();
  }
  const errs: string[] = [];
  const subject = lines[0] ?? "";
  if (subject.length === 0) {
    return ["empty subject"];
  }
  if (subject.length > maxSubject) {
    errs.push(`subject is ${subject.length} chars; aim for 50, max ${maxSubject}`);
  }
  if (!/^[A-Z]/.test(subject)) {
    errs.push("subject must start with a capital letter (imperative mood: 'Fix', 'Add')");
  }
  if (/\.$/.test(subject)) {
    errs.push("subject must not end with a period");
  }
  const fixes = /\bfix(es|ed) #\d+/i.exec(subject);
  if (fixes && !/ \(fix(es|ed) #\d+\)$/.test(subject)) {
    errs.push("an issue fix subject ends with '(fixed #<number>)'");
  }
  if (lines.length > 1 && lines[1]!.trim() !== "") {
    errs.push("second line must be blank");
  }
  for (const [i, line] of lines.slice(2).entries()) {
    if (line.length > maxBody && !/https?:\/\//.test(line) && !line.startsWith("prompt:")) {
      errs.push(`line ${i + 3} is ${line.length} chars; wrap the body at ${maxBody}`);
    }
  }
  const aiAssisted = lines.some((l) => /^Co-Authored-By: .*(Claude|Codex|Copilot|Gemini)/i.test(l));
  const prompts = lines.filter((l) => l.startsWith("prompt: "));
  if (aiAssisted && prompts.length !== 1) {
    errs.push("AI-assisted commit: add exactly one 'prompt: <the substantive request>' line");
  }
  return errs;
}

function readMessage(args: string[]): string {
  if (args[0] === "-file") {
    return readFileSync(args[1]!, "utf-8");
  }
  if (args[0] && existsSync(args[0])) {
    return readFileSync(args[0], "utf-8");
  }
  const rev = args[0] ?? "HEAD";
  const r = Bun.spawnSync(["git", "log", "-1", "--format=%B", rev]);
  if (r.exitCode !== 0) {
    throw new Error(`git log ${rev} failed: ${r.stderr.toString()}`);
  }
  return r.stdout.toString();
}

if (import.meta.main) {
  const errs = lintCommitMsg(readMessage(process.argv.slice(2)));
  if (errs.length > 0) {
    console.error(`commit message:\n  ${errs.join("\n  ")}`);
    process.exit(1);
  }
  console.log("commit message OK");
}
