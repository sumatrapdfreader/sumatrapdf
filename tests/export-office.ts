// Run: bun tests/export-office.ts [--no-build] [-ng]
// Use the Pages field in each app's export dialog, then check the Office XML or structured JSON.
import { strict as assert } from "node:assert";
import { existsSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { gridPage, pdfOf } from "./cli-markdown-cases.ts";
import { ControlCommand } from "./control.ts";
import { cmdId, EXE, pollUntil, readZip, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, pressEnter, sendCommand, waitToolWindow } from "./win-automation.ts";
import { enumChildWindows, getClassName, getControlText, sendText } from "./winapi.ts";

async function exportPage(pdf: string, app: "Word" | "Excel" | "Json" | "MarkdownArchive") {
  const cmd = "CmdExport" + app;
  const ext = app === "MarkdownArchive" ? ".mdz" : app === "Word" ? ".docx" : app === "Json" ? ".json" : ".xlsx";
  const dest = pdf.slice(0, -4) + ext;
  const { proc, client, frame } = await launchControlled([pdf]);
  try {
    await client.waitForRenderIdle();
    for (const surface of ["menu", "palette"]) {
      const result = await client.request(ControlCommand.TestCommandVisibility, [cmd, surface]);
      assert.match(String(result[1]), /vis=show/, cmd + " " + surface);
    }
    sendCommand(frame, cmdId(cmd));
    if (USE_NG) {
      const tool = "pdfexport" + app.toLowerCase();
      await pollUntil(
        async () => String((await client.request(ControlCommand.TestToolWindow, ["layout", tool]))[1]),
        (layout) => layout.includes("label='Export'"),
        { error: (layout) => cmd + " did not open: " + layout },
      );
      await client.request(ControlCommand.TestToolWindow, ["input", tool, "char", "2".charCodeAt(0), 0, 0, 0]);
      await client.request(ControlCommand.TestToolWindow, ["input", tool, "key", 13, 0, 0, 0]);
    } else {
      const dlg = await waitToolWindow(client, proc.pid!, "pdftool", {
        title:
          app === "MarkdownArchive"
            ? "Export as Markdown Archive"
            : app === "Json"
              ? "Export as Structured JSON"
              : "Export to " + app,
      });
      assert.ok(dlg, cmd);
      const edits: number[] = [];
      enumChildWindows(dlg, (hwnd) => {
        if (getClassName(hwnd) === "Edit") edits.push(hwnd);
        return true;
      });
      assert.ok(
        edits.some((h) => getControlText(h) === dest),
        dest,
      );
      const pages = edits.find((h) => getControlText(h) === "1-2");
      assert.ok(pages, "expected both pages by default");
      sendText(pages, "2");
      await pressEnter(pages);
    }
    await pollUntil(
      () =>
        existsSync(dest) &&
        (app === "Json"
          ? readFileSync(dest, "utf8").trimEnd().endsWith("}")
          : readFileSync(dest).includes(Buffer.from([0x50, 0x4b, 5, 6]))),
      (ok) => ok,
      { timeoutMs: 15000, error: () => cmd + " did not write " + dest },
    );
  } finally {
    client.close();
    await killAndWait(proc);
  }
  if (app === "Json") return readFileSync(dest, "utf8");
  const part =
    app === "MarkdownArchive" ? "document.md" : app === "Word" ? "word/document.xml" : "xl/worksheets/sheet1.xml";
  const xml = readZip(readFileSync(dest)).find((entry) => entry.name === part);
  assert.ok(xml, part);
  return new TextDecoder().decode(xml.data);
}

export async function testit(): Promise<void> {
  const dir = mkdtempSync(tmpPath("export-office-"));
  const pdf = join(dir, "prices.pdf");
  const source = pdfOf([gridPage().replace("Apple", "Skipped"), gridPage().replace("Kiwi|Gold", "=A1&B2")]);
  writeFileSync(pdf, source, "latin1");
  for (const app of ["Word", "Excel"] as const) {
    const xml = await exportPage(pdf, app);
    assert.ok(xml.includes("Apple") && !xml.includes("Skipped"), app + " page selection");
    if (app === "Excel") {
      assert.ok(xml.includes("=A1&amp;B2") && !xml.includes("<f>"), "cell text must stay literal");
    }
    assert.equal(readFileSync(pdf, "latin1"), source);
  }
  const md = await exportPage(pdf, "MarkdownArchive");
  assert.ok(md.includes("Apple") && !md.includes("Skipped"), "Markdown archive page selection");
  const flow = JSON.parse(await exportPage(pdf, "Json"));
  assert.equal(flow.schema, "sumatra.flow/1");
  assert.equal(flow.first_page, 2);
  assert.equal(flow.page_count, 1);
  assert.equal(flow.blocks[0].kind, "page");
  assert.equal(flow.blocks[0].label, "2");
  const table = flow.blocks.find((block: { kind: string }) => block.kind === "table");
  assert.equal(table.region.page, 2);
  assert.ok(table.rows.flat().includes("Apple"));
  assert.ok(table.rows.flat().includes("=A1&B2"));
  assert.ok(!JSON.stringify(flow).includes("Skipped"));
  const doc = join(dir, "text.pdf");
  writeFileSync(
    doc,
    pdfOf([
      'BT /F2 24 Tf 30 700 Td (Heading) Tj ET\nBT /F3 11 Tf 30 600 Td (Quoted "text" in a longer paragraph.) Tj ET',
      "BT /F1 11 Tf 30 500 Td (- Apples) Tj 0 -14 Td (- Pears) Tj ET",
      "q 100 0 0 100 50 30 cm BI /W 24 /H 24 /BPC 8 /CS /G ID " + "x".repeat(576) + " EI Q",
      "BT /F1 11 Tf 30 500 Td (Water is H) Tj /F1 6 Tf -2 Ts (2) Tj 0 Ts /F1 11 Tf (O) Tj /F1 6 Tf 4 Ts (1) Tj ET",
      "",
    ]),
    "latin1",
  );
  const json = join(dir, "text.json");
  const run = Bun.spawnSync([EXE, "cli", "export", doc, "--to", "json", "-o", json, "--json"]);
  assert.equal(run.exitCode, 0, run.stderr.toString() + run.stdout.toString());
  const blocks = JSON.parse(readFileSync(json, "utf8")).blocks;
  assert.equal(blocks[1].kind, "heading");
  assert.ok(blocks[1].spans[0].bold);
  assert.ok(blocks[2].spans[0].italic);
  assert.equal(blocks[2].text, 'Quoted "text" in a longer paragraph.');
  assert.equal(blocks[2].source[0].rects[0].length, 4);
  assert.equal(blocks.find((b: { kind: string }) => b.kind === "list").items[0].spans[0].text, "- Apples");
  assert.deepEqual(blocks.find((b: { kind: string }) => b.kind === "figure").region, {
    page: 3,
    rect: [50, 662, 150, 762],
  });
  type Span = { text: string; sub?: boolean; sup?: boolean };
  const spans: Span[] = blocks.flatMap((block: { spans?: Span[] }) => block.spans ?? []);
  assert.ok(spans.some((s) => s.sub && s.text === "2"));
  assert.ok(spans.some((s) => s.sup && s.text === "1"));
  assert.equal(blocks.at(-1).empty, true);
  const plain = join(dir, "plain.pdf");
  writeFileSync(plain, pdfOf(["BT /F1 14 Tf 50 700 Td (No tables) Tj ET"]), "latin1");
  const empty = join(dir, "empty.xlsx");
  const result = Bun.spawnSync([EXE, "cli", "export", plain, "-o", empty]);
  assert.match(result.stderr.toString(), /no tables found/);
  assert.ok(!existsSync(empty));
}

if (import.meta.main) {
  await runStandalone(testit);
}
