import { ControlCommand, type ControlClient } from "./control.ts";
import { assemblePdf, cmdId, makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { findCanvas, findSubMenu, killAndWait, launchControlled, readContextMenuTree } from "./win-automation.ts";

const SETTINGS = `ShowToc = false
AlwaysShowSidebar = false
RestoreSession = false
CheckForUpdates = false
Shortcuts [
    [
        Cmd = CmdToggleBookmarks
        ToolbarText = Toggle Bookmarks Test
    ]
]
`;

async function state(client: ControlClient, cmd: ControlCommand, args: (string | number)[] = []): Promise<string> {
  const [code, raw] = await client.request(cmd, args);
  if (code !== 0) throw new Error(`${ControlCommand[cmd]} failed: ${raw}`);
  return String(raw);
}

function bookmarksButtonState(toolbar: string): string | undefined {
  return /^button-enabled idx=\d+ enabled=(\d) text=Toggle Bookmarks Test$/m.exec(toolbar)?.[1];
}

async function panels(client: ControlClient): Promise<string> {
  const raw = await state(client, ControlCommand.TestSidebarThumbnails);
  return [...raw.matchAll(/\b(top|middle|bottom)=-?\d+,1,(\w+),/g)]
    .map(([, slot, view]) => `${slot}=${view}`)
    .join(" ");
}

async function expectPanels(client: ControlClient, want: string): Promise<void> {
  await pollUntil(
    () => panels(client),
    (actual) => actual === want,
    {
      error: (actual) => `Expected panels ${JSON.stringify(want)}, got ${JSON.stringify(actual)}`,
    },
  );
}

async function bookmarksMenuState(client: ControlClient, frame: number): Promise<string> {
  if (USE_NG) {
    const raw = await state(client, ControlCommand.TestMainMenu);
    const entry = raw
      .split("\n")
      .map((row) => row.split("\t"))
      .find((row) => row[2] === "CmdToggleBookmarks");
    if (!entry) return "hidden";
    return entry[3] === "1" ? "disabled" : "enabled";
  }
  const menu = await readContextMenuTree(findCanvas(frame));
  const item = findSubMenu(menu, "Show")?.items?.find((entry) => entry.text === "Bookmarks");
  if (!item) return "hidden";
  return item.disabled ? "disabled" : "enabled";
}

async function checkPdf(path: string, appdata: string, defaultView: "bookmarks" | "thumbnails"): Promise<void> {
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, path]);
  try {
    await client.waitForRenderIdle();
    const hasBookmarks = defaultView === "bookmarks";
    const menu = await bookmarksMenuState(client, frame);
    const toolbar = await state(client, ControlCommand.TestToolbarButtons);
    const wantMenu = hasBookmarks ? "enabled" : "disabled";
    const toolbarEnabled = bookmarksButtonState(toolbar);
    if (menu !== wantMenu || toolbarEnabled !== String(Number(hasBookmarks))) {
      throw new Error(`Incorrect Bookmarks availability with ${defaultView}: menu=${menu}, toolbar=${toolbarEnabled}`);
    }
    if (new RegExp(`^idx=\\d+ cmd=${cmdId("CmdToggleSidebar")} hidden=0 `, "m").test(toolbar)) {
      throw new Error("Toggle Sidebar is on the default toolbar");
    }

    const toggle = () => state(client, ControlCommand.TestInvokeCommand, ["CmdToggleSidebar"]);
    await expectPanels(client, "");
    await toggle();
    await expectPanels(client, `top=${defaultView}`);
    if (hasBookmarks) {
      await state(client, ControlCommand.TestInvokeCommand, ["CmdToggleThumbnails"]);
      await state(client, ControlCommand.TestInvokeCommand, ["CmdFavoriteToggle"]);
    }
    const before = await panels(client);
    if (hasBookmarks && before !== "top=bookmarks middle=favorites bottom=thumbnails") {
      throw new Error(`Could not open all three sidebar panels: ${before}`);
    }
    await toggle();
    await expectPanels(client, "");
    await toggle();
    await expectPanels(client, before);

    if (!hasBookmarks) {
      const readButton = async () => bookmarksButtonState(await state(client, ControlCommand.TestToolbarButtons));
      await state(client, ControlCommand.TestFavoriteNav, ["add", 1]);
      await pollUntil(readButton, (enabled) => enabled === "1", { error: "First favorite didn't enable Bookmarks" });
      await state(client, ControlCommand.TestInvokeCommand, ["CmdFavoriteDel"]);
      await pollUntil(readButton, (enabled) => enabled === "0", {
        error: "Deleting the last favorite didn't disable Bookmarks",
      });
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const plain = tmpPath("issue-6647-plain.pdf");
  await Bun.write(plain, makeBlankPdf(2));
  const outlined = tmpPath("issue-6647-outlined.pdf");
  await Bun.write(
    outlined,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >>",
      "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
      "<< /Type /Outlines /First 5 0 R /Last 5 0 R /Count 1 >>",
      "<< /Title (Chapter) /Parent 4 0 R /Dest [3 0 R /Fit] >>",
    ]),
  );
  await checkPdf(plain, writeAppdata("issue-6647-plain-settings", SETTINGS), "thumbnails");
  await checkPdf(outlined, writeAppdata("issue-6647-outlined-settings", SETTINGS), "bookmarks");
}

if (import.meta.main) {
  await runStandalone(testit);
}
