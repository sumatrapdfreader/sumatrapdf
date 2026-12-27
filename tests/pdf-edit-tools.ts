// PDF editing tools in both desktop viewers.
import assert from "node:assert/strict";
import { writeFileSync, readFileSync } from "node:fs";
import { ControlCommand as C } from "./control.ts";
import { assemblePdf, extractPageText, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { closeToolWindow, killAndWait, launchControlled, waitForExit, waitToolWindow } from "./win-automation.ts";

function makeTestDocument() {
  const objs = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 5 /Kids [4 0 R 6 0 R 8 0 R 10 0 R 12 0 R] >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
  ];
  for (let i = 1; i <= 5; i++) {
    const samples =
      i === 5
        ? [
            "Contact: test+tag@example.org.",
            "Phone: +1 \\(415\\) 555-0123",
            "IBAN: DE89370400440532013000",
            "Invalid: DE88370400440532013000",
            "Card: 4111-1111-1111-1111",
            "Invalid: 4111-1111-1111-1112",
          ]
        : [];
    const text =
      "BT /F1 14 Tf 50 700 Td (Sheet" +
      i +
      " Draft Draft) Tj 0 -35 Td (DRAFT Drafting) Tj" +
      samples.map((s) => " 0 -25 Td (" + s + ") Tj").join("") +
      " ET\n";
    objs.push(
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] " +
        (i === 1 ? "/Annots [14 0 R 15 0 R]" : "") +
        " /Contents " +
        (3 + 2 * i) +
        " 0 R /Resources << /Font << /F1 3 0 R >> >> >>",
      "<< /Length " + text.length + " >>\nstream\n" + text + "endstream",
    );
  }
  objs.push(
    "<< /Type /Annot /Subtype /Square /P 4 0 R /Rect [45 600 95 660] /C [1 0 0] /CA 0.6 /T (Zoe) /Contents (Check <1> & other) >>",
    "<< /Type /Annot /Subtype /Text /P 4 0 R /Rect [45 560 65 580] /T (Alice) /Contents (Second note) >>",
  );
  return Buffer.from(assemblePdf(objs), "latin1");
}

