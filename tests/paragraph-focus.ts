import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { ControlCommand as C } from "./control.ts";
import { USE_NG, assemblePdf, cmdId, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { findCanvas, killAndWait, launchControlled, ngInput, ngKey, sendCommandSync } from "./win-automation.ts";
import { postMessage, sendMessage, WM_KEYDOWN, WM_KEYUP } from "./winapi.ts";

export async function testit(): Promise<void> {
  const file = tmpPath("paragraph-focus.pdf");
  const content =
    "BT /F1 14 Tf 50 730 Td (First paragraph) Tj 0 -16 Td (continues here) Tj 0 -70 Td (Second paragraph) Tj ET";
  const page =
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 6 0 R >>";
  writeFileSync(
    file,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
      page,
      page,
      "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
      `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
    ]),
    "latin1",
  );
  const { proc, client, frame } = await launchControlled([file]);
  try {
    await client.waitForRenderIdle();
    const wait = async (focus: string) =>
      pollUntil(
        async () => String((await client.request(C.TestReadingBar, []))[1]),
        (s) => (focus ? s.includes("focus=" + focus) : !s.includes("focus=")),
        { timeoutMs: 3000, error: (s) => `expected ${focus}, got ${s}` },
      );
    async function key(vk: number) {
      if (USE_NG) return ngKey(client, vk);
      postMessage(frame, WM_KEYDOWN, vk, 1);
      postMessage(frame, WM_KEYUP, vk, 1);
    }
    const toggle = () => sendCommandSync(frame, cmdId("CmdToggleParagraphFocus"));
    toggle();
    await wait("1,0,2");
    await key(40);
    await wait("1,1,2");
    if (USE_NG) await ngInput(client, ["wheel", 300, 300, -120, 0]);
    else sendMessage(findCanvas(frame), 0x20a, BigInt((-120 << 16) >>> 0), 0n);
    await wait("2,0,2");
    await key(38);
    await wait("1,1,2");
    await key(13);
    await wait("");
    const selection = String((await client.request(C.TestSelectionVars, ["${selection}"]))[1]);
    assert.match(selection, /Second paragraph/);
    assert.doesNotMatch(selection, /First paragraph/);
    toggle();
    await wait("1,");
    await key(27);
    await wait("");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}
if (import.meta.main) await runStandalone(testit);
