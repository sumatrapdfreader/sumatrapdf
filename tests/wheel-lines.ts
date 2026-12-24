import { strict as assert } from "node:assert";
import { resolve } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, USE_NG, runStandalone, writeAppdata } from "./util.ts";
import { canvasBox, ngInput } from "./win-automation.ts";

const pdf = resolve("ext/a-zlib/zlib.3.pdf");

export async function testit(): Promise<void> {
  if (!USE_NG) return;
  let notch = 0;
  for (const [view, smooth] of [
    ["continuous", false],
    ["continuous", true],
    ["single page", false],
  ] as const) {
    const dir = writeAppdata(
      `wheel-lines-${view}-${smooth}`,
      `SmoothScroll = ${smooth}\nScrollLineAmount = 10\nScrollEdgeTurnsPage = true\n`,
    );
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        const box = await canvasBox(client, 0);
        const x = box.x + (box.w >> 1);
        const y = box.y + (box.h >> 1);
        const wheel = (delta: number) => ngInput(client, ["wheel", x, y, delta, 0]);
        const pos = async () => {
          await client.waitForRenderIdle();
          const layout = String((await client.request(ControlCommand.TestLayout))[1]);
          const m = /scrollV pos=(\d+)/.exec(layout);
          assert(m, layout);
          return Number(m[1]);
        };
        if (view === "single page") {
          const first = (await client.chapterInfo()).page;
          await client.request(ControlCommand.TestInvokeCommand, ["WM_VSCROLL", 7]);
          assert((await pos()) > 0);
          await wheel(-120);
          await client.waitForRenderIdle();
          assert.equal((await client.chapterInfo()).page, first + 1, "one notch at the bottom turns one page");
          await ngInput(client, ["wheelxy-start", x, y, 60, 0]);
          await client.waitForRenderIdle();
          assert.equal((await client.chapterInfo()).page, first + 1, "a fractional step at the top stays on the page");
          return;
        }

        // Measure a notch because the OS controls the number of lines.
        const start = await pos();
        await wheel(-120);
        if (!smooth) notch = (await pos()) - start;
        assert(notch > 0);
        assert.equal(await pos(), start + notch);
        // Both events contribute even while the first animation is in flight.
        await wheel(-240);
        await wheel(-120);
        assert.equal(await pos(), start + 4 * notch);
        await ngInput(client, ["wheelxy-start", x, y, 60, 0]);
        await ngInput(client, ["wheelxy", x, y, 60, 0]);
        assert.equal(await pos(), start + 3 * notch, "two half notches retain the fractional line");
        await wheel(480);
        assert.equal(await pos(), 0, "clamp at top");
      },
      ["-appdata", dir, "-view", view, "-zoom", "250", pdf],
    );
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
