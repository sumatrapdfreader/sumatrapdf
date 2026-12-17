// #6723: the home page list view cut off file sizes ("103.27...") and long
// page counts ("15914/..."): both columns had a fixed width.
//
// Run: bun tests/issue-6723.ts [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makeBlankPdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";

const name = "issue-6723";
const kFiles: { size: number; text: string; page: number; pages: number; progress: string }[] = [
  { size: 105751, text: "103.27 KB", page: 1, pages: 12, progress: "1/12" },
  { size: 1023 * 1024 + 512, text: "1,023.50 KB", page: 15914, pages: 57500, progress: "15914/57500" },
  { size: 1422000, text: "1.36 MB", page: 1, pages: 19325, progress: "1/19325" },
];

async function listRows(client: ControlClient): Promise<string> {
  const res = await client.request(ControlCommand.TestHomeListRows, []);
  return res[0] === 0 ? String(res[1] ?? "") : "";
}

export async function testit(): Promise<void> {
  if (USE_NG) {
    console.log(`${name}: skipped (ng sizes the texts by what they say)`);
    return;
  }
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const states = kFiles.map((f, i) => {
    const path = join(dir, `file${i}.pdf`);
    // padding after %%EOF is ignored
    writeFileSync(path, Buffer.concat([Buffer.from(makeBlankPdf(), "latin1")], f.size));
    return `\t[\n\t\tFilePath = ${path}\n\t\tOpenCount = 3\n\t\tPageNo = ${f.page}\n\t\tPageCount = ${f.pages}\n\t]\n`;
  });
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    `UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\nHomePageViewMode = list\n` +
      `ShowHomePageReadingProgress = true\nFileStates [\n${states.join("")}]\n`,
  );
  await withControlledSumatra(
    EXE,
    async (client) => {
      const out = await pollUntil(
        () => listRows(client),
        (s) => (s.match(/ size='[^']/g) ?? []).length === kFiles.length,
        { timeoutMs: 15000 * SLOW_BUILD_FACTOR, error: (s) => `${name}: the list was not drawn: ${s}` },
      );
      const lines = out.split("\n");
      kFiles.forEach((f, i) => {
        const at = lines.findIndex((l) => l.endsWith(`file${i}.pdf`));
        const row = lines[at] ?? "";
        // the separators are the user's locale's
        const text = /size='([^']*)'/.exec(row)?.[1] ?? "";
        if (text.replace(/\D/g, "") !== f.text.replace(/\D/g, "") || !row.includes(`progress='${f.progress}'`)) {
          throw new Error(`${name}: want '${f.text}' and '${f.progress}': ${row}`);
        }
        const over = /^over=(-?\d+),(-?\d+) /.exec(lines[at + 1] ?? "");
        if (!over) {
          throw new Error(`${name}: no widths for ${row}`);
        }
        if (+over[1]! > 0 || +over[2]! > 0) {
          throw new Error(`${name}: cut off by ${over[1]} px (size), ${over[2]} px (progress): ${row}`);
        }
      });
    },
    ["-appdata", dir],
  );
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
