// A PDF footnote marker whose destination is broken: hyperref emits
// "Hfootnote.n" as page-1 /Fit in some LaTeX setups, so the hover popup used
// to show the title page. The popup now shows the footnote text found at the
// bottom of the marker's own page.
//
// A test's cursor can't hold a hover, so TestRefHover opens the popup.

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control";
import { assemblePdf, runStandalone, tmpPath } from "./util";
import { sleep } from "./winapi";
import { killAndWait, launchControlled } from "./win-automation";

// Page 1: the title page. Page 2: body text with a superscript footnote
// marker linking to a broken page-1 /Fit destination, and the footnote text
// at the page bottom.
function makePdf(): string {
  const content1 =
    "BT /F1 20 Tf 150 500 Td (A Grand Title On Page One) Tj ET\n" +
    "BT /F1 12 Tf 150 470 Td (With a subtitle line below it) Tj ET";
  const lines = [
    "BT /F1 10 Tf 72 700 Td (Body text referencing a repository) Tj ET",
    // the superscript marker right after the body text
    "BT /F1 7 Tf 276 704 Td (1) Tj ET",
    "BT /F1 10 Tf 72 686 Td (and more body text follows on this line) Tj ET",
    "BT /F1 10 Tf 72 672 Td (and another line of body text here too) Tj ET",
    // the footnote at the page bottom
    "BT /F1 8 Tf 72 100 Td (1 https://example.org/some-repository) Tj ET",
  ];
  const content2 = lines.join("\n");
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 6 0 R >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> " +
      "/Contents 7 0 R /Annots [8 0 R] >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${content1.length} >>\nstream\n${content1}\nendstream`,
    `<< /Length ${content2.length} >>\nstream\n${content2}\nendstream`,
    // the marker's link: a broken destination, page 1 with /Fit (no coords)
    "<< /Type /Annot /Subtype /Link /Rect [275 700 282 712] /Border [0 0 0] /Dest [3 0 R /Fit] >>",
  ]);
}

export async function testit(): Promise<void> {
  const dir = tmpPath("refhover-footnote");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "doc.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    ["UiLanguage = en", "CheckForUpdates = false", "RestoreSession = false", "CitationHoverDelay = 100", ""].join("\n"),
  );

  const { proc, client } = await launchControlled(["-appdata", dir, "-page", "2", pdf], { saveSettings: true });
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);

    // hover the marker (page coords of the link rect's center on page 2)
    const res = await client.request(ControlCommand.TestRefHover, ["showat", 278, 86, 2]);
    if (res[0] !== 0) {
      throw new Error(`refhover-footnote: could not show the popup: ${res[1]}`);
    }
    const deadline = Date.now() + 8000;
    let raw = "";
    for (;;) {
      raw = String((await client.request(ControlCommand.TestRefHover, []))[1] ?? "");
      if (/visible=1/.test(raw)) {
        break;
      }
      if (Date.now() > deadline) {
        throw new Error(`refhover-footnote: popup did not open: ${raw}`);
      }
      await sleep(50);
    }
    const page = +(/ page=(-?\d+)/.exec(raw)?.[1] ?? -1);
    const h = +(/ h=(-?\d+)/.exec(raw)?.[1] ?? -1);
    // broken build: popup shows page 1 (the title page); fixed: the footnote
    // line on the marker's own page 2
    if (page !== 2) {
      throw new Error(`refhover-footnote: popup shows page ${page}, not the marker's page: ${raw}`);
    }
    if (h <= 0 || h > 40) {
      throw new Error(`refhover-footnote: popup region is not the footnote line: ${raw}`);
    }
    console.log(`refhover-footnote: OK (${raw.trim()})`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
