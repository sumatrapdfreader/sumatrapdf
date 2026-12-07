// Insert Pages From PDF puts the pages of another PDF after the current page,
// in the open PDF. Bookmarks and annotations follow their pages, undo takes the
// pages out and redo puts them back, and saving keeps them.

import { rmSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makePdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, writeAppdata } from "./util.ts";

type Pages = { count: number; widths: string; toc: string; raw: string };

async function request(client: ControlClient, cmd: ControlCommand, args: (string | number)[] = []): Promise<string> {
  const [code, output] = await client.request(cmd, args);
  if (code !== 0) {
    throw new Error(`insert-pdf-pages: ${ControlCommand[cmd]} failed: ${String(output ?? "")}`);
  }
  return String(output ?? "");
}

async function invoke(client: ControlClient, name: string): Promise<void> {
  await request(client, ControlCommand.TestInvokeCommand, [name]);
}

async function pages(client: ControlClient): Promise<Pages> {
  const raw = await request(client, ControlCommand.TestPageInfo);
  const m = /pages=(\d+) widths=(\S+) toc=(\S*)/.exec(raw);
  if (!m) {
    throw new Error(`insert-pdf-pages: could not read pages\n${raw}`);
  }
  return { count: +m[1]!, widths: m[2]!, toc: m[3]!, raw };
}

async function waitForPages(client: ControlClient, widths: string, toc: string, what: string): Promise<Pages> {
  return pollUntil(
    () => pages(client),
    (p) => p.widths === widths && p.toc === toc,
    { timeoutMs: 8_000 * SLOW_BUILD_FACTOR, error: (p) => `insert-pdf-pages: ${what}\n${p.raw}` },
  );
}

// the page the square annotation is on
async function squarePage(client: ControlClient): Promise<number> {
  const raw = await request(client, ControlCommand.TestMarkupAnnots);
  const m = /type=Square page=(\d+)/.exec(raw);
  return m ? +m[1]! : 0;
}

// shows page pageNo, which loads its annotations, and waits for the square on it
async function waitForSquare(client: ControlClient, pageNo: number, what: string): Promise<void> {
  await client.goToLocation(1, pageNo);
  await pollUntil(
    () => squarePage(client),
    (p) => p === pageNo,
    { timeoutMs: 8_000 * SLOW_BUILD_FACTOR, error: (p) => `insert-pdf-pages: ${what} (on page ${p})` },
  );
}

async function currentPage(client: ControlClient): Promise<{ page: number; pageCount: number }> {
  const info = await client.chapterInfo();
  return { page: info.page, pageCount: info.pageCount };
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("insert-pdf-pages.pdf");
  rmSync(pdf, { force: true });
  // the pages to insert: 2 pages 500 and 501 wide
  const other = tmpPath("insert-pdf-pages-other.pdf");
  writeFileSync(other, makePdf(2, 500, 0, 0), "latin1");
  // 4 pages 300..303 wide, bookmark "Target" to page 3, a square on page 4
  writeFileSync(pdf, makePdf(4, 300, 3, 4), "latin1");
  const appdata = writeAppdata("insert-pdf-pages", "UiLanguage = en\nRestoreSession = false\n");
  const args = ["-appdata", appdata, "-view", "continuous", "-zoom", "fit page"];

  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await waitForPages(client, "300,301,302,303", "Target:3;", "the document did not open as made");
      await waitForSquare(client, 4, "the square is not on page 4");

      await client.goToLocation(1, 2);
      await invoke(client, `CmdInsertPdfPages ${other}`);
      // the bookmark and the square move down 2 pages
      const inserted = "300,301,500,501,302,303";
      await waitForPages(client, inserted, "Target:5;", "the pages did not go in after page 2");
      let cur = await currentPage(client);
      if (cur.page !== 3 || cur.pageCount !== 6) {
        throw new Error(`insert-pdf-pages: not showing the new page 3 of 6: ${JSON.stringify(cur)}`);
      }
      await waitForSquare(client, 6, "the square did not move with its page");

      await invoke(client, "CmdUndo");
      await waitForPages(client, "300,301,302,303", "Target:3;", "undo did not take the pages out");
      await waitForSquare(client, 4, "undo did not move the square back");
      cur = await currentPage(client);
      if (cur.pageCount !== 4) {
        throw new Error(`insert-pdf-pages: the view still has ${cur.pageCount} pages after undo`);
      }

      await invoke(client, "CmdRedo");
      await waitForPages(client, inserted, "Target:5;", "redo did not put the pages back");
      await waitForSquare(client, 6, "redo did not move the square");

      // a file that isn't a PDF changes nothing
      await invoke(client, `CmdInsertPdfPages ${pdf}.missing`);
      await waitForPages(client, inserted, "Target:5;", "a missing file changed the pages");

      await invoke(client, "CmdSaveAnnotations");
      await pollUntil(
        async () => request(client, ControlCommand.TestGetToc, [pdf]),
        (toc) => toc.includes("Target|page=5"),
        { timeoutMs: 10_000 * SLOW_BUILD_FACTOR, error: (toc) => `insert-pdf-pages: not saved\n${toc}` },
      );
    },
    [...args, pdf],
  );

  // the saved file has the page
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await waitForPages(client, "300,301,500,501,302,303", "Target:5;", "the saved file lost the pages");
      await waitForSquare(client, 6, "the saved square is on the wrong page");
    },
    [...args, pdf],
  );

  console.log("insert-pdf-pages: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
