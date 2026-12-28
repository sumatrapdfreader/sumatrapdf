// The canvas context menu's Document submenu offered the PDF-only commands
// (Show PDF Info, Encrypt PDF, Compress PDF, Extract/Delete Pages From PDF, ...)
// for every document the mupdf engine renders, so an epub got the whole list.
// The gate used CouldBePDFDoc(), which is true for epub/mobi/fb2/xps/svg too;
// it now asks the engine whether there is really a pdf_document behind the tab.

import { ControlCommand, withControlledSumatra } from "./control.ts";
import { cmdId, EXE, runStandalone } from "./util.ts";
import { sendCommandSync, waitForFrame } from "./win-automation.ts";

const kLayoutCmds = [
  "CmdPdfHeadersFooters",
  "CmdPdfPoster",
  "CmdPdfNup",
  "CmdPdfBooklet",
  "CmdPdfResizePages",
  "CmdPdfAddMargins",
  "CmdPdfReplacePages",
  "CmdPdfEditPageLabels",
];

const kPdfCmds = [
  "CmdPdfShowInfo",
  "CmdPdfCompress",
  "CmdPdfExtractPages",
  "CmdPdfEncrypt",
  "CmdPdfWatermark",
  "CmdPdfAddPageNumbers",
  ...kLayoutCmds,
];

async function vis(client: { request: Function }, cmd: string, surface = "menu"): Promise<string> {
  const res = await client.request(ControlCommand.TestCommandVisibility, [cmd, surface]);
  const raw = String(res[1] ?? "");
  if (res[0] !== 0) {
    throw new Error(`pdf-only-menu-items: ${cmd}: ${raw.trim()}`);
  }
  const m = /vis=(\w+)/.exec(raw);
  return m?.[1] ?? "";
}

export async function testit(): Promise<void> {
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      const frame = await waitForFrame(proc.pid!);
      for (const type of ["pdf", "epub"]) {
        await client.waitForRenderIdle();
        const shown = [];
        for (const cmd of kPdfCmds) {
          const v = await vis(client, cmd);
          if (kLayoutCmds.includes(cmd)) {
            const palette = await vis(client, cmd, "palette");
            const expected = type === "pdf" ? "show" : "hide";
            if (v !== expected || palette !== expected) {
              throw new Error(`pdf-only-menu-items: ${type} ${cmd} menu=${v} palette=${palette}, want ${expected}`);
            }
          }
          if (v === "show") {
            shown.push(cmd);
          }
          // any document MuPDF opened extracts pages to a new PDF (#6509)
          const want = cmd === "CmdPdfExtractPages" ? "show" : "hide";
          if (type === "epub" && v !== want) {
            throw new Error(`pdf-only-menu-items: epub ${cmd} vis=${v}, want ${want}`);
          }
        }
        if (type === "pdf" && shown.length === 0) {
          throw new Error("pdf-only-menu-items: pdf hid every PDF command");
        }
        if (type === "pdf") {
          sendCommandSync(frame, cmdId("CmdPrevTab"));
        }
      }
    },
    ["tests/issue-5846.epub", "tests/issue-1189.pdf"],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
