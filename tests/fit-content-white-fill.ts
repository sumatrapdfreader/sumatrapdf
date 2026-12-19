// Fit Visible / Fit Content measure what is drawn on the page. Many PDF
// generators first fill the whole page white (and some draw invisible,
// fully transparent boxes); that paint left the page as it was, but used to
// count as content, so the content box was the whole page and the fit modes
// did nothing. White and fully transparent paint no longer counts.
//
// Run: bun tests/fit-content-white-fill.ts [-ng] [--no-build]

import { writeFileSync } from "node:fs";
import { type ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, assemblePdf, runStandalone, tmpPath } from "./util.ts";
import { localWindowPosArg } from "./winapi.ts";

const name = "fit-content-white-fill";
const PAGE_W = 612;
const CONTENT_W = 153; // a quarter of the page
const PAD = 2; // kFitVisiblePadding, on both sides

function makePdf(): string {
  const content = [
    // the whole page in white, as many generators start
    `1 g 0 0 ${PAGE_W} 792 re f`,
    // a white outline around it too
    `1 G 4 w 2 2 ${PAGE_W - 4} 788 re S`,
    // fully transparent paint over everything
    "/GS0 gs 0 g 0 0 612 792 re f",
    "/GS1 gs",
    // the real content: a black box a quarter of the page wide
    `0 g 200 300 ${CONTENT_W} 300 re f`,
  ].join("\n");
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${PAGE_W} 792] /Contents 4 0 R ` +
      "/Resources << /ExtGState << /GS0 << /ca 0 /CA 0 >> /GS1 << /ca 1 /CA 1 >> >> >> >>",
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
  ]);
}

async function zoomReal(client: ControlClient): Promise<number> {
  const raw = String((await client.request(ControlCommand.TestDisplayMode, ["zoom-real"]))[1] ?? "").trim();
  const m = /zoomReal=([\d.]+)/.exec(raw);
  if (!m) {
    throw new Error(`${name}: could not parse '${raw}'`);
  }
  return parseFloat(m[1]!);
}

export async function testit(): Promise<void> {
  const pdf = tmpPath(`${name}.pdf`);
  writeFileSync(pdf, makePdf(), "latin1");

  await withControlledSumatra(
    EXE,
    async (client: ControlClient) => {
      await client.waitForRenderIdle();
      const fitVisible = await zoomReal(client);
      await client.request(ControlCommand.TestInvokeCommand, ["CmdZoomFitWidth"]);
      await client.waitForRenderIdle();
      const fitWidth = await zoomReal(client);
      // the white page and the transparent box would make this 1
      const want = PAGE_W / (CONTENT_W + 2 * PAD);
      const got = fitVisible / fitWidth;
      if (Math.abs(got - want) > want * 0.05) {
        throw new Error(`${name}: fit visible / fit width = ${got.toFixed(2)}, want ~${want.toFixed(2)}`);
      }
      console.log(`${name}: fit visible is ${got.toFixed(2)}x fit width ✓`);
    },
    // Fit Visible reaches the zoom cap in a big window
    ["-window-pos", localWindowPosArg(), "-zoom", "fit visible", pdf],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
