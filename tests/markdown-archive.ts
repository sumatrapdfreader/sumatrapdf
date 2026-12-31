import assert from "node:assert/strict";
import { existsSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand as C } from "./control.ts";
import { assemblePdf, EXE, pollUntil, readZip, runStandalone, tmpPath, writeStoredZip } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

export function illustratedPdf() {
  const content =
    "BT /F1 14 Tf 50 730 Td (Field guide) Tj ET\nq 100 0 0 100 50 580 cm /Im0 Do Q\nBT /F1 12 Tf 50 560 Td (Figure 1. Forest) Tj ET";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 4 0 R >> /XObject << /Im0 6 0 R >> >> /Contents 5 0 R >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
    `<< /Type /XObject /Subtype /Image /Width 32 /Height 32 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Length 3072 >>\nstream\n${"abc".repeat(1024)}\nendstream`,
  ]);
}
async function check(file: string, picture: string) {
  const { proc, client } = await launchControlled([file]);
  try {
    const served = await pollUntil(
      async () => String((await client.request(C.TestMarkdownServed, []))[1]),
      (s) => s.includes(picture),
      { timeoutMs: 8000, error: (s) => file + " " + s },
    );
    assert.doesNotMatch(served, /secret|outside/);
    const tabs = String((await client.request(C.TestMarkdownFollowLink, ["outside.pdf", 1]))[1]);
    assert.match(tabs, /navigate=0/);
    assert.ok(tabs.includes(file), tabs);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}
export async function testit(): Promise<void> {
  const dir = mkdtempSync(tmpPath("mdz-"));
  const pdf = join(dir, "guide.pdf");
  writeFileSync(pdf, illustratedPdf(), "latin1");
  const mdz = join(dir, "guide.mdz");
  const result = Bun.spawnSync([EXE, "cli", "markdown", pdf, "-o", mdz]);
  assert.equal(result.exitCode, 0, result.stderr.toString());
  const parts = readZip(readFileSync(mdz));
  const md = Buffer.from(parts.find((x) => x.name === "document.md")!.data).toString();
  assert.match(md, /Field guide/);
  const img = parts.find((x) => x.name.endsWith(".png"))!;
  assert.ok(md.includes("(" + img.name + ")"), md);
  assert.equal(Buffer.from(img.data).readUInt32BE(), 0x89504e47);
  assert.ok(!existsSync(join(dir, "guide_images")));
  await check(mdz, img.name);
  for (const suffix of [".md.zip", ".markdown.zip"]) {
    const zip = join(dir, "nested" + suffix);
    const data = Buffer.from(img.data);
    writeFileSync(join(dir, "secret.png"), data);
    writeStoredZip(zip, [
      {
        name: "book/notes.markdown",
        data: Buffer.from("# Book\n\n![ok](figs/rose.png)\n\n![bad](%2e%2e%5csecret.png)\n"),
      },
      { name: "book/figs/rose.png", data },
      { name: "../outside.md", data: Buffer.from("outside") },
    ]);
    await check(zip, "rose.png");
    assert.ok(!existsSync(join(dir, "book")));
  }
}
if (import.meta.main) await runStandalone(testit);
