import { writeFileSync } from "node:fs";
import { ControlCommand, type ControlClient, withControlledSumatra } from "./control.ts";
import { makeBookmarkedPdf } from "./toc-tree-sent-click.ts";
import { EXE, makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { clickAt, waitForFrame } from "./win-automation.ts";
import { findVisibleChildWindow } from "./winapi.ts";

async function waitForRows(client: ControlClient, titles: string[]) {
  const rows = await pollUntil(
    async () => String((await client.request(ControlCommand.TestTocRows, []))[1] ?? ""),
    (dump) => {
      const actual = [...dump.matchAll(/^row y=-?\d+ dy=\d+ title=(.*)$/gm)].map((match) => match[1]);
      return titles.every((title, i) => actual[i] === title);
    },
    { error: (dump) => `expected Bookmarks rows ${titles.join(", ")}, got ${dump}` },
  );
  return [...rows.matchAll(/^row y=(-?\d+) dy=(\d+) title=(.*)$/gm)];
}

async function checkDocument(hasOutline: boolean) {
  const name = hasOutline ? "toc-favorites-outline" : "toc-favorites-plain";
  const pdf = tmpPath(`${name}.pdf`);
  writeFileSync(pdf, hasOutline ? makeBookmarkedPdf() : makeBlankPdf(4));
  const appdata = writeAppdata(name, "CheckForUpdates = false\nRestoreSession = false\nUiLanguage = en\n");
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      const invoke = async (command: string) => {
        const [code, output] = await client.request(ControlCommand.TestInvokeCommand, [command]);
        if (code !== 0) {
          throw new Error(`${command} failed. ${output}`);
        }
      };
      await client.waitForRenderIdle();
      if (hasOutline) {
        await waitForRows(client, ["Chapter One"]);
      }

      await client.request(ControlCommand.TestFavoriteNav, ["add", 3]);
      if (!hasOutline) {
        await invoke("CmdToggleBookmarks");
      }
      const titles = ["Favorites", "Page 3"];
      if (hasOutline) {
        titles.push("Chapter One");
      }
      const rows = await waitForRows(client, titles);

      if (USE_NG) {
        await client.request(ControlCommand.TestUiState, ["go", 1]);
      } else {
        const frame = await waitForFrame(proc.pid!);
        const tree = findVisibleChildWindow(frame, "SysTreeView32");
        if (!tree) {
          throw new Error("Bookmarks tree window missing");
        }
        const row = rows[1];
        await clickAt(tree, 60, Number(row[1]) + Math.floor(Number(row[2]) / 2));
      }
      await pollUntil(
        () => client.chapterInfo(),
        (info) => info.page === 3,
        {
          error: (info) => `clicking Page 3 navigated to page ${info.page}`,
        },
      );

      await client.request(ControlCommand.TestFavoriteNav, ["add", 4]);
      await waitForRows(client, ["Favorites", "Page 3", "Page 4", ...titles.slice(2)]);

      await invoke("CmdFavoriteDel");
      await waitForRows(client, ["Favorites", "Page 4", ...titles.slice(2)]);
      await client.request(ControlCommand.TestFavoriteNav, ["goto", 4]);
      await pollUntil(
        () => client.chapterInfo(),
        (info) => info.page === 4,
      );
      await invoke("CmdFavoriteDel");
      if (hasOutline) {
        await waitForRows(client, ["Chapter One"]);
      } else {
        await pollUntil(
          async () => String((await client.request(ControlCommand.TestTocRows, []))[1] ?? ""),
          (dump) => !dump.includes("title=Favorites"),
          { error: (dump) => `Favorites remains after deleting the last favorite: ${dump}` },
        );
      }
    },
    ["-appdata", appdata, pdf],
  );
}

export async function testit(): Promise<void> {
  await checkDocument(true);
  await checkDocument(false);
}

if (import.meta.main) {
  await runStandalone(testit);
}
