// Select by current grid position after reordering, then export only that selection.
import { readFileSync, writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { assemblePdf, EXE, extractPageText, runStandalone, tmpPath } from "./util.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const source = tmpPath("issue-6624.pdf");
  const dest = tmpPath("issue-6624-selected.pdf");
  const objects = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 4 /Kids [4 0 R 6 0 R 8 0 R 10 0 R] >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
  ];
  for (let i = 1; i <= 4; i++) {
    const stream = `BT /F1 20 Tf 20 60 Td (Page ${i}) Tj ET`;
    objects.push(
      `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Resources << /Font << /F1 3 0 R >> >> /Contents ${i * 2 + 3} 0 R >>`,
      `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`,
    );
  }
  writeFileSync(source, assemblePdf(objects), "latin1");
  const before = readFileSync(source);

  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      const merge = async (action: string, arg = "", n = 0) =>
        String((await client.request(ControlCommand.TestMergePdf, [action, arg, n]))[1]);
      await merge("open");
      await merge("move", "3", 0);
      await merge("remove", "1");
      const selected = await merge("selectrange", "1-3");
      if (!selected.includes("items=0:4s,0:1rs,0:2s,0:3")) {
        throw new Error(`Expected the first three thumbnails to be selected after reordering: ${selected}`);
      }
      const invalid = await merge("selectrange", "2-99");
      if (!invalid.includes("selected=0") || !invalid.includes("items=0:4s,0:1rs,0:2s,0:3")) {
        throw new Error(`An invalid range should leave selection alone: ${invalid}`);
      }
      if ((await merge("saveselected", source)) !== "OK saved=0") throw new Error("The source must not be overwritten");
      if ((await merge("saveselected", dest)) !== "OK saved=1") throw new Error("Could not save selected pages");
      const after = await merge("");
      if (!after.includes("items=0:4s,0:1rs,0:2s,0:3")) throw new Error(`Export changed the arrangement: ${after}`);
    },
    [source],
  );

  const text = extractPageText(dest)
    .match(/Page \d/g)
    ?.join(", ");
  if (text !== "Page 4, Page 2") throw new Error(`Expected selected pages in grid order, got ${text}`);
  if (!before.equals(readFileSync(source))) throw new Error("Export modified the source PDF");
}

if (import.meta.main) {
  await runStandalone(testit);
}
