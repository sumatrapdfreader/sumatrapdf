// #6643: a group name that starts with an emoji or symbol and a space shows
// only that icon (and the tab count) when collapsed; emoji keep their colors.
// Captures the window to <out dir> for a visual check.
//
// Run: bun tests/ad-hoc-issue-6643.ts <out dir>

import { copyFileSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ROOT, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { captureWindowToPng, sleep } from "./winapi.ts";

const outDir = process.argv[2] ?? tmpPath("issue-6643-out");
mkdirSync(outDir, { recursive: true });
const dir = tmpPath("issue-6643");
rmSync(dir, { recursive: true, force: true });
mkdirSync(join(dir, "docs"), { recursive: true });
const SRC_PDF = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
const names = ["a", "b", "c", "d", "e", "f", "g"];
const docs = names.map((n) => {
  const p = join(dir, "docs", `${n}.pdf`);
  copyFileSync(SRC_PDF, p);
  return p;
});

// [group key, name, color, collapsed] per doc
const groups: [number, string, string, boolean][] = [
  [1, "📚 Books", "#3f51b5", true],
  [1, "📚 Books", "#3f51b5", true],
  [2, "★ Todo", "#7cb342", true],
  [3, "👩‍💻 Code", "#795548", false],
  [4, "Work", "#d93025", true],
  [5, "🇵🇱 Polska", "#202124", false],
  [0, "", "", false],
];
const tabState = (p: string, g: (typeof groups)[number]) =>
  `\t\t\t[\n\t\t\t\tFilePath = ${p}\n` +
  (g[0]
    ? `\t\t\t\tGroup = ${g[0]}\n\t\t\t\tGroupName = ${g[1]}\n\t\t\t\tGroupColor = ${g[2]}\n\t\t\t\tGroupCollapsed = ${g[3]}\n`
    : "") +
  `\t\t\t]`;
writeFileSync(
  join(dir, "SumatraPDF-settings.txt"),
  `UiLanguage = en\nCheckForUpdates = false\nRestoreSession = true\nRememberOpenedFiles = true\n` +
    `LazyLoading = false\nWindowState = 1\nWindowPos = 100 100 1400 700\nSessionData [\n\t[\n\t\tTabStates [\n` +
    docs.map((p, i) => tabState(p, groups[i]!)).join("\n") +
    `\n\t\t]\n\t\tTabIndex = 7\n\t]\n]\n`,
);

const { proc, client, frame } = await launchControlled(["-appdata", dir], { saveSettings: true });
try {
  await client.waitForSessionRestored();
  await sleep(1500);
  const out = join(outDir, "tabs.png");
  if (!captureWindowToPng(frame, out)) {
    throw new Error("capture failed");
  }
  console.log(out);
} finally {
  client.close();
  await killAndWait(proc);
}
