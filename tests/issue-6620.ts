// Merge PDF must paint the visible part of a thumbnail row at the bottom.
import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { assemblePdf, EXE, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { captureWindowPixels, getWindowRect, setProcessDpiAware, setWindowPos } from "./winapi.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  setProcessDpiAware();

  const pdf = tmpPath("issue-6620.pdf");
  const stream = "1 0 0 rg 0 0 612 792 re f";
  const pages = Array.from({ length: 18 }, (_, i) => `${i + 4} 0 R`);
  writeFileSync(
    pdf,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      `<< /Type /Pages /Count ${pages.length} /Kids [${pages.join(" ")}] >>`,
      `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`,
      ...pages.map(() => "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 3 0 R >>"),
    ]),
    "latin1",
  );
  const appdata = writeAppdata("issue-6620", "Theme = Light\nDocumentColorsFollowTheme = off\n");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await client.setNotificationsEnabled(false);
      await client.request(ControlCommand.TestInvokeCommand, ["CmdMergePDF"]);
      const state = async () => String((await client.request(ControlCommand.TestMergePdf, ["", "", 0]))[1]);
      const opened = await pollUntil(state, (s) => /hwnd=\d+/.test(s));
      const hwnd = Number(/hwnd=(\d+)/.exec(opened)![1]);
      const rect = getWindowRect(hwnd);
      // The compact dialog leaves room for one full row and part of another.
      if (!setWindowPos(hwnd, rect.left, rect.top, rect.right - rect.left, 505)) {
        throw new Error("Could not set the compact Merge PDF dialog size");
      }
      const layout = await state();
      const cell = /rects=0:(\d+),(\d+),(\d+),(\d+)/.exec(layout);
      if (!cell) throw new Error(`Missing the first thumbnail cell in ${layout}`);
      const x = +cell[1]! + Math.floor(+cell[3]! / 2);
      const firstY = +cell[2]! + 45;
      const secondY = firstY + +cell[4]! + 26 + 28; // thumbnail height, label, row gap
      const sample = () => {
        const shot = captureWindowPixels(hwnd);
        if (!shot || secondY >= shot.h) throw new Error("Partial row is outside the capture");
        const red = (y: number) => {
          const i = (y * shot.w + x) * 4;
          return shot.data[i + 2]! > 200 && shot.data[i + 1]! < 30 && shot.data[i]! < 30;
        };
        return { first: red(firstY), second: red(secondY) };
      };
      await pollUntil(sample, ({ first, second }) => first && second, {
        error: ({ first, second }) => `Expected red thumbnails in both visible rows. First ${first}, second ${second}.`,
      });
    },
    ["-appdata", appdata, pdf],
    { env: { ...process.env, SUMATRA_DPI_OVERRIDE: "100" } },
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
