// Follow an AI reply's internal page link without a live provider.
import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { ControlCommand as C, withControlledSumatra } from "./control.ts";
import { EXE, makeBlankPdf, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";

export async function testit(): Promise<void> {
  const pdf = tmpPath("ai-citations.pdf");
  writeFileSync(pdf, makeBlankPdf(4), "latin1");
  const dir = writeAppdata("ai-citations", "");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      const current = async () => String((await client.request(C.TestMarkdownFollowLink, ["", 0]))[1]);
      const waitForPage = (n: number) =>
        pollUntil(current, (s) => s.includes("current=1 pageNo=" + n + " "), {
          error: (s) => "Expected page " + n + " in " + s,
        });
      async function follow(href: string) {
        const [code] = await client.request(C.TestAIChatReplay, ["jump", href, "citation"]);
        assert.equal(code, 0);
      }
      await waitForPage(1);
      await follow("#page=4");
      await waitForPage(4);
      for (const bad of [
        "#page=0",
        "#page=-1",
        "#page=+2",
        "#page=2x",
        "#page=5",
        "#page=4294967298",
        "#page=",
        "#2",
      ]) {
        await follow(bad);
        assert.match(await current(), /current=1 pageNo=4 /, bad);
      }
      await client.request(C.TestInvokeCommand, ["CmdNavigateBack"]);
      await waitForPage(1);
    },
    ["-appdata", dir, "-view", "single page", pdf],
  );
}
if (import.meta.main) await runStandalone(testit);
