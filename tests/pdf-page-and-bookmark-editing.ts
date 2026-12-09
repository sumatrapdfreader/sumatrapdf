import { existsSync, rmSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makeTopBottomPdf, runStandalone, SLOW_BUILD_FACTOR, tmpPath, writeAppdata } from "./util.ts";
import { sleep } from "./winapi.ts";

async function request(client: ControlClient, cmd: ControlCommand, args: (string | number)[]) {
  const [code, output] = await client.request(cmd, args);
  if (code !== 0) {
    throw new Error(`${ControlCommand[cmd]} failed. ${output}`);
  }
  return String(output ?? "");
}

async function invoke(client: ControlClient, name: string) {
  await request(client, ControlCommand.TestInvokeCommand, [name]);
}

async function waitForOutput(check: () => Promise<boolean>, description: string) {
  const deadline = Date.now() + 10_000 * SLOW_BUILD_FACTOR;
  while (!(await check())) {
    if (Date.now() > deadline) {
      throw new Error(`Timed out waiting for ${description}`);
    }
    await sleep(60);
  }
}

function cropBox(boxes: string) {
  const crop = /\bcrop=([^\r\n ]+)/.exec(boxes)?.[1];
  const media = /\bmedia=([^\r\n ]+)/.exec(boxes)?.[1];
  return crop && `${crop} within ${media}`;
}

export async function testit(): Promise<void> {
  const src = tmpPath("pdf-page-and-bookmark-editing.pdf");
  const dst = tmpPath("pdf-page-and-bookmark-editing-cropped.pdf");
  writeFileSync(src, makeTopBottomPdf(3));
  rmSync(dst, { force: true });
  const settings = writeAppdata(
    "pdf-page-and-bookmark-editing",
    ["RestoreSession = false", "UiLanguage = en", "AutoGenerateTOC = false"].join("\n"),
  );
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await request(client, ControlCommand.TestDrawRectSelection, ["page 1 top"]);
      await request(client, ControlCommand.TestDocumentText, ["1,3"]);
      await invoke(client, "CmdBatchCropPages");
      await invoke(client, "CmdToggleCropPreview");
      await client.waitForRenderIdle();
      await request(client, ControlCommand.TestDrawRectSelection, ["page 1 bottom"]);
      await invoke(client, "CmdCropCurrentPage");
      await request(client, ControlCommand.TestSaveFileName, [dst]);
      await invoke(client, "CmdSaveTrimmedPagesAs");
      await waitForOutput(async () => existsSync(dst), "the cropped PDF to be saved");

      await request(client, ControlCommand.TestDocumentText, ["A new outline entry"]);
      await invoke(client, "CmdAddPdfBookmark");
      // NOTREADY until the sidebar has laid out its first rows: keep waiting
      await waitForOutput(
        async () =>
          String((await client.request(ControlCommand.TestTocRows, []))[1] ?? "").includes("A new outline entry"),
        "the new bookmark in the sidebar",
      );
      await invoke(client, "CmdSaveAnnotations");
      await waitForOutput(
        async () => (await request(client, ControlCommand.TestGetToc, [src])).includes("A new outline entry|page=1"),
        "the saved bookmark to link to the current page",
      );
    },
    ["-appdata", settings, "-view", "single page", "-zoom", "fit page", src],
  );
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      const rows = [];
      for (const page of [1, 2, 3]) {
        rows.push(await request(client, ControlCommand.TestPageBoxes, [page]));
      }
      const [first, middle, last] = rows.map(cropBox);
      if (!first || middle || !last || first === last) {
        throw new Error(`Expected distinct crops on pages 1 and 3 only.\n${rows.join("\n")}`);
      }
    },
    ["-appdata", settings, dst],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
