// #6830: two named reading positions may coincide and then diverge.
import assert from "node:assert/strict";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand as C } from "./control.ts";
import { favNav, ngDriver, origDriver } from "./edit-favorites.ts";
import { favoritesMenuIds } from "./favorites-menu.ts";
import { cmdId, makeBlankPdf, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { canvasBox, findCanvas, killAndWait, launchControlled, ngInput, waitForExit } from "./win-automation.ts";
import { clientToScreen, packCoords, sendMessage, WM_COMMAND, WM_MOUSEWHEEL } from "./winapi.ts";

export async function testit(): Promise<void> {
  const pdf = tmpPath("floating.pdf");
  writeFileSync(pdf, makeBlankPdf(12), "latin1");
  const fav = (name: string, page: number) =>
    ["      [", "        Name = " + name, "        PageNo = " + page, "      ]"].join("\n");
  const dir = writeAppdata(
    "floating-favorites",
    [
      "UiLanguage = en",
      "CheckForUpdates = false",
      "RestoreSession = false",
      "FavoritesOrder = manual",
      "SmoothScroll = false",
      "ScrollbarInSinglePage = true",
      "FileStates [",
      "  [",
      "    FilePath = " + pdf,
      "    Favorites [",
      fav("Proof", 1),
      fav("Appendix", 1),
      fav("Fixed", 8),
      "    ]",
      "  ]",
      "]",
    ].join("\n"),
  );
  let beforeExit: string;
  const { proc, client, frame } = await launchControlled(
    ["-appdata", dir, "-view", "continuous", "-zoom", "200", "-window-pos", "900x610@30x30", pdf],
    { saveSettings: true },
  );
  try {
    await client.waitForRenderIdle();
    const driver = USE_NG ? ngDriver(client) : origDriver(client, frame, proc.pid!, dir);
    const edit = async (row: number, action: string) => {
      await driver.open("CmdEditFavorites", "Edit Favorites");
      await driver.selectRow(row);
      await driver.click(action);
      await driver.click("Close");
    };
    const page = async () => {
      const state = await favNav(client, "page");
      const m = /page=(\d+) y=(-?\d+)/.exec(state);
      assert.ok(m, state);
      return { page: Number(m[1]), y: Number(m[2]) };
    };
    const list = () => favNav(client, "list");
    const scroll = async (n = 1) => {
      for (let i = 0; i < n; i++) await client.request(C.TestInvokeCommand, ["CmdScrollDownPage"]);
      await client.waitForRenderIdle();
      return page();
    };
    await edit(1, "Floating");
    await edit(2, "Floating");
    const initial = await list();
    assert.match(initial, /Proof@1,Appendix@1,Fixed@8/);
    const first = await scroll(5);
    assert.ok(first.page > 1, JSON.stringify(first));
    assert.equal(await list(), initial, "designating a favorite must not activate it");
    await edit(3, "Update Position");
    assert.ok((await list()).includes("Fixed@" + first.page), await list());
    await favNav(client, "goto", 7);
    await favNav(client, "goto-fav", first.page);
    assert.deepEqual(await page(), first, "fixed position");
    await scroll(4);
    assert.ok((await list()).includes("Fixed@" + first.page));
    sendMessage(frame, WM_COMMAND, cmdId("CmdToggleMenuBar"), 0);
    const [proof, appendix, fixedId] = await favoritesMenuIds(frame, ["Proof", "Appendix", "Fixed"], client);
    assert.ok(proof && appendix && proof !== appendix, JSON.stringify({ proof, appendix }));
    const jump = async (id: number, want: number) => {
      sendMessage(frame, WM_COMMAND, id, 0);
      return pollUntil(page, (s) => s.page === want, { error: (s) => "expected " + want + " at " + JSON.stringify(s) });
    };
    await jump(proof, 1);
    const progress = await scroll(5);
    assert.ok(progress.page > 1 && progress.y > 0, JSON.stringify(progress));
    assert.ok((await list()).includes("Proof@" + progress.page + ",Appendix@1"), await list());
    await jump(appendix, 1);
    const appendixPos = await scroll(8);
    assert.ok((await list()).includes("Proof@" + progress.page + ",Appendix@" + appendixPos.page), await list());
    assert.deepEqual(await jump(proof, progress.page), progress, "restore exact scroll offset");
    const stopped = await list();
    await favNav(client, "goto", 7);
    await scroll(4);
    assert.equal(await list(), stopped, "jump deactivates tracking");
    await edit(2, "Update Position");
    const moved = await scroll(4);
    assert.ok((await list()).includes("Proof@" + progress.page + ",Appendix@" + moved.page), await list());
    assert.deepEqual(await jump(fixedId, first.page), first);
    const fixed = await list();
    await scroll(5);
    assert.equal(await list(), fixed, "ordinary favorite stops tracking");

    // With a whole page visible, both the wheel and scrollbar turn pages.
    await client.request(C.TestInvokeCommand, ["CmdZoomFitPageAndSinglePage"]);
    await jump(proof, progress.page);
    await client.waitForRenderIdle();
    if (USE_NG) {
      const box = await canvasBox(client, 0);
      await ngInput(client, ["wheel", box.x + (box.w >> 1), box.y + (box.h >> 1), -120, 0]);
    } else {
      const canvas = findCanvas(frame);
      const pt = clientToScreen(canvas, 100, 100);
      sendMessage(canvas, WM_MOUSEWHEEL, -120 << 16, packCoords(pt.x, pt.y));
    }
    await client.waitForRenderIdle();
    assert.equal((await page()).page, progress.page + 1, "wheel turned one page");
    assert.ok((await list()).includes("Proof@" + (progress.page + 1)), await list());
    const turned = await scroll();
    assert.equal(turned.page, progress.page + 2, "scroll turned one page");
    assert.ok((await list()).includes("Proof@" + turned.page), await list());
    const beforeNext = await list();
    await client.request(C.TestInvokeCommand, ["CmdGoToNextPage"]);
    await scroll();
    assert.equal(await list(), beforeNext, "Next Page stops tracking");

    await jump(appendix, moved.page);
    await scroll();
    beforeExit = await list();
    assert.ok(beforeExit.includes("Appendix@" + (moved.page + 1)), beforeExit);
    await client.request(C.TestInvokeCommand, ["WM_CLOSE"]);
    assert.ok(await waitForExit(proc), "viewer did not exit");
    const saved = readFileSync(join(dir, "SumatraPDF-settings.txt"), "utf8");
    assert.equal(saved.match(/Floating = true/g)?.length, 2);
    assert.doesNotMatch(saved, /RuntimeId/);
  } finally {
    client.close();
    await killAndWait(proc);
  }

  const reopened = await launchControlled(["-appdata", dir, "-view", "single page", "-zoom", "fit page", pdf]);
  try {
    await reopened.client.waitForRenderIdle();
    assert.equal(await favNav(reopened.client, "list"), beforeExit, "positions survive restart");
    await reopened.client.request(C.TestInvokeCommand, ["CmdScrollUpPage"]);
    await reopened.client.waitForRenderIdle();
    assert.equal(await favNav(reopened.client, "list"), beforeExit, "tracking does not resume on restart");
  } finally {
    reopened.client.close();
    await killAndWait(reopened.proc);
  }
}
if (import.meta.main) await runStandalone(testit);
