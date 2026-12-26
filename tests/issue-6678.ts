// Issue #6678: a PDF bookmark added while scrolled down a page must go back to
// that place, not to the page top. It was written as /XYZ null null null.
import { readFileSync, rmSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makeTopBottomPdf, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { localWindowPosArg } from "./winapi.ts";

const kTitle = "Mid page";

async function request(client: ControlClient, cmd: ControlCommand, args: (string | number)[] = []) {
  const [code, output] = await client.request(cmd, args);
  if (code !== 0) {
    throw new Error(`${ControlCommand[cmd]} failed. ${output}`);
  }
  return String(output ?? "");
}

// the current page and where the top of the view is on it, in page coordinates
async function viewPos(client: ControlClient): Promise<{ page: number; top: number; raw: string }> {
  const raw = await request(client, ControlCommand.TestPageInfo);
  const m = /\bpage=(\d+) viewTop=(-?\d+)/.exec(raw);
  if (!m) throw new Error(`no page / viewTop in: ${raw}`);
  return { page: Number(m[1]), top: Number(m[2]), raw };
}

async function goBackToBookmark(client: ControlClient): Promise<{ page: number; top: number; raw: string }> {
  await request(client, ControlCommand.TestGoToLocation, [1, 3]);
  await client.waitForRenderIdle();
  await request(client, ControlCommand.TestTocSidebarNav, [1]);
  await client.waitForRenderIdle();
  return viewPos(client);
}

// rotate: the pages' /Rotate; the saved /XYZ is in unrotated PDF space, so a
// turned page must come back to the same place too
async function checkBookmark(rotate: number): Promise<void> {
  const pdf = tmpPath(`issue-6678-${rotate}.pdf`);
  let bytes = makeTopBottomPdf(3).toString("latin1");
  if (rotate) bytes = bytes.replaceAll("/Type /Page /Parent", `/Type /Page /Rotate ${rotate} /Parent`);
  writeFileSync(pdf, bytes, "latin1");
  const settings = writeAppdata(
    `issue-6678-${rotate}`,
    ["RestoreSession = false", "UiLanguage = en", "AutoGenerateTOC = false"].join("\n"),
  );
  const args = ["-appdata", settings, "-window-pos", localWindowPosArg(), "-view", "continuous", "-zoom", "200", pdf];

  let saved = { page: 0, top: 0 };
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await request(client, ControlCommand.TestInvokeCommand, ["CmdScrollDownPage"]);
      await client.waitForRenderIdle();
      const pos = await viewPos(client);
      if (pos.page !== 1 || pos.top < 100) {
        throw new Error(`rotate ${rotate}: expected to be scrolled well down page 1: ${pos.raw}`);
      }
      saved = pos;

      await request(client, ControlCommand.TestDocumentText, [kTitle]);
      await request(client, ControlCommand.TestInvokeCommand, ["CmdAddPdfBookmark"]);
      await pollUntil(
        // NOTREADY until the sidebar has the bookmarks
        async () => String((await client.request(ControlCommand.TestTocRows, []))[1] ?? ""),
        (rows) => rows.includes(kTitle),
        { error: (rows) => `the new bookmark is not in the sidebar: ${rows}` },
      );

      // following it right away goes back to where it was added
      const back = await goBackToBookmark(client);
      if (back.page !== 1 || Math.abs(back.top - saved.top) > 2) {
        throw new Error(
          `rotate ${rotate}: bookmark went to page ${back.page} top ${back.top}, added at ${saved.top}: ${back.raw}`,
        );
      }
      await request(client, ControlCommand.TestInvokeCommand, ["CmdSaveAnnotations"]);
      await pollUntil(
        // the save replaces the file, so it can be missing for a moment
        () => {
          try {
            return readFileSync(pdf, "latin1");
          } catch {
            return "";
          }
        },
        (s) => s.includes(kTitle),
        { error: () => "the bookmark was not saved" },
      );
    },
    args,
  );

  // the saved destination has a top, not null
  const raw = readFileSync(pdf, "latin1");
  if (/\/XYZ\s+null\s+null\s+null/.test(raw)) {
    throw new Error(`rotate ${rotate}: the saved bookmark is still /XYZ null null null`);
  }

  // and it is the same place after reopening
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      const back = await goBackToBookmark(client);
      if (back.page !== 1 || Math.abs(back.top - saved.top) > 2) {
        throw new Error(
          `rotate ${rotate}: saved bookmark went to page ${back.page} top ${back.top}, added at ${saved.top}: ${back.raw}`,
        );
      }
    },
    args,
  );
  rmSync(pdf, { force: true });
}

export async function testit(): Promise<void> {
  await checkBookmark(0);
  await checkBookmark(90);
}

if (import.meta.main) {
  await runStandalone(testit);
}
