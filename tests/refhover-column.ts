// A citation whose entry sits in the right column of a 2-column page: when a
// justified left-column line ends close to the gutter and sits nearer to the
// link's dest point than the "[n]" label line, the popup used to crop the
// left column (the anchor slipped past the destX tolerance and the line run
// bridged the narrow gutter).

import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control";
import { assemblePdf, EXE, pollUntil, runStandalone, tmpPath } from "./util";

// Page 1: a "[2]" citation marker linking to the entry. Page 2: left column
// with a filler line whose tail "aaaaaaa" ends ~3pt before the right column;
// right column with bracket entries at x=303.6. The dest y lands on the left
// tail's line, 3-4pt above the "[2]" label.
function makePdf(): string {
  const content1 =
    "BT /F1 10 Tf 72 706 Td ([2]) Tj ET\n" + "BT /F1 10 Tf 92 706 Td (citation marker on page one) Tj ET";
  const lines = [
    // left column body
    "BT /F1 10 Tf 50 542 Td (Left column body line one with example text) Tj ET",
    "BT /F1 10 Tf 50 530 Td (left column body line two with more words) Tj ET",
    // the line level with the dest point; its tail ends just before the gutter
    "BT /F1 10 Tf 50 518 Td (left column line whose justified tail ends) Tj ET",
    "BT /F1 10 Tf 262 518 Td (aaaaaaa) Tj ET",
    "BT /F1 10 Tf 50 506 Td (left column body line below the tail line) Tj ET",
    "BT /F1 10 Tf 50 494 Td (left column body closing line of the block) Tj ET",
    // right column: the bibliography
    "BT /F1 10 Tf 303.6 545 Td ([1] First entry text in the column) Tj ET",
    "BT /F1 10 Tf 303.6 515 Td ([2] Second entry about something) Tj ET",
    "BT /F1 10 Tf 315 503 Td (with a continuation line below it) Tj ET",
    "BT /F1 10 Tf 303.6 479 Td ([3] Third entry text goes here) Tj ET",
  ];
  const content2 = lines.join("\n");
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> " +
      "/Contents 6 0 R /Annots [8 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 7 0 R >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${content1.length} >>\nstream\n${content1}\nendstream`,
    `<< /Length ${content2.length} >>\nstream\n${content2}\nendstream`,
    "<< /Type /Annot /Subtype /Link /Rect [72 704 88 716] /Border [0 0 0] /Dest [4 0 R /XYZ 303.61 526 0] >>",
  ]);
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("refhover-column.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await client.setNotificationsEnabled(false);

      // hover the marker (page coords, top-down: y = 792 - 716 + 6)
      const res = await client.request(ControlCommand.TestRefHover, ["showat", 80, 82, 1]);
      if (res[0] !== 0) {
        throw new Error(`refhover-column: could not show the popup: ${res[1]}`);
      }
      const raw = await pollUntil(
        async () => String((await client.request(ControlCommand.TestRefHover, []))[1]),
        (state) => state.includes("visible=1"),
      );
      const page = +(/ page=(-?\d+)/.exec(raw)?.[1] ?? -1);
      const x = +(/ x=(-?\d+)/.exec(raw)?.[1] ?? -1);
      if (page !== 2) {
        throw new Error(`refhover-column: preview is not on the dest page: ${raw}`);
      }
      // the entry is in the right column (x ~ 297); the bug cropped the left
      // column (x ~ 30)
      if (x < 250) {
        throw new Error(`refhover-column: popup crops the wrong column: ${raw}`);
      }
    },
    [pdf],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
