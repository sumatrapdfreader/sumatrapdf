// A flush-left bibliography (no hanging indent, entries separated by extra
// leading): the entry's wrapped second line starts at the same x as its first
// line, which the sibling heuristic used to read as the next entry, cropping
// the popup to one line. A full-width previous line followed at the regular
// line pitch is a continuation; the real sibling below arrives with extra
// leading.

import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control";
import { assemblePdf, EXE, pollUntil, runStandalone, tmpPath } from "./util";

// Page 1: a plain-text "(Ruf et al., 2014)" citation, no link annotation.
// Page 2: flush-left entries at x=72; the Ruf entry wraps onto a second line
// at the in-entry pitch (14pt), the next entry follows with extra leading
// (19pt), like the real document this reproduces. With "tail", the line
// above the entry is the previous entry's short tail (< 30 glyphs): the
// surname matcher's line-prefix window used to run into the next line and
// anchor the popup on the tail. With "single", the Ruf entry is one full-width
// line: the next entry's wider leading must not pass for a wrap just because
// it is the first pitch below the entry.
type Kind = "wrap" | "tail" | "single";

function makePdf(kind: Kind): string {
  const shortTail = kind === "tail";
  const content1 = "BT /F1 10 Tf 72 700 Td (see \\(Ruf et al., 2014\\) for details on the comparison) Tj ET";
  const prevLine = shortTail
    ? "BT /F1 10 Tf 72 492 Td (lated fields, 251-276.) Tj ET"
    : "BT /F1 10 Tf 72 492 Td (Prev, P. \\(2007\\). Something short. LOG IN, 27, 36-44.) Tj ET";
  // the Ruf entry's line 1 runs to the column's right edge
  const rufLine1 =
    "BT /F1 10 Tf 72 474 Td " +
    "(Ruf, A., Muhling, A., & Hubwieser, P. \\(2014\\). Scratch vs. Karel: impact on learning outcomes and motiva-) Tj ET";
  const lines =
    kind === "single"
      ? [
          prevLine,
          rufLine1,
          // the next entry, after extra leading, wraps at the in-entry pitch
          "BT /F1 10 Tf 72 455 Td (Strecker, K. \\(2014\\): Kontextbezogene Aufgaben. LOG IN: Vol. 34,) Tj ET",
          "BT /F1 10 Tf 72 441 Td (No. 1, pp. 12-19.) Tj ET",
        ]
      : [
          prevLine,
          rufLine1,
          "BT /F1 10 Tf 72 460 Td " +
            "(tion. In Proceedings of the 9th Workshop in Primary and Secondary Computing Education \\(pp. 50-59\\).) Tj ET",
          "BT /F1 10 Tf 72 441 Td (Strecker, K. \\(2014\\): Kontextbezogene Aufgaben. LOG IN: Vol. 34, No. 1.) Tj ET",
        ];
  const content2 = lines.join("\n");
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 6 0 R >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 7 0 R >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${content1.length} >>\nstream\n${content1}\nendstream`,
    `<< /Length ${content2.length} >>\nstream\n${content2}\nendstream`,
  ]);
}

async function checkHover(kind: Kind): Promise<void> {
  const pdf = tmpPath(`refhover-flushleft-${kind}.pdf`);
  writeFileSync(pdf, makePdf(kind), "latin1");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await client.setNotificationsEnabled(false);

      // hover inside "Ruf" of the citation (page coords, top-down)
      const res = await client.request(ControlCommand.TestRefHover, ["showat", 103, 87, 1]);
      if (res[0] !== 0) {
        throw new Error(`refhover-flushleft: could not show the popup: ${res[1]}`);
      }
      const raw = await pollUntil(
        async () => String((await client.request(ControlCommand.TestRefHover, []))[1]),
        (state) => state.includes("visible=1"),
      );
      const page = +(/ page=(-?\d+)/.exec(raw)?.[1] ?? -1);
      const y = +(/ y=(-?\d+)/.exec(raw)?.[1] ?? -1);
      const h = +(/ h=(-?\d+)/.exec(raw)?.[1] ?? -1);
      const what = `refhover-flushleft (${kind})`;
      if (page !== 2) {
        throw new Error(`${what}: preview is not on the bibliography page: ${raw}`);
      }
      // The previous line (bottom ~302) stays out; with the short tail the
      // matcher used to anchor there (y ~ 287).
      if (y < 300) {
        throw new Error(`${what}: popup anchors on the previous entry's tail: ${raw}`);
      }
      if (kind === "single") {
        // Only the Ruf line (top ~311); the next entry (top ~330) stays out.
        if (y + h > 329) {
          throw new Error(`${what}: popup swallows the next entry: ${raw}`);
        }
        return;
      }
      // Both entry lines (tops ~311 and ~325, bottom ~334): the bug cropped
      // the box after line 1 (h ~ 21).
      if (h < 30) {
        throw new Error(`${what}: popup crops the entry's second line: ${raw}`);
      }
      // The next entry (top ~344) stays out.
      if (y + h > 343) {
        throw new Error(`${what}: popup swallows the next entry: ${raw}`);
      }
    },
    [pdf],
  );
}

export async function testit(): Promise<void> {
  await checkHover("wrap");
  await checkHover("tail");
  await checkHover("single");
}

if (import.meta.main) {
  await runStandalone(testit);
}
