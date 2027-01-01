// Indent Bookmark makes a PDF bookmark a child of the one before it; Outdent
// Bookmark moves it up a level, after its parent. Both are undoable and saved.

import { rmSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { assemblePdf, EXE, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, writeAppdata } from "./util.ts";

// One top-level bookmark per page. By default, A, B, C, D to pages 1..4.
export function makePdf(n = 4): string {
  const objs: string[] = [];
  const pageObj = (i: number) => 4 + n + i;
  const bookmarkObj = (i: number) => 4 + i;
  objs[1] = "<< /Type /Catalog /Pages 2 0 R /Outlines 3 0 R >>";
  objs[2] = `<< /Type /Pages /Count ${n} /Kids [${Array.from({ length: n }, (_, i) => `${pageObj(i)} 0 R`).join(" ")}] >>`;
  objs[3] = `<< /Type /Outlines /First ${bookmarkObj(0)} 0 R /Last ${bookmarkObj(n - 1)} 0 R /Count ${n} >>`;
  for (let i = 0; i < n; i++) {
    const prev = i > 0 ? ` /Prev ${bookmarkObj(i - 1)} 0 R` : "";
    const next = i < n - 1 ? ` /Next ${bookmarkObj(i + 1)} 0 R` : "";
    const title = n <= 26 ? String.fromCharCode(65 + i) : `Page ${i + 1}`;
    objs[bookmarkObj(i)] = `<< /Title (${title}) /Parent 3 0 R${prev}${next} /Dest [${pageObj(i)} 0 R /Fit] >>`;
    objs[pageObj(i)] = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] >>";
  }
  return assemblePdf(objs.slice(1));
}

async function request(client: ControlClient, cmd: ControlCommand, args: (string | number)[] = []): Promise<string> {
  const [code, output] = await client.request(cmd, args);
  if (code !== 0) {
    throw new Error(`pdf-bookmark-indent: ${ControlCommand[cmd]} failed: ${String(output ?? "")}`);
  }
  return String(output ?? "");
}

const lines = (...rows: string[]) => rows.join("\n") + "\n";

// runs cmd on the bookmark and checks the bookmarks it leaves
async function edit(client: ControlClient, title: string, cmd: string, want: string, applies = true): Promise<void> {
  const got = await request(client, ControlCommand.TestTocEditBookmark, [title, cmd]);
  const notApplicable = got.startsWith("not-applicable\n");
  const toc = notApplicable ? got.slice("not-applicable\n".length) : got;
  if (notApplicable === applies || toc !== want) {
    const what = applies ? "" : " (should not apply)";
    throw new Error(`pdf-bookmark-indent: ${cmd} on ${title}${what}\nwant:\n${want}got:\n${got}`);
  }
}

// the bookmarks, without changing them: Outdent doesn't apply to a top-level one
async function waitToc(client: ControlClient, want: string, what: string): Promise<void> {
  await pollUntil(
    async () => {
      const got = await request(client, ControlCommand.TestTocEditBookmark, ["D", "CmdOutdentPdfBookmark"]);
      return got.replace(/^not-applicable\n/, "");
    },
    (toc) => toc === want,
    { timeoutMs: 8_000 * SLOW_BUILD_FACTOR, error: (toc) => `pdf-bookmark-indent: ${what}\n${toc}` },
  );
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("pdf-bookmark-indent.pdf");
  rmSync(pdf, { force: true });
  writeFileSync(pdf, makePdf(), "latin1");
  const appdata = writeAppdata("pdf-bookmark-indent", "UiLanguage = en\nRestoreSession = false\n");

  const nested = lines("A|page=1", "  B|page=2", "  C|page=3", "D|page=4");
  const outdented = lines("A|page=1", "  C|page=3", "B|page=2", "D|page=4");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await waitToc(client, lines("A|page=1", "B|page=2", "C|page=3", "D|page=4"), "the bookmarks did not load");
      // the first bookmark has none before it, a top-level one no parent
      await edit(client, "A", "CmdIndentPdfBookmark", lines("A|page=1", "B|page=2", "C|page=3", "D|page=4"), false);
      await edit(client, "A", "CmdOutdentPdfBookmark", lines("A|page=1", "B|page=2", "C|page=3", "D|page=4"), false);

      await edit(client, "B", "CmdIndentPdfBookmark", lines("A|page=1", "  B|page=2", "C|page=3", "D|page=4"));
      // C goes after B, the last child of A
      await edit(client, "C", "CmdIndentPdfBookmark", nested);
      // B goes after A; C stays under A
      await edit(client, "B", "CmdOutdentPdfBookmark", outdented);

      await request(client, ControlCommand.TestInvokeCommand, ["CmdUndo"]);
      await waitToc(client, nested, "undo did not put B back under A");
      await request(client, ControlCommand.TestInvokeCommand, ["CmdRedo"]);
      await waitToc(client, outdented, "redo did not outdent B again");

      // #6837: Add on a row inserts a sibling after its whole subtree.
      // The destination is the current view, independent of the clicked row.
      const add = async (after: string, title: string, want: string, cmd = "CmdAddPdfBookmark") => {
        await request(client, ControlCommand.TestDocumentText, [title]);
        await edit(client, after, cmd, want);
      };
      const sibling = lines("A|page=1", "  C|page=3", "New|page=1", "B|page=2", "D|page=4");
      await add("A", "New", sibling);
      await request(client, ControlCommand.TestInvokeCommand, ["CmdUndo"]);
      await waitToc(client, outdented, "undo did not remove the sibling");
      await request(client, ControlCommand.TestInvokeCommand, ["CmdRedo"]);
      await waitToc(client, sibling, "redo did not restore the sibling");

      const tail = lines("New|page=1", "B|page=2", "D|page=4");
      const children = lines("A|page=1", "  C|page=3", "  Last|page=1");
      await add("C", "Last", children + tail);
      const middle = lines("A|page=1", "  C|page=3", "  Middle|page=1", "  Last|page=1");
      await add("C", "Middle", middle + tail);
      const added = middle + lines("  Child|page=1") + tail;
      await add("A", "Child", added, "CmdAddPdfBookmarkChild");
      await request(client, ControlCommand.TestDocumentText, ["End"]);
      await request(client, ControlCommand.TestInvokeCommand, ["CmdAddPdfBookmark"]);
      const final = added + lines("End|page=1");
      await waitToc(client, final, "Add without a target should append at the root");

      await request(client, ControlCommand.TestInvokeCommand, ["CmdSaveAnnotations"]);
      await pollUntil(
        async () => request(client, ControlCommand.TestGetToc, [pdf]),
        (toc) => toc.includes(final),
        { timeoutMs: 10_000 * SLOW_BUILD_FACTOR, error: (toc) => `pdf-bookmark-indent: not saved\n${toc}` },
      );
    },
    ["-appdata", appdata, pdf],
  );

  console.log("pdf-bookmark-indent: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
