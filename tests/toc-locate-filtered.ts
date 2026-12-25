// "Expand to Current Page" must find the current page's bookmark also when the
// bookmarks are filtered (it looked only in the filtered tree) or when the
// sidebar shows another view. The button in the Bookmarks header does the same.
//
// Run: bun tests/toc-locate-filtered.ts [--no-build] [-ng]

import { writeFileSync } from "node:fs";
import { ControlCommand, type ControlClient } from "./control.ts";
import { assemblePdf, cmdId, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { clickAt, killAndWait, launchControlled, ngKey, ngType, sendCommandSync } from "./win-automation.ts";
import { findChildWindow, sendText } from "./winapi.ts";

const name = "toc-locate-filtered";
const VK_ESCAPE = 0x1b;
const kTarget = "Beta deep";
const kAll = `Alpha,Gamma,Beta,${kTarget}`;

// Alpha and Gamma (page 1); Beta (page 2), collapsed, with Beta deep (page 3)
// inside. One or two top-level bookmarks would start expanded
function makePdf(): string {
  const page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /Outlines 6 0 R >>",
    "<< /Type /Pages /Count 3 /Kids [3 0 R 4 0 R 5 0 R] >>",
    page,
    page,
    page,
    "<< /Type /Outlines /First 7 0 R /Last 8 0 R /Count 3 >>",
    "<< /Title (Alpha) /Parent 6 0 R /Next 10 0 R /Dest [3 0 R /Fit] >>",
    "<< /Title (Beta) /Parent 6 0 R /Prev 10 0 R /First 9 0 R /Last 9 0 R /Count -1 /Dest [4 0 R /Fit] >>",
    `<< /Title (${kTarget}) /Parent 8 0 R /Dest [5 0 R /Fit] >>`,
    "<< /Title (Gamma) /Parent 6 0 R /Prev 7 0 R /Next 8 0 R /Dest [3 0 R /Fit] >>",
  ]);
}

async function tocTitles(client: ControlClient): Promise<string> {
  const raw = String((await client.request(ControlCommand.TestTocRows, []))[1] ?? "");
  return [...raw.matchAll(/ title=(.*)/g)].map((m) => m[1]!.trim()).join(",");
}

async function waitTitles(client: ControlClient, what: string, ok: (titles: string) => boolean): Promise<void> {
  await pollUntil(() => tocTitles(client), ok, { error: (t) => `${name}: ${what}: bookmarks shown: '${t}'` });
}

async function sidebarState(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestSidebarThumbnails, []))[1] ?? "");
}

async function setFilter(client: ControlClient, text: string): Promise<void> {
  if (!USE_NG) {
    // the only edit in the panel that shows the bookmarks
    const panel = +(/ top=(\d+),1,bookmarks,/.exec(await sidebarState(client))?.[1] ?? 0);
    const edit = panel ? findChildWindow(panel, "Edit") : 0;
    if (!edit) {
      throw new Error(`${name}: no bookmark filter`);
    }
    sendText(edit, text);
    return;
  }
  await client.request(ControlCommand.TestUiState, ["focus"]);
  await ngKey(client, VK_ESCAPE);
  await pollUntil(
    async () => String((await client.request(ControlCommand.TestSelectTextKeyboard, []))[1] ?? ""),
    (s) => /textFocused=1 textLabel=Search Bookmarks/.test(s),
    { error: (s) => `${name}: filter not focused: ${s}` },
  );
  await ngType(client, text);
}

export async function testit(): Promise<void> {
  const pdf = tmpPath(`${name}.pdf`);
  writeFileSync(pdf, makePdf(), "latin1");
  const appdata = writeAppdata(`${name}-settings`, "NoHomeTab = true\nShowToc = true\nShowFavorites = false\n");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf]);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    await waitTitles(client, "at start", (t) => t === "Alpha,Gamma,Beta");
    sendCommandSync(frame, cmdId("CmdGoToLastPage"));
    await client.waitForRenderIdle();

    await setFilter(client, "alpha");
    await waitTitles(client, "filtered", (t) => t === "Alpha");
    sendCommandSync(frame, cmdId("CmdExpandToCurrentPage"));
    await waitTitles(client, "the command with a filter", (t) => t === kAll);

    await setFilter(client, "alpha");
    await waitTitles(client, "filtered again", (t) => t === "Alpha");
    const raw = await sidebarState(client);
    const m = / top=(\d+),1,bookmarks,.* locate=(\d+),(\d+),(\d+),(\d+)/.exec(raw);
    if (!m || +m[4]! <= 0) {
      throw new Error(`${name}: no locate button: ${raw}`);
    }
    await clickAt(+m[1]!, +m[2]! + (+m[4]! >> 1), +m[3]! + (+m[5]! >> 1));
    await waitTitles(client, "the button with a filter", (t) => t === kAll);

    // Thumbnails instead of Bookmarks
    sendCommandSync(frame, cmdId("CmdToggleBookmarks"));
    sendCommandSync(frame, cmdId("CmdToggleThumbnails"));
    await pollUntil(
      () => sidebarState(client),
      (s) => /thumbnails=1/.test(s) && !/=\d+,1,bookmarks,/.test(s),
      { error: (s) => `${name}: thumbnails not shown alone: ${s}` },
    );
    sendCommandSync(frame, cmdId("CmdExpandToCurrentPage"));
    await pollUntil(
      () => sidebarState(client),
      (s) => /=\d+,1,bookmarks,/.test(s),
      { error: (s) => `${name}: the command did not show the bookmarks: ${s}` },
    );
    await waitTitles(client, "the command from thumbnails", (t) => t.includes(kTarget));
    console.log(`${name}: OK`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
