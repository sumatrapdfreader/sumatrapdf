// Fails if code generators or formatters would change the tree.
//
// Runs the settings / commands / flags generators for both apps, then
// cmd/format.ts, then 'git diff'. Catches hand-edited generated code, generator
// inputs edited without regenerating, and unformatted sources.
//
//   bun cmd/check-clean.ts        generators + clang-format + prettier
//   bun cmd/check-clean.ts -gen   generators only (no clang-format needed)

import { $ } from "bun";

const generators = [
  "cmd/gen-flags.ts",
  "cmd/gen-commands.ts",
  "cmd/gen-settings.ts",
  "cmd/ng-gen-commands.ts",
  "cmd/ng-gen-settings.ts",
];

// path -> content hash of each modified or untracked file, so edits already in
// progress don't hide what the generators change
async function dirtyFiles(): Promise<Map<string, string>> {
  const out = await $`git status --porcelain`.text();
  const res = new Map<string, string>();
  for (const line of out.split("\n").filter(Boolean)) {
    const path = line.slice(3).trim();
    const file = Bun.file(path);
    const hash = (await file.exists()) ? Bun.hash(await file.arrayBuffer()).toString() : "deleted";
    res.set(path, hash);
  }
  return res;
}

async function main(): Promise<void> {
  const genOnly = process.argv.includes("-gen");
  const before = await dirtyFiles();

  for (const gen of generators) {
    await $`bun ${gen}`.quiet();
  }
  if (!genOnly) {
    await $`bun cmd/format.ts`.quiet();
  }

  const after = await dirtyFiles();
  const changed = [...after.keys()].filter((f) => before.get(f) !== after.get(f));
  if (changed.length === 0) {
    console.log("check-clean: generated code and formatting are up to date");
    return;
  }
  console.error("check-clean: these files changed; review and keep the changes:");
  for (const f of changed) {
    console.error(`  ${f}`);
  }
  console.error("Edit generator inputs (cmd/gen-*.ts, cmd/ng-gen-*.ts), never the generated blocks.");
  process.exit(1);
}

await main();
