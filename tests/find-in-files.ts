// Exercise Find in Files in the running app with a directory tree of saved PDFs.
// Run: bun tests/find-in-files.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

function makePdf(path: string, text: string) {
  const stream = `BT /F1 14 Tf 50 700 Td (${text}) Tj ET\n`;
  writeFileSync(
    path,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] /MediaBox [0 0 612 792] >>",
      "<< /Type /Page /Parent 2 0 R >>",
      "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 5 0 R >> >> /Contents 6 0 R >>",
      "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
      `<< /Length ${stream.length} >>\nstream\n${stream}endstream`,
    ]),
    "latin1",
  );
}

export async function testit(): Promise<void> {
  const dir = tmpPath("find-in-files");
  rmSync(dir, { recursive: true, force: true });
  const sub = join(dir, "nested");
  mkdirSync(sub, { recursive: true });
  const source = join(dir, "test.pdf");
  const lazy = join(sub, "restored.pdf");
  const tab = (path: string) => `      [\n        FilePath = ${path}\n      ]`;
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    `UiLanguage = en
CheckForUpdates = false
RestoreSession = true
RememberOpenedFiles = true
UseTabs = true
LazyLoading = true
SessionData [
  [
    TabStates [
${tab(source)}
${tab(lazy)}
    ]
    TabIndex = 1
  ]
]
`,
  );
  makePdf(lazy, "Ticket A17");
  const other = join(sub, "test.PDF");
  makePdf(source, "Order 12 and order 13");
  makePdf(other, "Café Order 42");
  makePdf(join(dir, "ignore.txt"), "Order 98");
  writeFileSync(join(sub, "broken.pdf"), "not a PDF");
  const { proc, client } = await launchControlled(["-appdata", dir], { saveSettings: true });
  try {
    await client.waitForSessionRestored();
    await client.waitForRenderIdle();
    const [code, detail] = await client.request(ControlCommand.TestInvokeCommand, ["CmdFindInFiles"]);
    assert.equal(code, 0, String(detail));
    async function request(...args: (string | number)[]) {
      const [code, data] = await client.request(ControlCommand.TestFindInFiles, args);
      assert.equal(code, 0, String(data));
      return String(data);
    }
    async function search(term: string, options = "", folder = dir) {
      await request("start", term, folder, options);
      return pollUntil(
        () => request("state"),
        (s) => s.startsWith("running=0"),
        { error: (s) => s },
      );
    }

    assert.match(await search("Order"), /Matches: 2 +PDFs: 1/);
    assert.match(await search("Order", "case"), /Matches: 1 +PDFs: 1/);
    assert.match(await search("Order", "tabs"), /Matches: 2 +PDFs: 2/);
    assert.match(await search("[", "regex"), /Invalid regular expression/);
    assert.match(await search("^", "regex"), /Matches: 0/);
    assert.match(await search("Order", "", join(dir, "missing")), /existing folder/);
    assert.match(await search("Order .+"), /Matches: 0/);
    const results = await search("Order \\d+", "recursive regex");
    assert.match(results, /Matches: 3 +PDFs: 3 +Skipped: 1/);
    assert.ok(results.includes("Café Order 42"), results);
    const lines = results.split("\n");
    assert.equal(lines.filter((l) => l === source).length, 1, results);
    const index = lines.indexOf(other);
    assert.ok(index > 0, results);
    // The status line offsets the row index by one. The first hit follows its heading.
    assert.equal((await request("open", index)).trim(), `${other} 2 Order 42`);
    assert.match(await search("order", "tabs"), /Matches: 3 +PDFs: 3/);

    // Selecting a result in a lazy session tab must navigate after the load finishes.
    assert.match(await search("A17", "tabs"), /Matches: 1 +PDFs: 3/);
    await client.request(ControlCommand.TestLoadDelay, [200]);
    await request("open", 1);
    await pollUntil(
      async () => String((await client.request(ControlCommand.TestCurrentTab, []))[1]),
      (s) => s.startsWith(`path=${lazy} page=2`),
      { error: (s) => `lazy tab failed to navigate: ${s}` },
    );
    await client.request(ControlCommand.TestLoadDelay, [0]);
    await request("start", "order", dir, "recursive");
    await request("stop");
    assert.match(await search("42", "tabs"), /Matches: 1 +PDFs: 3/);
    console.log("find-in-files: OK");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
