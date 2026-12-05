// The two generated PDFs contain solid fills so even a single sample in the
// middle of the canvas can distinguish either document from a blank viewport.
import { mkdirSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { IS_WIN } from "./host.ts";
import { assemblePdf, cmdId, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { findCanvas, killAndWait, launchControlled, sendCommand } from "./win-automation.ts";
import { CLR_INVALID, getClientRect, readWindowDCColumn, showWindow, SW_MAXIMIZE } from "./winapi.ts";

const LIGHT_BACKGROUND = 0xf2f2f2;
const SETTINGS = `Theme = Light
DocumentColorsFollowTheme = off
CheckForUpdates = false
UseTabs = true
`;

function solidPage(rgb: string): string {
  const content = `${rgb} rg 0 0 612 792 re f\n`;
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R >>",
    `<< /Length ${content.length} >>\nstream\n${content}endstream`,
  ]);
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) {
    console.log("SKIP issue-6663: this test samples the original Win32 canvas");
    return;
  }

  const dir = tmpPath("issue-6663");
  mkdirSync(dir, { recursive: true });
  const firstPdf = join(dir, "yellow.pdf");
  const secondPdf = join(dir, "blue.pdf");
  writeFileSync(firstPdf, solidPage("1 .9 .3"), "latin1");
  writeFileSync(secondPdf, solidPage(".3 .9 1"), "latin1");
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), SETTINGS);

  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-zoom", "fit page", firstPdf, secondPdf]);
  try {
    showWindow(frame, SW_MAXIMIZE);
    await client.setNotificationsEnabled(false);
    await client.waitForRenderIdle();
    const canvas = findCanvas(frame);
    const rect = getClientRect(canvas);
    const x = Math.floor(rect.right / 2);
    const y = Math.floor(rect.bottom / 2);
    const sample = () => readWindowDCColumn(canvas, x, y, 1)[0]!;
    const readPage = (other: number) =>
      pollUntil(
        sample,
        (color) => color !== CLR_INVALID && color !== other && color !== LIGHT_BACKGROUND && color !== 0xffffff,
        { error: "Could not sample a rendered page in the canvas" },
      );

    // Warm both tabs and measure their page colors before testing transitions.
    const second = await readPage(0);
    const prev = cmdId("CmdPrevTab");
    const next = cmdId("CmdNextTab");
    sendCommand(frame, prev);
    const first = await readPage(second);
    await client.waitForRenderIdle();

    for (let i = 0; i < 30; i++) {
      const selectNext = i % 2 === 0;
      const expected = selectNext ? second : first;
      sendCommand(frame, selectNext ? next : prev);
      // Sample without yielding while the posted command runs in the app.
      const deadline = performance.now() + 80;
      let color = CLR_INVALID;
      do {
        color = sample();
        if (color === LIGHT_BACKGROUND) {
          throw new Error(`The canvas flashed the window background on PDF tab switch ${i + 1}`);
        }
      } while (color !== expected && performance.now() < deadline);
      if (color !== expected) {
        await pollUntil(sample, (value) => value === expected, { error: "The switched PDF did not paint" });
      }
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
