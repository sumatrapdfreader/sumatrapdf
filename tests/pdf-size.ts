// Account for encoded streams once even when referenced from multiple pages.
import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { ControlCommand as C } from "./control.ts";
import { assemblePdf, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, waitToolWindow, closeToolWindow } from "./win-automation.ts";

export async function testit(): Promise<void> {
  const stream = (dict: string, data: string) => `<< ${dict} /Length ${data.length} >>\nstream\n${data}\nendstream`;
  const content = "q /Photo Do Q";
  const page =
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Photo 6 0 R >> >> /Contents [5 0 R] >>";
  const bytes = Buffer.from(
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R /Names << /EmbeddedFiles << /Names [(file) 10 0 R] >> >> >>",
      "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
      page,
      page,
      stream("", content),
      stream("/Type /XObject /Subtype /Image /ColorSpace /DeviceRGB /Width 1 /Height 1 /BitsPerComponent 8", "xyz"),
      stream("", "fontdata"),
      "<< /Type /FontDescriptor /FontFile2 7 0 R >>",
      stream("", "hello"),
      "<< /Type /Filespec /F (file) /EF << /F 9 0 R >> >>",
    ]),
    "latin1",
  );
  const file = tmpPath("size-analysis.pdf");
  writeFileSync(file, bytes);
  const { client, proc } = await launchControlled([file]);
  try {
    await client.waitForRenderIdle();
    const [code, msg] = await client.request(C.TestContentEdit, ["pdf-size"]);
    assert.equal(code, 0, String(msg));
    assert.deepEqual(String(msg).trim().split(" ").map(Number), [
      bytes.length,
      3,
      8,
      content.length,
      5,
      bytes.length - 16 - content.length,
    ]);
    await client.request(C.TestInvokeCommand, ["CmdPdfCompress"]);
    const hwnd = await waitToolWindow(client, proc.pid!, "pdfcompress", { title: "Compress PDF" });
    assert.ok(hwnd);
    await closeToolWindow(client, "pdfcompress", hwnd);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}
if (import.meta.main) await runStandalone(testit);
