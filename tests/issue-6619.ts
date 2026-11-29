// At 125% Windows scaling, ng should keep document geometry in DIPs and
// rasterize tiles at the higher resolution. GPUI_DPI exercises the GPUI path.
import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { assemblePdf, EXE, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";

const kPageWidth = 612;
const kPageHeight = 792;
const kLine = "FIRST LINE";

export async function testit(): Promise<void> {
  if (!IS_WIN || !USE_NG) {
    console.log("SKIP issue-6619: requires SumatraPDF ng on Windows");
    return;
  }
  const pdf = tmpPath("issue-6619.pdf");
  const content = `BT /F1 14 Tf 72 690 Td (${kLine}) Tj 0 -24 Td (SECOND LINE) Tj ET`;
  writeFileSync(
    pdf,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
      `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${kPageWidth} ${kPageHeight}] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>`,
      "<< /Type /Font /Subtype /Type1 /BaseFont /Courier >>",
      `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
    ]),
    "latin1",
  );
  const appdata = writeAppdata("issue-6619", "ShowToc = false\nFitWidthPercent = 100\n");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await client.setNotificationsEnabled(true);
      const [, layout] = await client.request(ControlCommand.TestLayout, ["get"]);
      const raw = String(layout);
      const canvas = /item name=canvas visible=1 rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(raw);
      const page = /page n=1 shown=1 pos=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(raw);
      const canvasScale = Number(/canvasScale=([\d.]+)/.exec(raw)?.[1]);
      if (!canvas || !page || !Number.isFinite(canvasScale)) throw new Error(`Missing layout geometry:\n${raw}`);
      const gap = +canvas[3]! - (+page[1]! + +page[3]!) * canvasScale;
      if (gap < 0 || gap > 24) throw new Error(`Fit Width right margin is ${gap} DIPs:\n${raw}`);
      const renderScale = Number(/renderScale=([\d.]+)/.exec(raw)?.[1]);
      if (renderScale !== 1.25) throw new Error(`Expected render scale 1.25:\n${raw}`);

      // Load page text before dragging. The drag coordinates come from the
      // fixture and layout so the word probe cannot mask a bad input transform.
      const [textStatus, word] = await client.request(ControlCommand.TestTouchSel, ["word", "FIRST"]);
      if (textStatus !== 0) throw new Error(`Could not load the first line: ${word}`);
      const zoom = +page[3]! / kPageWidth;
      const x = +canvas[1]! + +page[1]!;
      const y = Math.round(+canvas[2]! + +page[2]! + (kPageHeight - 695) * zoom);
      const left = Math.round(x + 74 * zoom);
      const right = Math.round(x + 160 * zoom);
      await client.request(ControlCommand.TestInput, ["down", left, y, 0, 0]);
      await client.request(ControlCommand.TestInput, ["move", right, y, 1, 0]);
      await client.request(ControlCommand.TestInput, ["up", right, y, 0, 0]);
      await client.request(ControlCommand.TestInvokeCommand, ["CmdShowSelectedText"]);
      await pollUntil(
        async () =>
          String((await client.request(ControlCommand.TestSelectedText, []))[1])
            .replace(/^OK\s*/, "")
            .trim(),
        (text) => text === kLine,
        { error: (text) => `Expected to select ${kLine}, got ${JSON.stringify(text)}` },
      );
    },
    ["-appdata", appdata, "-view", "single page", "-zoom", "fit width", pdf],
    { env: { ...process.env, GPUI_DPI: "120", SUMATRA_DPI_OVERRIDE: "125" } },
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