export async function testit(): Promise<void> {
  const file = tmpPath("pdf-edit-tools.pdf");
  writeFileSync(file, makeTestDocument());
  const dir = writeAppdata("pdf-edit-tools", "CheckForUpdates = false\n");
  const { client, proc } = await launchControlled(["-appdata", dir, file], { saveSettings: true });
  try {
    await client.waitForRenderIdle();
    async function tool(name: string, fields: (string | number)[], out = "", action = "") {
      const [code, msg] = await client.request(C.TestContentEdit, [
        "pdf-tool",
        "Cmd" + name,
        fields.join("\t"),
        out,
        action,
      ]);
      assert.equal(code, 0, String(msg));
      return String(msg);
    }
    async function command(name: string) {
      const [code, msg] = await client.request(C.TestInvokeCommand, ["Cmd" + name]);
      assert.equal(code, 0, String(msg));
      await Bun.sleep(140);
    }
    async function page(n: number) {
      return String((await client.request(C.TestContentEdit, ["list", String(n)]))[1]);
    }
    const original = await page(1);
    assert.match(original, /Draft Draft/);
    const single = ["Draft", "Final", "1-2", 3, 0];
    assert.match(await tool("FindReplace", single, "", "next"), /1 of 4/);
    assert.match(await tool("FindReplace", single), /Replacements: 1/);
    assert.match(await page(1), /Final Draft/);
    await command("Undo");
    assert.equal(await page(1), original);
    assert.match(await tool("FindReplace", ["Draft", "Final", "1-2", 2, 1]), /Replacements: 6/);
    assert.match(await page(2), /Final Final/);
    assert.match(await page(2), /Final Drafting/);
    assert.doesNotMatch(await page(3), /Final/);
    await command("Undo");
    assert.equal(await page(1), original);
    assert.doesNotMatch(await page(2), /Final/);
    for (const mode of [4, 5, 6, 7]) {
      assert.match(await tool("FindRedact", ["", "5", mode, 2]), /text: 1$/);
      assert.match(await tool("FindRedact", ["ignored", "5", mode, 0], "", "next"), /1 of 1, page 5/);
      assert.match(await tool("FindRedact", ["", "5", mode, 1]), /marks added: 1/);
      await command("Undo");
    }
    const interleaved = tmpPath("duplex.pdf");
    await tool("PdfInterleave", ["1-5", 0, 1], interleaved);
    assert.deepEqual(extractPageText(interleaved).match(/Sheet\d/g), [
      "Sheet1",
      "Sheet5",
      "Sheet2",
      "Sheet4",
      "Sheet3",
    ]);
    const deinterleaved = tmpPath("fronts.pdf");
    await tool("PdfInterleave", ["2-5", 1, 0], deinterleaved);
    assert.deepEqual(extractPageText(deinterleaved).match(/Sheet\d/g), [
      "Sheet1",
      "Sheet2",
      "Sheet4",
      "Sheet3",
      "Sheet5",
    ]);
    assert.match(await tool("FindRedact", ["Draft", "1-2", 3, 1]), /marks added: 4/);
    assert.match(await tool("FindRedact", ["Draft", "1-2", 3, 2]), /text: 4/);
    await command("ApplyRedactions");
    assert.match(await tool("FindRedact", ["Draft", "1-2", 3, 2]), /text: 0/);
    assert.match(await tool("FindRedact", ["Draft", "3", 3, 2]), /text: 2/);
    async function review(status = "") {
      const [code, msg] = await client.request(C.TestContentEdit, ["review", "1", "0", status]);
      assert.equal(code, 0, String(msg));
      return String(msg);
    }
    async function report(ext: string) {
      const dest = tmpPath("report." + ext);
      const [code, msg] = await client.request(C.TestContentEdit, ["export-review", dest]);
      assert.equal(code, 0, String(msg));
      return ext === "pdf" ? extractPageText(dest) : readFileSync(dest, "utf8");
    }
    assert.match(await review("1"), /Accepted/);
    await command("Undo");
    assert.match(await review(), /Unreviewed/);
    await command("Redo");
    assert.match(await review(), /Accepted/);
    await tool("SaveAnnotationPreset", ["Reviewer"]);
    assert.match(await tool("UseAnnotationPreset", [0]), /CmdCreateAnnotSquare.*#ff0000.*opacity=60/i);
    await tool("ReviewAnnotations", [2, 0, 0]);
    const csv = await report("csv");
    assert.ok(csv.includes("Alice") && csv.indexOf("Alice") < csv.indexOf("Zoe"), csv);
    assert.ok(csv.includes("Accepted"), csv);
    await tool("ReviewAnnotations", [0, 0, 2]);
    const summary = await report("pdf");
    assert.match(summary, /Accepted/);
    assert.match(summary, /Check <1> & other/);
    assert.doesNotMatch(summary, /Second note/);
    assert.deepEqual(readFileSync(file), makeTestDocument());
    await command("SaveAnnotations");
    await client.request(C.TestInvokeCommand, ["CmdExit"]);
    assert.ok(await waitForExit(proc), "could not close the saved PDF");
  } finally {
    client.close();
    await killAndWait(proc);
  }
  const reopened = await launchControlled(["-appdata", dir, file], { saveSettings: true });
  try {
    await reopened.client.waitForRenderIdle();
    const read = async (...args: string[]) => String((await reopened.client.request(C.TestContentEdit, args))[1]);
    assert.match(await read("review", "1", "0"), /Accepted/);
    assert.match(await read("pdf-tool", "CmdUseAnnotationPreset", "0"), /CmdCreateAnnotSquare.*#ff0000/i);
    assert.doesNotMatch(await read("list", "1"), /Draft Draft/);
    assert.match(await read("list", "3"), /Draft Draft/);
    // These dialogs start with a dropdown and have no text input to focus.
    for (const [cmd, title] of [
      ["CmdUseAnnotationPreset", "Use Annotation Preset"],
      ["CmdReviewAnnotations", "Review Annotations"],
    ] as const) {
      await reopened.client.request(C.TestInvokeCommand, [cmd]);
      const hwnd = await waitToolWindow(reopened.client, reopened.proc.pid!, "pdflayout", { title });
      assert.ok(hwnd, title);
      await closeToolWindow(reopened.client, "pdflayout", hwnd);
      await Bun.sleep(100);
    }
  } finally {
    reopened.client.close();
    await killAndWait(reopened.proc);
  }
}
if (import.meta.main) await runStandalone(testit);
