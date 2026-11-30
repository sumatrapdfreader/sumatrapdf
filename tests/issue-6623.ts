// Home shows whole-book progress while a chaptered EPUB is still open.
import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { makeEpub } from "./epub-relayout-stale-page.ts";
import { IS_WIN } from "./host.ts";
import { EXE, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN) return;

  const epub = tmpPath("issue-6623.epub");
  writeFileSync(epub, makeEpub({ chapterCount: 2 }));
  const appdata = writeAppdata(
    "issue-6623",
    "UiLanguage = en\nShowStartPage = true\nHomePageViewMode = list\nShowHomePageReadingProgress = true\n" +
      "ShowChaptersInEbooks = false\nRememberOpenedFiles = true\nRememberStatePerDocument = true\n",
  );
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await pollUntil(
        () => client.chapterInfo(),
        (info) => info.laidOut === 2,
      );
      await client.goToLocation(2, 1);
      const info = await client.chapterInfo();
      const expected = `${info.pageCount - info.chapterPageCount + info.page}/${info.pageCount}`;
      await client.request(ControlCommand.TestInvokeCommand, ["CmdGoToHomePage"]);
      const rows = await pollUntil(
        async () => String((await client.request(ControlCommand.TestHomeListRows))[1]),
        (dump) => dump.includes("progress='"),
      );
      if (!rows.includes(`progress='${expected}'`)) {
        throw new Error(`Expected whole-book progress ${expected} for the EPUB. Home rows:\n${rows}`);
      }
    },
    ["-appdata", appdata, epub],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
