// Open the same book as a ZIP and an unpacked directory.
import assert from "node:assert/strict";
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, sep } from "node:path";
import { ControlCommand as C, withControlledSumatra } from "./control.ts";
import { headingsEpub } from "./epub-heading-toc.ts";
import { makeEpub } from "./epub-first-page-image.ts";
import { EXE, makePng, pollUntil, readZip, runStandalone, tmpPath, writeAppdata } from "./util.ts";

function text(path: string) {
  const p = Bun.spawnSync([EXE, "cli", "text", path], { stdout: "pipe", stderr: "pipe" });
  assert.equal(p.exitCode, 0, p.stderr.toString());
  return p.stdout.toString();
}

function unpack(folder: string, book: Buffer) {
  for (const entry of readZip(book)) {
    const path = join(folder, entry.name);
    mkdirSync(dirname(path), { recursive: true });
    writeFileSync(path, entry.data);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath("epub-folder");
  rmSync(dir, { recursive: true, force: true });
  const folder = join(dir, "Unpacked café");
  const zipped = join(dir, "book.epub");
  const book = makeEpub();
  unpack(folder, book);
  const headings = join(dir, "headings.epub");
  unpack(headings, headingsEpub());
  writeFileSync(zipped, book);
  // A root image shouldn't turn the book into an image collection.
  const blue = makePng(90, 60, [0, 0, 255]);
  writeFileSync(join(folder, "cover.png"), blue);
  writeFileSync(join(dir, "image.png"), blue);
  const zippedText = text(zipped);
  assert.match(zippedText, /after/);
  assert.equal(text(folder), zippedText);
  const appdata = writeAppdata("epub-folder-settings", "DefaultDisplayMode = single page\nAutoGenerateTOC = true");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      const info = await client.chapterInfo();
      assert.ok(info.hasChapters, JSON.stringify(info));
      assert.equal(info.chapterCount, 3);
      // The heading scanner reads the OPF and URL-encoded chapter names independently of MuPDF.
      const [code, toc] = await client.request(C.TestGetToc, [headings]);
      assert.equal(code, 0, String(toc));
      assert.match(String(toc), /Part One[\s\S]*Section A[\s\S]*Part Two[\s\S]*Deep/);
      async function render(path: string) {
        const [code, result] = await client.request(C.TestRenderPageColors, [path, 1, 100]);
        assert.equal(code, 0, String(result));
        // The active book may have laid out more chapters than a fresh render.
        return String(result).replace(/ pages=\d+/, "");
      }
      const original = await render(zipped);
      assert.match(original, /red=[1-9]/);
      assert.equal(await render(folder), original);
      rmSync(join(folder, "mimetype"));
      assert.equal(await render(folder + sep), original);
      assert.match(await render(dir), /blue=[1-9]/);

      writeFileSync(join(folder, "OEBPS", "tall.png"), makePng(600, 900, [0, 0, 255]));
      await client.request(C.TestInvokeCommand, ["CmdReloadDocument"]);
      await pollUntil(
        () => render(folder),
        (s) => /blue=[1-9]/.test(s) && /red=0 /.test(s),
        { error: (s) => "Updated image missing after reload: " + s },
      );
      assert.equal((await client.chapterInfo()).chapterCount, 3);
    },
    ["-appdata", appdata, folder],
  );
}
if (import.meta.main) await runStandalone(testit);
