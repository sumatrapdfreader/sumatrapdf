// #6733: explicit previous turns can land at the bottom. Scrolling up
// through the top always does, even when the previous row has no layout.
import { strict as assert } from "node:assert";
import { mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { assemblePdf, EXE, runStandalone, tmpPath } from "./util.ts";

async function check(mode: string, start: number, prev: number, enabled: boolean, remember = false) {
  const dir = tmpPath(`issue-6733-${mode}-${start}-${enabled}-${remember}`);
  mkdirSync(dir, { recursive: true });
  const settings = ["RestoreSession = false", "RememberStatePerDocument = false", "SmoothScroll = false"];
  if (enabled) settings.push("PreviousPageAtBottom = true");
  if (remember) settings.push("RememberViewOffsetOnPageTurn = true");
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), settings.join("\n") + "\n");
  const path = join(dir, "tall.pdf");
  const page = (height: number) => `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 ${height}] /Contents 8 0 R >>`;
  writeFileSync(
    path,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R 6 0 R 7 0 R] /Count 5 >>",
      page(2400),
      page(2400),
      page(2400),
      page(1300),
      page(1300),
      "<< /Length 0 >>\nstream\n\nendstream",
    ]),
    "latin1",
  );
  await withControlledSumatra(
    EXE,
    async (client) => {
      async function state(cmd: string, want: number) {
        if (cmd) {
          const res = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
          assert.equal(res[0], 0, String(res[1]));
        }
        await client.waitForRenderIdle();
        const raw = String((await client.request(ControlCommand.TestScrollState, []))[1]);
        const m = /page=(\d+) x=\S+ y=(\S+)/.exec(raw);
        assert.ok(m, raw);
        assert.equal(Number(m[1]), want, `${mode} ${cmd}: ${raw}`);
        return Number(m[2]);
      }
      await state("", start);
      if (remember) {
        const offset = await state("CmdScrollDownHalfPage", start);
        assert.ok(offset > 0);
        assert.ok(Math.abs((await state("CmdGoToPrevPage", prev)) - offset) < 2);
        await state("CmdGoToNextPage", start);
        await state("CmdScrollUpPage", start);
        assert.ok((await state("CmdScrollUpPage", prev)) > 1000);
        return;
      }
      const y = await state("CmdGoToPrevPage", prev);
      if (mode === "continuous" || !enabled) {
        assert.ok(y <= 1, `${mode}: expected top, y=${y}`);
      } else {
        assert.ok(y > 1000, `${mode}: expected bottom, y=${y}`);
        // A further scroll must cross the boundary, even in a two-page row.
        assert.ok((await state("CmdScrollDownHalfPage", start)) <= 1);
        assert.ok((await state("CmdScrollUpPage", prev)) > 1000);
      }
      if (mode !== "continuous") {
        assert.ok((await state("CmdGoToNextPage", start)) <= 1);
        assert.ok((await state("CmdScrollUpHalfPage", prev)) > 1000);
        await state("CmdZoomFitPage", prev);
        await state("CmdGoToNextPage", start);
        assert.ok((await state("CmdGoToPrevPage", prev)) <= 1);
      }
    },
    [
      "-appdata",
      dir,
      "-view",
      mode,
      "-page",
      String(start),
      "-zoom",
      "fit width",
      "-window-pos",
      "900x700@20x20",
      path,
    ],
  );
}

export async function testit(): Promise<void> {
  await check("single page", 2, 1, false);
  await check("single page", 2, 1, true);
  await check("single page", 4, 3, true);
  await check("facing", 3, 1, true);
  await check("book view", 4, 2, true);
  await check("single page", 2, 1, true, true);
  await check("continuous", 2, 1, true);
}
if (import.meta.main) await runStandalone(testit);
