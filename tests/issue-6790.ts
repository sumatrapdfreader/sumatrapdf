// Bulk PDF bookmark deletion. Exercise the actual tree, confirmation and undo.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand as C } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { makePdf } from "./pdf-bookmark-indent.ts";
import { pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import {
  findChildWindow,
  MK_CONTROL,
  MK_LBUTTON,
  MK_SHIFT,
  packCoords,
  postKeyWithModifier,
  postMessage,
  sendMessage,
  VK_CONTROL,
  VK_DELETE,
  VK_ESCAPE,
  VK_RETURN,
  waitForTopWindow,
  WM_COMMAND,
  WM_KEYDOWN,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
} from "./winapi.ts";

async function answer(client: ControlClient, pid: number, yes: boolean) {
  if (USE_NG) {
    await pollUntil(
      async () => String((await client.request(C.TestUiState, []))[1]),
      (s) => s.includes("dialog=1"),
    );
    await client.request(C.TestInput, ["key", yes ? VK_RETURN : VK_ESCAPE, 0]);
  } else {
    const dlg = await waitForTopWindow(pid, "#32770", 4000);
    if (!dlg) throw new Error("no deletion confirmation");
    postMessage(dlg, WM_COMMAND, yes ? 6 : 7, 0);
  }
}

async function checkDeleteAll() {
  const dir = writeAppdata("issue-6790-all", "ShowToc = true\nRestoreSession = false");
  const pdf = join(dir, "all.pdf");
  writeFileSync(pdf, makePdf(184), "latin1");
  const { proc, client } = await launchControlled(["-appdata", dir, pdf]);
  try {
    await client.waitForRenderIdle();
    const invoke = (cmd: string) => client.request(C.TestInvokeCommand, [cmd]);
    // The native Windows command blocks on its modal dialog. ng returns
    // before we send the answer over the same control connection.
    const request = client.request(C.TestTocEditBookmark, ["Page 1", "CmdDeleteAllPdfBookmarks"]);
    if (USE_NG) {
      await request;
      await answer(client, proc.pid!, true);
    } else {
      await Promise.all([request, answer(client, proc.pid!, true)]);
    }
    const outline = async () =>
      String((await client.request(C.TestTocEditBookmark, ["Page 1", "CmdOutdentPdfBookmark"]))[1]);
    const empty = (s: string) => s.includes("ERROR no-toc");
    await pollUntil(outline, empty);
    await invoke("CmdUndo");
    await pollUntil(outline, (s) => (s.match(/\|page=/g) ?? []).length === 184);
    await invoke("CmdRedo");
    await pollUntil(outline, empty);
    await invoke("CmdSaveAnnotations");
    await pollUntil(async () => String((await client.request(C.TestGetToc, [pdf]))[1]), empty);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const dir = writeAppdata("issue-6790", "ShowToc = true\nRestoreSession = false");
  const pdf = join(dir, "bookmarks.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-view", "single page", pdf]);
  try {
    await client.waitForRenderIdle();
    const tree = USE_NG ? 0 : findChildWindow(frame, "SysTreeView32");
    if (!USE_NG && !tree) throw new Error("no bookmarks tree");
    const invoke = (cmd: string) => client.request(C.TestInvokeCommand, [cmd]);
    const rows = (want: string) =>
      pollUntil(
        async () => String((await client.request(C.TestTocRows, []))[1]),
        (s) =>
          [...s.matchAll(/row y=\d+ dy=\d+ title=([A-D])/g)].map((m) => m[1]).join("") === want &&
          (!USE_NG || !want || (s.includes("origin=") && !s.includes("laidOutDx=0 "))),
        { error: (s) => "expected bookmarks " + want + ", got " + s },
      );
    async function click(title: string, mod = 0) {
      const dump = await rows("ABCD");
      const origin = /origin=(-?\d+),(-?\d+)/.exec(dump);
      const x = 55 + (USE_NG ? Number(origin![1]) : 0);
      const row = [...dump.matchAll(/row y=(\d+) dy=(\d+) title=([A-D])/g)].find((m) => m[3] === title)!;
      const y = Number(row[1]) + Math.floor(Number(row[2]) / 2) + (USE_NG ? Number(origin![2]) : 0);
      if (USE_NG) {
        const flags = mod === MK_SHIFT ? 2 : mod === MK_CONTROL ? (IS_MAC ? 8 : 1) : 0;
        await client.request(C.TestInput, ["click", x, y, 0, flags]);
      } else {
        sendMessage(tree, WM_LBUTTONDOWN, MK_LBUTTON | mod, packCoords(x, y));
        sendMessage(tree, WM_LBUTTONUP, mod, packCoords(x, y));
      }
    }
    async function del(yes: boolean) {
      if (USE_NG) {
        await client.request(C.TestInput, ["key", VK_DELETE, 0]);
      } else {
        postMessage(tree, WM_KEYDOWN, VK_DELETE, 1);
      }
      await answer(client, proc.pid!, yes);
    }
    await click("A");
    await click("C", MK_SHIFT);
    await click("B", MK_CONTROL);
    if ((await client.chapterInfo()).page !== 1) throw new Error("selection navigated");
    await del(false);
    await rows("ABCD");
    await del(true);
    await rows("BD");
    await invoke("CmdUndo");
    await rows("ABCD");
    await invoke("CmdRedo");
    await rows("BD");
    await invoke("CmdSaveAnnotations");
    await pollUntil(
      async () => String((await client.request(C.TestGetToc, [pdf]))[1]).trim(),
      (s) => s === "B|page=2\nD|page=4",
      { error: (s) => "wrong saved outline: " + s },
    );
    await rows("BD");
    if (USE_NG) {
      await client.request(C.TestInput, ["key", 65, IS_MAC ? 16 : 1]);
    } else {
      const release = postKeyWithModifier(tree, 65, VK_CONTROL);
      try {
        await client.waitForRenderIdle();
      } finally {
        release();
      }
    }
    await del(true);
    await rows("");
    await invoke("CmdUndo");
    await rows("BD");
  } finally {
    client.close();
    await killAndWait(proc);
  }
  await checkDeleteAll();
}

if (import.meta.main) await runStandalone(testit);
