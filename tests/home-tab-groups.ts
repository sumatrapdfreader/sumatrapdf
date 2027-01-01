// #6833: manage saved groups without opening them, then open a custom cover.
import assert from "node:assert/strict";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand as C, waitForHome } from "./control.ts";
import { favNav, ngDriver, origDriver } from "./edit-favorites.ts";
import { badge } from "./home-pin.ts";
import { IS_WIN } from "./host.ts";
import { makeBlankPdf, makePng, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { clickAt, findCanvas, killAndWait, launchControlled, waitForExit } from "./win-automation.ts";
import { captureWindowPixels, captureWindowToPng } from "./winapi.ts";

function coverCenter(canvas: number) {
  const shot = captureWindowPixels(canvas);
  if (!shot) return null;
  let sx = 0,
    sy = 0,
    n = 0;
  for (let i = 0; i < shot.data.length; i += 4) {
    if (shot.data[i]! > 220 && shot.data[i + 1]! < 30 && shot.data[i + 2]! > 220) {
      sx += (i / 4) % shot.w;
      sy += Math.floor(i / 4 / shot.w);
      n++;
    }
  }
  return n > 100 ? { x: Math.round(sx / n), y: Math.round(sy / n) } : null;
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const paths = ["proof.pdf", "notes.pdf"].map((p) => tmpPath(p));
  const cover = tmpPath("math.png");
  writeFileSync(cover, makePng(600, 800, [255, 0, 255]));
  for (const path of paths) writeFileSync(path, makeBlankPdf(12), "latin1");
  const tabs = paths.map((path) => "      [\n        Path = " + path + "\n      ]").join("\n");
  const files = paths
    .map((path, i) =>
      [
        "  [",
        "    FilePath = " + path,
        "    OpenCount = 1",
        "    UseDefaultState = false",
        "    PageNo = " + (3 + 4 * i),
        "    Zoom = 200",
        "    ScrollPos = -1 " + (120 + 20 * i),
        "  ]",
      ].join("\n"),
    )
    .join("\n");
  const dir = writeAppdata(
    "home-tab-groups",
    [
      "UiLanguage = en",
      "RestoreSession = false",
      "CheckForUpdates = false",
      "ShowStartPage = true",
      "RememberOpenedFiles = true",
      "RememberStatePerDocument = true",
      "HomePageViewMode = list",
      "TabGroups [",
      "  [",
      "    Name = Math",
      "    TabFiles [",
      tabs,
      "    ]",
      "  ]",
      "  [",
      "    Name = Physics",
      "    IsPinned = true",
      "    CoverImage = " + tmpPath("missing.png"),
      "    TabFiles [",
      tabs,
      "    ]",
      "  ]",
      "]",
      "FileStates [",
      files,
      "]",
    ].join("\n"),
  );
  const args = ["-appdata", dir, "-window-pos", "900x700@40x40"];
  const { client, proc, frame } = await launchControlled(args, { saveSettings: true });
  try {
    const home = await waitForHome(client, (h) => h.entries === 3 && h.listView, "initial group");
    const canvas = findCanvas(frame);
    const pin = await pollUntil(() => badge(canvas, home.thumbsArea), Boolean, { error: "missing group pin" });
    assert.ok(pin);
    await clickAt(canvas, pin.x, pin.y);
    await waitForHome(client, (h) => h.entries === 2, "unpin without opening or deleting");
    const driver = USE_NG ? ngDriver(client, "tabgrouprestore") : origDriver(client, frame, proc.pid!, dir);
    await driver.open("CmdTabGroupRestore", "Restore Tab Group");
    await driver.selectRow(1);
    await driver.click("Pin to Home");
    await driver.selectRow(0);
    await driver.click("Pin to Home");
    await driver.setName("Library");
    await driver.click("Rename");
    await client.request(C.TestOpenFileNames, [cover]);
    await driver.click("Choose Cover...");
    await driver.click("Reset Cover");
    await client.request(C.TestOpenFileNames, [cover]);
    await driver.click("Choose Cover...");
    await driver.click("Move Down");
    await driver.click("Cancel");
    await waitForHome(client, (h) => h.entries === 4, "two groups");
    const rows = String((await client.request(C.TestHomeListRows))[1]);
    assert.match(rows, /row=0 group=Physics\s+row=1 group=.*Library/, rows);
    await client.homeSelection("thumbnails");
    await waitForHome(client, (h) => !h.listView && h.entries === 4, "covers");
    await client.request(C.TestInvokeCommand, ["WM_CLOSE"]);
    assert.ok(await waitForExit(proc));
  } finally {
    client.close();
    await killAndWait(proc);
  }
  const saved = readFileSync(join(dir, "SumatraPDF-settings.txt"), "utf8");
  assert.ok(saved.includes("CoverImage = " + cover));
  const reopened = await launchControlled(args);
  try {
    const c = reopened.client;
    await waitForHome(c, (h) => h.entries === 4, "reopened");
    await c.homeSelection("thumbnails");
    const canvas = findCanvas(reopened.frame);
    const pt = await pollUntil(() => coverCenter(canvas), Boolean, { error: "custom cover missing" });
    assert.ok(pt);
    captureWindowToPng(canvas, join(dir, "covers.png"));
    await clickAt(canvas, pt.x, pt.y);
    await c.waitForRenderIdle();
    const state = await c.selectTab();
    assert.ok(state.count >= 2, JSON.stringify(state));
    for (let i = 0; i < 2; i++) {
      await c.selectTab(state.count - 2 + i);
      await c.waitForRenderIdle();
      const pos = await favNav(c, "page");
      const match = /page=(\d+) y=(-?\d+)/.exec(pos);
      assert.ok(match, pos);
      assert.equal(Number(match[1]), 3 + 4 * i, pos);
      // The control channel truncates the restored fractional document coordinate.
      assert.ok(Math.abs(Number(match[2]) - (120 + 20 * i)) <= 1, pos);
    }

    // Pin a new group at save time too. An extra Home tab should see it.
    const save = USE_NG ? ngDriver(c, "tabgroupsave") : origDriver(c, reopened.frame, reopened.proc.pid!, dir);
    await save.open("CmdTabGroupSave", "Save Tab Group");
    await save.click("Pin to Home");
    await save.click("Save");
    await c.request(C.TestInvokeCommand, ["CmdNewTab"]);
    await waitForHome(c, (h) => h.entries === 5, "newly saved group");
  } finally {
    reopened.client.close();
    await killAndWait(reopened.proc);
  }
}
if (import.meta.main) await runStandalone(testit);
