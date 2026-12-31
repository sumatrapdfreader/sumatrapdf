import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { ControlCommand as C } from "./control.ts";
import { illustratedPdf } from "./markdown-archive.ts";
import { pdfOf } from "./cli-markdown-cases.ts";
import { pollUntil, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

async function check(picture: boolean) {
  const file = tmpPath("read-layout.pdf");
  const line = (x: number, y: number, text: string) => `BT /F1 11 Tf ${x} ${y} Td (${text}) Tj ET\n`;
  const pages = Array.from(
    { length: 6 },
    (_, i) =>
      line(60, 762, "Monthly Report " + (i + 1)) +
      line(60, 660, "Western forest") +
      line(340, 635, "Eastern sea") +
      line(60, 485, "Western river") +
      line(340, 460, "Eastern shore") +
      line(60, 120, "A distant paragraph on page " + (i + 1)) +
      line(60, 32, "Confidential") +
      line(280, 15, String(901 + i)),
  );
  writeFileSync(file, picture ? illustratedPdf() : pdfOf(pages), "latin1");
  const { proc, client } = await launchControlled(["-zoom", "200", "-view", "single page", file]);
  try {
    await client.waitForRenderIdle();
    const invoke = (cmd: string) => client.request(C.TestInvokeCommand, [cmd]);
    const served = async () => String((await client.request(C.TestMarkdownServed, []))[1]);
    const tabs = async (href = "") => String((await client.request(C.TestMarkdownFollowLink, [href, href ? 1 : 0]))[1]);
    await invoke("CmdToggleReadMode");
    if (picture) {
      const img = await pollUntil(served, (s) => s.includes("figures=1"), { error: (s) => s.slice(-500) });
      assert.match(img, /Field guide[\s\S]*figure-1-\d+.png[\s\S]*Figure 1. Forest/);
      return;
    }
    await pollUntil(served, (s) => s.includes("Western forest"));
    await invoke("CmdGoToNextPage");
    const page = await pollUntil(served, (s) => s.includes("paragraph on page 2"), { error: (s) => s.slice(-700) });
    assert.doesNotMatch(page, /Monthly Report|Confidential|902/);
    assert.match(page, /Western forest[\s\S]*Western river[\s\S]*Eastern sea[\s\S]*Eastern shore/);
    const link = /paragraph on page 2.*?(source-2-\d+)/.exec(page)?.[1];
    assert.ok(link, page.slice(-600));
    await tabs("source-2-99999");
    assert.match(await tabs(), /current=1 pageNo=2 file=\r?\n/);
    await tabs(link);
    const state = await pollUntil(
      () => tabs(),
      (s) => s.includes("current=1 pageNo=2 file=" + file),
      { error: (s) => s },
    );
    assert.match(state, /current=0 pageNo=2 file=/);
    const bar = String((await client.request(C.TestReadingBar, []))[1]);
    assert.ok(Number(/scrollY=(\d+)/.exec(bar)?.[1]) > 200, bar);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}
export async function testit(): Promise<void> {
  await check(false);
  await check(true);
}
if (import.meta.main) await runStandalone(testit);
