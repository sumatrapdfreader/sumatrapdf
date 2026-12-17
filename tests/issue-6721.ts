// Test for https://github.com/sumatrapdfreader/sumatrapdf/issues/6721
//
// "Save the file as displayed": Adjust PDF Pages starts with the view's
// rotation and mirroring, on all pages, so Save PDF writes what is shown. The
// view mirrors after rotating, the adjustment flips before: a page on its side
// and mirrored needs the opposite angle.
//
// Run: bun tests/issue-6721.ts [-ng] [--no-build]

import { existsSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { assemblePdf, EXE, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { pressEnter } from "./win-automation.ts";
import { enumWindows, findChildWindow, getWindowPid, getWindowText, isWindowVisible, VK_RETURN } from "./winapi.ts";

// both pages are 200x300 with a red 40x60 box in the top left corner; want is
// the saved pages' size and where the box is on them
const CASES: { cmds: string[]; want: number[] }[] = [
  { cmds: ["CmdRotateRight", "CmdRotateRight"], want: [200, 300, 160, 240, 200, 300] },
  { cmds: ["CmdRotateLeft"], want: [300, 200, 0, 160, 60, 200] },
  { cmds: ["CmdToggleMirror"], want: [200, 300, 160, 0, 200, 60] },
  { cmds: ["CmdRotateRight", "CmdToggleMirror"], want: [300, 200, 0, 0, 60, 40] },
];

function makeSrcPdf(): string {
  const content = "1 0 0 rg 0 240 40 60 re f";
  const page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] /Contents 5 0 R >>";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
    page,
    page,
    `<< /Length ${content.length} >>\nstream\n${content}\nendstream`,
  ]);
}

// the page's size and the box of the red on it, in points
function redOnPage(pdf: string, pageNo: number): number[] {
  const bmp = tmpPath("issue-6721.bmp");
  const r = Bun.spawnSync([EXE, "cli", "render", pdf, "-o", bmp, "--dpi", "72", "--pages", String(pageNo)]);
  if (r.exitCode !== 0) {
    throw new Error(`issue-6721: can't render the saved PDF: ${r.stderr.toString()}`);
  }
  const b = readFileSync(bmp);
  rmSync(bmp, { force: true });
  const start = b.readUInt32LE(10);
  const w = b.readInt32LE(18);
  const rows = b.readInt32LE(22); // negative: top row first
  const h = Math.abs(rows);
  const bytes = b.readUInt16LE(28) / 8;
  const stride = (w * bytes + 3) & ~3;
  const box = [w, h, 0, 0];
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = start + (rows > 0 ? h - 1 - y : y) * stride + x * bytes;
      if (b[i + 2]! > 180 && b[i + 1]! < 80 && b[i]! < 80) {
        box[0] = Math.min(box[0]!, x);
        box[1] = Math.min(box[1]!, y);
        box[2] = Math.max(box[2]!, x + 1);
        box[3] = Math.max(box[3]!, y + 1);
      }
    }
  }
  return [w, h, ...box];
}

async function invoke(client: ControlClient, cmd: string): Promise<void> {
  const [code, out] = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
  if (code !== 0) {
    throw new Error(`issue-6721: ${cmd} failed: ${out}`);
  }
}

// opens Adjust PDF Pages and saves without changing anything in it
async function saveAsShown(client: ControlClient, pid: number): Promise<void> {
  await invoke(client, "CmdAdjustPdfPages");
  if (USE_NG) {
    const window = "pdfadjustpages";
    const tool = ControlCommand.TestToolWindow;
    await pollUntil(
      async () => String((await client.request(tool, ["layout", window]))[1] ?? ""),
      (s) => s.split("\n").some((line) => line.includes("label='Save PDF'") && !line.includes("disabled=1")),
      { error: "issue-6721: Save PDF isn't enabled" },
    );
    await client.request(tool, ["input", window, "key", VK_RETURN]);
    return;
  }
  const dlg = await pollUntil(
    () => {
      let found = 0;
      enumWindows((hwnd) => {
        if (getWindowPid(hwnd) === pid && isWindowVisible(hwnd) && getWindowText(hwnd) === "Adjust PDF Pages") {
          found = hwnd;
        }
        return !found;
      });
      return found;
    },
    Boolean,
    { error: "issue-6721: Adjust PDF Pages didn't open" },
  );
  await pressEnter(findChildWindow(dlg, "Edit"));
}

export async function testit(): Promise<void> {
  const bad: string[] = [];
  for (const [i, c] of CASES.entries()) {
    const src = tmpPath(`issue-6721-${i}.pdf`);
    const saved = tmpPath(`issue-6721-${i}.1.pdf`);
    rmSync(saved, { force: true });
    writeFileSync(src, makeSrcPdf(), "latin1");
    try {
      await withControlledSumatra(
        EXE,
        async (client, proc) => {
          await client.waitForRenderIdle();
          for (const cmd of c.cmds) {
            await invoke(client, cmd);
          }
          await saveAsShown(client, proc.pid!);
          await pollUntil(() => existsSync(saved), Boolean, { error: `issue-6721: ${c.cmds}: nothing was saved` });
          await client.waitForRenderIdle();
        },
        [src],
      );
      for (const pageNo of [1, 2]) {
        const got = redOnPage(saved, pageNo);
        if (c.want.some((v, k) => Math.abs(v - got[k]!) > 1)) {
          bad.push(`${c.cmds.join(" + ")}: page ${pageNo} is ${got}, want ${c.want}`);
        }
      }
    } finally {
      rmSync(src, { force: true });
      rmSync(saved, { force: true });
    }
  }
  if (bad.length > 0) {
    throw new Error(`issue-6721: the saved PDF isn't what was shown:\n${bad.join("\n")}`);
  }
  console.log("issue-6721: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
