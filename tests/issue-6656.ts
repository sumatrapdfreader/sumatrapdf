import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { ControlCommand, type ControlClient, withControlledSumatra } from "./control.ts";
import { IS_MAC, IS_WIN } from "./host.ts";
import { assemblePdf, EXE, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { getClipboardText, setClipboardText } from "./winapi.ts";

function makePdf(): string {
  const content = "BT /F1 18 Tf 72 700 Td (OTHER_SIGNAL) Tj 0 -100 Td (SIGNAL_A) Tj 0 -100 Td (SIGNAL_B) Tj ET";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
  ]);
}

async function copyRectangle(client: ControlClient, height: number): Promise<string> {
  const [selected, selection] = await client.request(ControlCommand.TestDrawRectSelection, [
    `rect 60 160 300 ${height}`,
  ]);
  assert.equal(selected, 0, String(selection));

  const marker = "issue-6656 clipboard marker";
  await pollUntil(() => setClipboardText(marker), Boolean);
  const [copied, result] = await client.request(ControlCommand.TestInvokeCommand, ["CmdCopySelection"]);
  assert.equal(copied, 0, String(result));
  const text = await pollUntil(
    () => getClipboardText(),
    (value) => value.length > 0 && value !== marker,
  );
  return text.replace(/\r\n/g, "\n").replace(/\n+$/, "");
}

export async function testit(): Promise<void> {
  if (!IS_WIN && !IS_MAC) {
    console.log("SKIP issue-6656: clipboard inspection requires Windows or macOS");
    return;
  }
  const path = tmpPath("issue-6656.pdf");
  writeFileSync(path, makePdf(), "latin1");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      assert.equal(await copyRectangle(client, 48), "SIGNAL_A");
      assert.equal(await copyRectangle(client, 157), "SIGNAL_A\nSIGNAL_B");
    },
    ["-zoom", "fit page", path],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
