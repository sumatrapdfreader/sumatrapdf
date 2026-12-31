import assert from "node:assert/strict";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, waitForHome } from "./control.ts";
import { USE_NG, assemblePdf, cmdId, makeBlankPdf, runStandalone, writeAppdata } from "./util.ts";
import {
  findCanvas,
  findChildByClass,
  killAndWait,
  launchControlled,
  ngType,
  sendCommandSync,
  waitForExit,
} from "./win-automation.ts";
import { sendMessage } from "./winapi.ts";

export async function testit(): Promise<void> {
  const dir = writeAppdata(
    "home-metadata",
    `UiLanguage = en
RestoreSession = false
RememberOpenedFiles = true
RememberStatePerDocument = false
CheckForUpdates = false
`,
  );
  const paper = join(dir, "notes.pdf");
  writeFileSync(
    paper,
    assemblePdf(
      [
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> >>",
        "<< /Title (Ocean   Life) /Author (Jane Doe) >>",
      ],
      { trailerExtras: "/Info 4 0 R" },
    ),
    "latin1",
  );
  const files = Array.from({ length: 5 }, (_, i) => join(dir, "notes-" + i + ".pdf"));
  for (const file of files) writeFileSync(file, makeBlankPdf(), "latin1");
  async function save(...paths: string[]) {
    const { proc, client } = await launchControlled(["-appdata", dir, ...paths], { saveSettings: true });
    try {
      await client.waitForRenderIdle();
      await client.request(ControlCommand.TestInvokeCommand, ["WM_CLOSE"]);
      assert.ok(await waitForExit(proc));
    } finally {
      client.close();
      await killAndWait(proc);
    }
    return readFileSync(join(dir, "SumatraPDF-settings.txt"), "utf8");
  }
  const saved = await save(...files, paper);
  assert.match(saved, /DocTitle = Ocean Life/);
  assert.match(saved, /DocAuthor = Jane Doe/);
  for (const query of ["jane", "notes oceAn doe"]) {
    const { proc, client, frame } = await launchControlled(["-appdata", dir]);
    try {
      await waitForHome(client, (h) => h.entries === 6 && h.searchBox, "missing history");
      sendCommandSync(frame, cmdId("CmdFindFirst"));
      await waitForHome(client, (h) => h.searchFocus, "search focus");
      if (USE_NG) await ngType(client, query);
      else {
        const edit = findChildByClass(findCanvas(frame), "Edit");
        for (const ch of query) sendMessage(edit, 0x102, ch.charCodeAt(0), 0);
      }
      await waitForHome(client, (h) => h.entries === 1 && h.path.endsWith("notes.pdf"), query);
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
  writeFileSync(paper, makeBlankPdf(), "latin1");
  assert.doesNotMatch(await save(paper), /Jane Doe|Ocean Life/);
}
if (import.meta.main) await runStandalone(testit);
