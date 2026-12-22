// The overlay's reveal band and toolbar must both stay over the canvas in RTL.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { IS_WIN } from "./host";
import { ControlCommand } from "./control";
import { assemblePdf, makePdf, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util";
import { findChildByClass, killAndWait, launchControlled } from "./win-automation";
import {
  canMoveCursor,
  getCursorPos,
  getWindowRect,
  HWND_TOPMOST,
  isWindowVisible,
  setCursorPos,
  setWindowPos,
  SWP_NOMOVE,
  SWP_NOSIZE,
} from "./winapi";

async function checkOverlay(lang: string, bottom: boolean) {
  const position = bottom ? "bottom" : "top";
  const dir = writeAppdata(
    "issue-6749",
    `Toolbar = overlay\nToolbarPosition = ${position}\nShowToc = true\nSidebarDx = 230\n`,
  );
  const pdf = join(dir, "a.pdf");
  writeFileSync(pdf, makePdf(2, 600, bottom ? 1 : 0, 0), "latin1");
  setCursorPos(0, 0);
  const { proc, client, frame } = await launchControlled([
    "-appdata",
    dir,
    "-lang",
    lang,
    "-window-pos",
    "960x480@40x40",
    pdf,
  ]);
  try {
    await client.waitForRenderIdle();
    setWindowPos(frame, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE, HWND_TOPMOST);
    const toolbar = findChildByClass(frame, "SUMATRA_VIRT_TOOLBAR");
    const canvas = getWindowRect(findChildByClass(frame, "SUMATRA_PDF_CANVAS"));
    const waitVisible = (visible: boolean) =>
      pollUntil(
        () => isWindowVisible(toolbar),
        (v) => v === visible,
        { error: `${lang} ${position}: expected toolbar visible=${visible}` },
      );
    await waitVisible(false);
    const x = Math.floor((canvas.left + canvas.right) / 2);
    const initial = getWindowRect(toolbar);
    setCursorPos(x, bottom ? canvas.bottom - (initial.bottom - initial.top) : canvas.top + 3);
    await waitVisible(true);
    const bar = getWindowRect(toolbar);
    if (Math.abs(bar.left + bar.right - canvas.left - canvas.right) > 1) {
      throw new Error(`${lang} ${position}: toolbar not centered over canvas`);
    }
    setCursorPos(0, 0);
    await waitVisible(false);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

// The Hebrew outline keeps its chevrons on the right even in an English window.
async function checkNgLayout() {
  const prefs = (lang: string) =>
    `UiLanguage = ${lang}\nUseTabs = true\nShowMenubarWithTabs = true\nToolbar = show\nShowToc = true\nSidebarDx = 230\n`;
  const dir = writeAppdata("issue-6749-ng", prefs("en"));
  const pdf = join(dir, "a.pdf");
  writeFileSync(
    pdf,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R /Outlines 5 0 R /PageMode /UseOutlines >>",
      "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
      "<< /Type /Outlines /Count 2 /First 6 0 R /Last 6 0 R >>",
      "<< /Title <FEFF05E905DC05D505DD> /Parent 5 0 R /First 7 0 R /Last 7 0 R /Count 1 /Dest [3 0 R /Fit] >>",
      "<< /Title <FEFF05E905E005D9> /Parent 6 0 R /Dest [4 0 R /Fit] >>",
    ]),
    "latin1",
  );
  const { proc, client } = await launchControlled(["-appdata", dir, "-window-pos", "1100x610@40x40", pdf]);
  try {
    await client.waitForRenderIdle();
    const read = async (cmd: ControlCommand) => String((await client.request(cmd, []))[1]);
    for (const lang of ["en", "ar", "en", "he", "en", "ku", "en", "fa", "en"]) {
      const rtl = lang !== "en";
      writeFileSync(join(dir, "SumatraPDF-settings.txt"), prefs(lang));
      const row = await pollUntil(
        async () => {
          const layout = await client.layout();
          const icon = layout.nodes.find((n) => n.path === "caption/0/0");
          const tabs = [...(await read(ControlCommand.TestTabWidths)).matchAll(/at x=(\d+)/g)];
          const toc = /rowDy=(\d+) width=(\d+).*origin=(\d+),(\d+)/.exec(await read(ControlCommand.TestTocRows));
          if (!icon || tabs.length !== 2 || !toc) return null;
          if (
            icon.rect.x > layout.items.frame.rect.dx / 2 !== rtl ||
            Number(tabs[0][1]) > Number(tabs[1][1]) !== rtl ||
            Number(toc[3]) > layout.items.canvas.rect.x !== rtl
          )
            return null;
          return { x: Number(toc[3]) + Number(toc[2]) - 14, y: Number(toc[4]) + Math.floor(Number(toc[1]) / 2) };
        },
        Boolean,
        { error: `${lang}: caption, tabs or sidebar on wrong side` },
      );
      for (const count of [1, 2]) {
        await client.request(ControlCommand.TestInput, ["click", row!.x, row!.y, 0, 0]);
        await pollUntil(
          () => read(ControlCommand.TestUiState),
          (s) => s.includes(`tocRows=${count}`),
          { error: `${lang}: expected ${count} visible bookmarks` },
        );
      }
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  if (USE_NG) return checkNgLayout();
  if (!canMoveCursor()) return;
  const cursor = getCursorPos();
  try {
    for (const lang of ["en", "ar", "he", "ku", "fa"]) {
      await checkOverlay(lang, false);
    }
    await checkOverlay("ar", true);
  } finally {
    setCursorPos(cursor.x, cursor.y);
  }
}

if (import.meta.main) await runStandalone(testit);
