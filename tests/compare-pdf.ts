// Compare PDF versions, including inserted and removed pages, and export a revision overlay.
// Run: bun tests/compare-pdf.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { copyFileSync, existsSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { USE_NG, assemblePdf, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { canvasBox, clickAt, findCanvas, findChildByClass, killAndWait, launchControlled } from "./win-automation.ts";

function makePdf(path: string, pages: string[]) {
  const kids = pages.map((_, i) => `${4 + 2 * i} 0 R`).join(" ");
  const objects = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count ${pages.length} /Kids [${kids}] /MediaBox [0 0 400 500] >>`,
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
  ];
  for (const [i, text] of pages.entries()) {
    const data = text.startsWith("#")
      ? `0 g 50 360 110 40 re f ${text.slice(1)} 210 60 60 re f\n`
      : `BT /F1 18 Tf 50 360 Td (${text}) Tj ET\n`;
    objects.push(
      `<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 3 0 R >> >> /Contents ${5 + 2 * i} 0 R >>`,
      `<< /Length ${data.length} >>\nstream\n${data}endstream`,
    );
  }
  writeFileSync(path, assemblePdf(objects), "latin1");
}

export async function testit(): Promise<void> {
  const dir = tmpPath("compare-pdf");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const old = join(dir, "original.pdf"),
    revised = join(dir, "revision.pdf"),
    output = join(dir, "overlay.pdf");
  makePdf(old, ["#95", "The old contract", "Unchanged A", "Unchanged B", "Removed sheet", "Last sheet"]);
  makePdf(revised, ["#175", "The new contract", "Unchanged A", "Inserted drawing", "Unchanged B", "Last sheet"]);
  const { client, frame, proc } = await launchControlled(["-appdata", dir, old]);
  try {
    await client.waitForRenderIdle();
    async function invoke(cmd: string) {
      const [code, msg] = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
      assert.equal(code, 0, cmd + " " + msg);
      await client.waitForRenderIdle();
    }
    async function state() {
      const [code, msg] = await client.request(ControlCommand.TestSplitView, ["compare"]);
      assert.equal(code, 0, String(msg));
      return String(msg).trim();
    }
    const check = (s: string) =>
      pollUntil(
        () => state(),
        (v) => v.includes(s),
        { error: (v) => "expected " + s + ", got " + v },
      );
    await invoke("CmdZoomFitPageAndSinglePage");
    await client.request(ControlCommand.TestOpenFileNames, [revised]);
    await invoke("CmdCompareWithFile");
    const result = await check("index=1 before=1 after=1");
    assert.match(result, /changes=5 /);
    await invoke("CmdGoToLastPage");
    async function pages() {
      return String((await client.request(ControlCommand.TestSplitView, []))[1]);
    }
    await pollUntil(pages, (s) => s.startsWith("6 6 "), { error: (s) => "last page: " + s });
    await invoke("CmdGoToPrevPage");
    await invoke("CmdGoToPrevPage");
    await pollUntil(pages, (s) => s.startsWith("4 5 "), { error: (s) => "paired page: " + s });
    await invoke("CmdGoToFirstPage");
    await pollUntil(pages, (s) => s.startsWith("1 1 "), { error: (s) => "first page: " + s });
    await invoke("CmdRevisionOverlay");
    await check("preview=1");
    await client.request(ControlCommand.TestSaveFileName, [output]);
    await invoke("CmdSaveOverlay");
    await pollUntil(() => existsSync(output), Boolean, { error: "missing overlay export" });
    await check("saving=0");
    async function colors(page: number, file = output) {
      const [code, msg] = await client.request(ControlCommand.TestRenderPageColors, [file, page, 100]);
      assert.equal(code, 0, String(msg));
      const data = String(msg);
      assert.match(data, /pages=7 /);
      return {
        red: Number(/red=(\d+)/.exec(data)?.[1]),
        blue: Number(/blue=(\d+)/.exec(data)?.[1]),
        black: Number(/darkLeft=(\d+)/.exec(data)?.[1]),
      };
    }
    const drawing = await colors(1);
    assert.ok(drawing.red > 3000 && drawing.blue > 3000 && drawing.black > 4000, JSON.stringify(drawing));
    const inserted = await colors(4);
    assert.ok(inserted.blue > 50 && inserted.red === 0, JSON.stringify(inserted));
    const removed = await colors(6);
    assert.ok(removed.red > 50 && removed.blue === 0, JSON.stringify(removed));
    await invoke("CmdDecreaseOverlayOpacity");
    await check("opacity=90");
    await invoke("CmdIncreaseOverlayOpacity");
    await check("opacity=100");
    await invoke("CmdAlignOverlay");
    const canvas = findCanvas(frame);
    const other = USE_NG ? frame : findChildByClass(frame, "SUMATRA_PDF_SPLIT");
    const box = await canvasBox(client, canvas);
    for (const offset of [-50, 50]) {
      const x = box.x + Math.floor(box.w / 2) + offset;
      const y = box.y + Math.floor(box.h / 2);
      await clickAt(canvas, x, y, 100);
      await clickAt(other, x + 10 + (USE_NG ? box.w + 7 : 7), y, 100);
    }
    await check("aligned=1");
    const aligned = join(dir, "aligned.pdf");
    await client.request(ControlCommand.TestSaveFileName, [aligned]);
    await invoke("CmdSaveOverlay");
    await pollUntil(() => existsSync(aligned), Boolean, { error: "missing aligned export" });
    await check("saving=0");
    // Translating the revision should expose colored strips on the previously identical rectangle.
    const shifted = await colors(1, aligned);
    assert.ok(shifted.black < drawing.black && shifted.blue > drawing.blue, JSON.stringify(shifted));
    await invoke("CmdResetOverlay");
    await check("aligned=0");
    await invoke("CmdRevisionOverlay");
    await check("overlay=0");
    const count = Number(/changes=(\d+)/.exec(result)?.[1]);
    assert.ok(count >= 4 && count < 10, String(count));
    const pairs = new Set<string>();
    for (let i = 1; i <= count; i++) {
      const status = await check("index=" + i + " ");
      pairs.add(/before=\d+ after=\d+/.exec(status)![0]);
      await invoke("CmdNextPdfChange");
    }
    assert.deepEqual([...pairs], ["before=1 after=1", "before=2 after=2", "before=0 after=4", "before=5 after=0"]);
    await check("index=1 ");
    await invoke("CmdPrevPdfChange");
    await check("before=5 after=0");
    await invoke("CmdCloseComparison");
    await check("closed");
    await invoke("CmdComparePdfs");
    await check("changes=5 ");
    await invoke("CmdClose");
    await check("closed");
    const copy = join(dir, "copy.pdf");
    copyFileSync(revised, copy);
    await client.request(ControlCommand.TestOpenFileNames, [copy]);
    await invoke("CmdCompareWithFile");
    await check("changes=0 ");
    await invoke("CmdCloseComparison");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}
if (import.meta.main) await runStandalone(testit);
