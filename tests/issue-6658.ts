import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { ControlCommand, type ControlClient, withControlledSumatra } from "./control.ts";
import { assemblePdf, cmdId, EXE, runStandalone, tmpPath } from "./util.ts";

const pageCount = 179;

function makePdf(labels: string): string {
  const kids = Array.from({ length: pageCount }, (_, i) => `${i + 3} 0 R`);
  const page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>";
  return assemblePdf([
    `<< /Type /Catalog /Pages 2 0 R /PageLabels << /Nums [${labels}] >> >>`,
    `<< /Type /Pages /Count ${pageCount} /Kids [${kids.join(" ")}] >>`,
    ...kids.map(() => page),
  ]);
}

async function nextButtonRect(client: ControlClient, page: number): Promise<string> {
  assert.equal((await client.goToLocation(1, page)).page, page);
  await client.waitForRenderIdle();
  const [code, data] = await client.request(ControlCommand.TestToolbarButtons, []);
  const text = String(data ?? "");
  assert.equal(code, 0, text);
  const id = cmdId("CmdGoToNextPage");
  const rect = new RegExp(`^idx=\\d+ cmd=${id} hidden=0 rect=(-?\\d+,-?\\d+,-?\\d+,-?\\d+)`, "m").exec(text)?.[1];
  assert(rect && rect !== "0,0,0,0", `No Next Page button bounds at page ${page}\n${text}`);
  return rect;
}

export async function testit(): Promise<void> {
  const labels = [
    ["roman", "0 << /S /r >> 9 << /S /D >>"],
    ["prefix", "0 << /P (p-) /S /D >>"],
  ] as const;
  for (const [name, nums] of labels) {
    const pdf = tmpPath(`issue-6658-${name}.pdf`);
    writeFileSync(pdf, makePdf(nums), "latin1");
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        await client.setNotificationsEnabled(false);
        const expected = await nextButtonRect(client, 9);
        for (const page of [10, 99, 100, 9]) {
          assert.equal(
            await nextButtonRect(client, page),
            expected,
            `${name} labels moved the toolbar at page ${page}`,
          );
        }
      },
      ["-view", "single page", "-zoom", "fit page", pdf],
    );
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
