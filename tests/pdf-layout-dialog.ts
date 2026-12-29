// Exercise the real edit controls, Enter and the background save in both apps.
// Run: bun tests/pdf-layout-dialog.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { mkdtempSync, readdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { pageLabels, pageText, pdf, size } from "./cli-layout.ts";
import { ControlCommand } from "./control.ts";
import { cmdId, EXE, loadPng, pngPixel, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, pressEnter, sendCommand, waitToolWindow } from "./win-automation.ts";
import {
  captureWindowDCRegionPixels,
  enumChildWindows,
  getClassName,
  getClientRect,
  getControlText,
  getDpiForWindow,
  getWindowRect,
  sendText,
  setWindowPos,
} from "./winapi.ts";

function dialogEdits(dlg: number) {
  const edits: number[] = [];
  enumChildWindows(dlg, (h) => {
    if (getClassName(h) === "Edit") edits.push(h);
    return true;
  });
  return edits.sort((a, b) => getWindowRect(a).top - getWindowRect(b).top);
}

// Typing in Find replaces a short validation message with a translated hint.
// At minimum width this used to push Replace out of the window (#6808).
async function checkReplaceButton(lang: string) {
  const dir = mkdtempSync(tmpPath("replace-"));
  const src = join(dir, "base.pdf");
  writeFileSync(src, pdf(["One"], ["A"]));
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), `UiLanguage = ${lang}\n`);
  const { client, proc, frame } = await launchControlled(["-appdata", dir, src]);
  try {
    await client.waitForRenderIdle();
    sendCommand(frame, cmdId("CmdFindReplace"));
    const dlg = await waitToolWindow(client, proc.pid!, "pdflayout");
    assert.ok(dlg, "Find and Replace");
    const scale = getDpiForWindow(dlg) / 96;
    const dip = (n: number) => Math.round(n * scale);
    const r = getWindowRect(dlg);
    const chrome = r.right - r.left - getClientRect(dlg).right;
    setWindowPos(dlg, r.left, r.top, dip(520) + chrome, r.bottom - r.top);
    await pollUntil(
      () => getClientRect(dlg).right,
      (w) => w === dip(520),
    );
    if (USE_NG) {
      await client.request(ControlCommand.TestToolWindow, ["input", "pdflayout", "char", 97, 0, 0, 0]);
    } else {
      sendText(dialogEdits(dlg)[0]!, "a");
    }
    // Capture across the window (the native RTL DC mirrors the source
    // coordinates). Look for the filled button just below its label.
    const width = dip(520) + chrome;
    const y = r.bottom - r.top - Math.round(chrome / 2) - dip(14);
    await pollUntil(
      () => captureWindowDCRegionPixels(dlg, 0, y, width, 1),
      (data) => {
        if (!data) return false;
        let dark = 0;
        for (let x = dip(16); x < dip(100); x++) {
          const i = (lang === "ar" ? x : width - 1 - x) * 4;
          if (data[i]! + data[i + 1]! + data[i + 2]! < 90) dark++;
        }
        return dark >= dip(50);
      },
      { error: `Replace button missing or clipped in ${lang}` },
    );
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

async function save(cmd: string, title: string, input = "") {
  const dir = mkdtempSync(tmpPath("layout-"));
  const src = join(dir, "base.pdf");
  const original =
    cmd === "CmdPdfPoster"
      ? pdf(["One", "Two"], ["A", "B"], 80, 300, 0, true)
      : pdf(["One", "Two", "Three", "Four", "Five"], ["A", "B", "C", "D", "E"]);
  writeFileSync(src, original);
  if (cmd === "CmdPdfReplacePages") {
    input = join(dir, "revision.pdf");
    writeFileSync(input, pdf(["Updated"], ["B"]));
  }
  if (cmd === "CmdPdfHeadersFooters") {
    writeFileSync(
      join(dir, "SumatraPDF-settings.txt"),
      "UiLanguage = en\nPdfHeadersFooters [\n HeaderLeft = %file\n HeaderRight = %date\n FooterLeft = {n}-{total}\n]\n",
    );
  }
  const { client, proc, frame } = await launchControlled(["-appdata", dir, src]);
  try {
    await client.waitForRenderIdle();
    if (USE_NG) {
      await client.request(ControlCommand.TestInvokeCommand, [cmd]);
      const tool = async (args: (string | number)[]) =>
        String((await client.request(ControlCommand.TestToolWindow, args))[1] ?? "");
      await pollUntil(
        () => tool(["layout", "pdflayout"]),
        (s) => s.includes("label='Cancel'"),
        {
          error: (s) => cmd + " never drew: " + s,
        },
      );
      for (const ch of input) {
        await tool(["input", "pdflayout", "char", ch.charCodeAt(0), 0, 0, 0]);
      }
      await tool(["input", "pdflayout", "key", 13, 0, 0, 0]);
    } else {
      sendCommand(frame, cmdId(cmd));
      const dlg = await waitToolWindow(client, proc.pid!, "pdftool", { title });
      assert.ok(dlg, title);
      const edits = dialogEdits(dlg);
      const first = edits.find(
        (h) =>
          getControlText(h) ===
          (cmd === "CmdPdfReplacePages" ? "" : cmd === "CmdPdfEditPageLabels" || cmd === "CmdPdfPoster" ? "1" : "1-5"),
      );
      assert.ok(first, cmd + JSON.stringify(edits.map((h) => getControlText(h))));
      if (input) sendText(first, input);
      await pressEnter(first);
    }
    const files = await pollUntil(
      () => readdirSync(dir).filter((f) => f.endsWith(".pdf") && !["base.pdf", "revision.pdf"].includes(f)),
      (list) => list.length === 1 && readFileSync(join(dir, list[0]!)).includes("%%EOF"),
      { timeoutMs: 10000, error: (list) => cmd + " failed: " + list },
    );
    assert.deepEqual(readFileSync(src), original);
    return join(dir, files[0]!);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await checkReplaceButton("kr");
  await checkReplaceButton("ar");
  const poster = await save("CmdPdfPoster", "Poster Printing", "1");
  size(poster, 595.28, 841.89);
  const tiles = pageText(poster);
  assert.equal(tiles.length, 4);
  assert.ok(tiles[0]!.includes("One"), tiles[0]);
  for (const [i, text] of tiles.entries()) {
    assert.ok(text.includes("Page 1 Row " + (1 + Math.floor(i / 2)) + "/2 Column " + (1 + (i % 2)) + "/2"), text);
  }
  // The source annotation straddles the vertical seam. The shared strip is
  // visible on both sheets, but must stop before the 24 pt printer margin.
  for (const [page, seam, margin] of [
    [1, 562, 580],
    [2, 33, 12],
  ] as const) {
    const path = poster + page + ".png";
    const render = Bun.spawnSync([EXE, "cli", "render", poster, "--pages", String(page), "--dpi", "72", "-o", path]);
    assert.equal(render.exitCode, 0, render.stderr.toString());
    const image = loadPng(path);
    assert.deepEqual(pngPixel(image, seam, 440), [255, 0, 0]);
    assert.deepEqual(pngPixel(image, margin, 440), [255, 255, 255]);
  }
  const stamped = pageText(await save("CmdPdfHeadersFooters", "Add Headers and Footers", "2,4"));
  assert.deepEqual([stamped[0], stamped[2], stamped[4]], ["One", "Three", "Five"]);
  for (const [index, page] of [2, 4].entries()) {
    const text = stamped[page - 1]!;
    assert.match(text, /base\.pdf/);
    assert.match(text, /\d{4}-\d{2}-\d{2}/);
    assert.ok(text.includes(page + " / 5") && text.includes(index + 1 + "-2"), text);
  }
  const nup = await save("CmdPdfNup", "Multiple Pages per Sheet", "5,2-3");
  assert.deepEqual(pageText(nup), ["Five Two Three"]);
  const booklet = await save("CmdPdfBooklet", "Create Booklet");
  assert.deepEqual(pageText(booklet), ["One", "Two", "Three", "Four Five"]);
  size(booklet, 841.89, 595.28);
  size(await save("CmdPdfResizePages", "Resize Pages"), 595.28, 841.89);
  size(await save("CmdPdfAddMargins", "Add Margins"), 236, 336);
  const duplex = await save("CmdPdfInterleave", "Interleave Pages");
  assert.deepEqual(pageText(duplex), ["One", "Four", "Two", "Five", "Three"]);
  const updated = await save("CmdPdfReplacePages", "Replace Pages from PDF");
  assert.deepEqual(pageText(updated), ["One", "Updated", "Three", "Four", "Five"]);
  const labeled = await save("CmdPdfEditPageLabels", "Edit Page Labels", "2-4");
  assert.deepEqual(pageLabels(labeled), ["A1", "A1", "A2", "A3", "E1"]);
  assert.deepEqual(pageText(labeled), ["One", "Two", "Three", "Four", "Five"]);
  console.log("pdf-layout-dialog: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
