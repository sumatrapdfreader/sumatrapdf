// Read Mode keeps the source PDF open and its page numbers intact. Its tab has
// no file, so the page info bar must not ask for the file's size.
import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { gridPage, pdfOf } from "./cli-markdown-cases.ts";
import { ControlCommand } from "./control.ts";
import { pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

async function withPageInfoBar(pdf: string): Promise<void> {
  const dir = writeAppdata("read-mode-page-info-bar", "PageInfoLocation = bottom\n");
  const { client, proc } = await launchControlled(["-appdata", dir, pdf]);
  const bar = async () => String((await client.request(ControlCommand.TestPageInfoBar, []))[1] ?? "");
  try {
    await client.waitForRenderIdle();
    await pollUntil(bar, (s) => s.includes("place=row") && s.includes("left=read-mode.pdf"));
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleReadMode"]);
    // a debug report ends the app
    await pollUntil(bar, (s) => s.includes("place=row") && !s.includes("read-mode.pdf"));
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("read-mode.pdf");
  const first =
    "BT /F1 10 Tf 72 700 Td (A claim) Tj /F1 6 Tf 4 Ts (1) Tj 0 Ts /F1 10 Tf ( and water is H) Tj " +
    "/F1 6 Tf -2 Ts (2) Tj 0 Ts /F1 10 Tf (O.) Tj ET\n";
  const second =
    "BT /F2 22 Tf 72 770 Td (Market prices) Tj ET\n" +
    gridPage() +
    "BT /F1 10 Tf 72 500 Td (- bread) Tj 0 -14 Td (- milk) Tj ET\n";
  writeFileSync(pdf, pdfOf([first, second, ""]), "latin1");
  const { client, proc } = await launchControlled(["-page", "2", "-view", "single page", pdf]);
  const toggle = "CmdToggleReadMode";
  const invoke = (cmd: string) => client.request(ControlCommand.TestInvokeCommand, [cmd]);
  const tabs = async () => String((await client.request(ControlCommand.TestMarkdownFollowLink, ["", 0]))[1] ?? "");
  const served = async () => String((await client.request(ControlCommand.TestMarkdownServed, []))[1] ?? "");
  const wait = (fn: () => Promise<string>, re: RegExp) =>
    pollUntil(fn, (s) => re.test(s), { error: (s) => "Expected " + re + " in " + s.slice(-600) });
  try {
    await client.waitForRenderIdle();
    await wait(tabs, /current=1 pageNo=2 file=.*read-mode\.pdf/);
    assert.match(
      String((await client.request(ControlCommand.TestCommandVisibility, [toggle, "palette"]))[1]),
      /vis=show/,
    );
    await invoke(toggle);
    const page = await wait(served, /page=2\/3[\s\S]*Apple/);
    assert.match(String((await client.request(ControlCommand.TestCommandVisibility, [toggle, "menu"]))[1]), /vis=show/);
    if (USE_NG) {
      assert.doesNotMatch(
        String((await client.request(ControlCommand.TestCommandVisibility, ["CmdPrint", "menu"]))[1]),
        /vis=show/,
      );
    }
    await wait(
      async () => String((await client.request(ControlCommand.TestMarkdownTocNavigate, [0, 0]))[1]),
      /OK scrollX=/,
    );
    assert.match(page, USE_NG ? /- bread\n- milk/ : /<li>bread<\/li>/);
    assert.match(page, USE_NG ? /\|.*Qty.*\|/ : /<table>/);
    assert.match(page, /3\.25/);
    assert.match(page, USE_NG ? /#+ Market prices/ : /<h\d>Market prices/);
    assert.match(await tabs(), /current=0 pageNo=2 file=.*read-mode\.pdf/);
    assert.match(
      String((await client.request(ControlCommand.TestMarkdownFollowLink, ["other.pdf", 1]))[1]),
      /navigate=0/,
    );
    await invoke("CmdGoToNextPage");
    await wait(served, /page=3\/3[\s\S]*No text on this page/);
    await invoke("CmdGoToFirstPage");
    const text = await wait(served, /page=1\/3[\s\S]*A claim/);
    assert.match(text, /<sup>1<\/sup>.*H<sub>2<\/sub>O/);
    await invoke("CmdPrevTab");
    await wait(tabs, /current=1 pageNo=2 file=.*read-mode\.pdf/);
    await invoke(toggle);
    await wait(served, /page=2\/3[\s\S]*Apple/);
    await invoke("CmdGoToFirstPage");
    await wait(served, /page=1\/3[\s\S]*A claim/);
    await invoke(toggle);
    const state = await wait(tabs, /current=1 pageNo=1 file=.*read-mode\.pdf/);
    assert.doesNotMatch(state, /current=0 pageNo=[1-9]/);
    // Closing the original PDF must not invalidate an open reader.
    await invoke(toggle);
    await wait(served, /page=1\/3[\s\S]*A claim/);
    await invoke("CmdCloseOtherTabs");
    await pollUntil(tabs, (s) => s.includes("current=1 pageNo=1") && !s.includes("read-mode.pdf"));
    await invoke("CmdGoToNextPage");
    await wait(served, /page=2\/3[\s\S]*Apple/);
  } finally {
    client.close();
    await killAndWait(proc);
  }
  await withPageInfoBar(pdf);
}

if (import.meta.main) await runStandalone(testit);
