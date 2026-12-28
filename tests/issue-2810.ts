// Two independent views of one PDF, including session restore, then a pair of tabs.
// Run: bun tests/issue-2810.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { ROOT, USE_NG, assemblePdf, cmdId, pollUntil, runStandalone, tmpPath } from "./util.ts";
import {
  canvasBox,
  clickAt,
  findCanvas,
  findChildByClass,
  killAndWait,
  launchControlled,
  sendCommand,
  waitForExit,
} from "./win-automation.ts";

import { sendMessage, packCoords, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_MOUSEMOVE } from "./winapi.ts";

export async function testit(): Promise<void> {
  const dir = tmpPath("split-view");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    `UiLanguage = en
CheckForUpdates = false
RememberOpenedFiles = true
RememberStatePerDocument = true
RestoreSession = true
LazyLoading = false
UseTabs = true
ReuseInstance = false
`,
  );
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const second = join(dir, "second.pdf");
  // Page 1 is a link to page 2. Following it should leave the source visible.
  writeFileSync(
    second,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] /MediaBox [0 0 612 792] >>",
      "<< /Type /Page /Parent 2 0 R /Annots [5 0 R] >>",
      "<< /Type /Page /Parent 2 0 R >>",
      "<< /Type /Annot /Subtype /Link /Rect [0 0 612 792] /Dest [4 0 R /Fit] >>",
    ]),
    "latin1",
  );
  for (const restore of [false, true]) {
    const { proc, client, frame } = await launchControlled(["-appdata", dir, ...(restore ? [] : [pdf, second])], {
      saveSettings: true,
    });
    try {
      if (restore) await client.waitForSessionRestored();
      await client.waitForRenderIdle();
      async function invoke(cmd: string) {
        step = cmd;
        const [code, msg] = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
        assert.equal(code, 0, cmd + " " + msg);
        await client.waitForRenderIdle();
      }
      async function state() {
        const [code, data] = await client.request(ControlCommand.TestSplitView, []);
        assert.equal(code, 0, String(data));
        return String(data).trim();
      }
      // the step is in the error: it failed only in the full Mac suite
      let step = "start";
      async function check(prefix: string) {
        const text = await pollUntil(state, (s) => s === prefix || s.startsWith(prefix + " "), {
          error: (s) => step + ": expected " + prefix + ", got " + s,
        });
        return text.split(" ").map(Number);
      }
      if (!restore) {
        await invoke("CmdZoomFitPageAndSinglePage");
        await invoke("CmdToggleSplitView");
        const side = await check("1 1 0 0 1");
        assert.ok(side[5]! > 0 && Math.abs(side[5]! - side[7]!) <= 1 && side[6] === side[8], String(side));
        // Input in the second pane must not change the active page or focus.
        const hwnd = USE_NG ? frame : findChildByClass(frame, "SUMATRA_PDF_SPLIT");
        assert.ok(hwnd);
        // the layout is the last painted frame: until the split is painted the
        // canvas is the whole width, and input "in the second pane" missed the window
        const box = await pollUntil(
          () => canvasBox(client, findCanvas(frame)),
          (b) => !USE_NG || Math.abs(b.w - side[5]!) <= 1,
          { error: (b) => `canvas not split: ${JSON.stringify(b)}, pane ${side[5]}` },
        );
        const x = USE_NG ? box.x + box.w + 3 : 3;
        const y = USE_NG ? box.y + 100 : 100;
        async function input(type: "down" | "up" | "move" | "wheel", pos: number, delta = 0) {
          step = `${type} at ${pos},${y}${delta ? ` delta ${delta}` : ""}`;
          if (USE_NG) {
            const [code, msg] = await client.request(ControlCommand.TestInput, [
              type,
              pos,
              y,
              type === "wheel" ? delta : type === "move" ? 1 : 0,
              0,
            ]);
            assert.equal(code, 0, String(msg));
          } else {
            const msg = { down: WM_LBUTTONDOWN, up: WM_LBUTTONUP, move: WM_MOUSEMOVE, wheel: 0x020a }[type];
            const wp = type === "wheel" ? (delta << 16) >>> 0 : type === "up" ? 0 : 1;
            sendMessage(hwnd, msg, wp, packCoords(pos, y));
          }
        }
        step = "click in the active pane";
        await clickAt(findCanvas(frame), box.x + Math.floor(box.w / 2), box.y + Math.floor(box.h / 2));
        await check("1 2 0 0 1");
        await input("wheel", x + 80, 120);
        await check("1 1 0 0 1");
        await input("wheel", x + 80, -120);
        await check("1 2 0 0 1");
        await input("wheel", x + 80, 120);
        await check("1 1 0 0 1");
        await input("down", x);
        await input("move", x + 20);
        await input("move", x + 90);
        await input("up", x + 90);
        await pollUntil(state, (s) => Number(s.split(" ")[5]) > side[5]! + 30, {
          error: (s) => "divider did not move: " + s,
        });
        await invoke("CmdGoToNextPage");
        await invoke("CmdZoom100");
        await check("2 1 0 0 1");
        await input("down", x + 160);
        await input("up", x + 160);
        const switched = await check("1 2 0 1 1");
        assert.equal(switched[10], 100);
        assert.ok(switched[9]! < 0);
        await invoke("CmdToggleStackedSplit");
        const stacked = await check("1 2 1 1 1");
        assert.ok(stacked[5]! > side[5]! && stacked[6]! < side[6]!, String(stacked));
        sendCommand(frame, cmdId("CmdExit"));
        assert.ok(await waitForExit(proc, 8000));
      } else {
        const restored = await check("1 2 1 1 1");
        assert.equal(restored[10], 100);
        assert.ok(restored[6]! < restored[8]!, String(restored));
        await invoke("CmdSwitchSplitPane");
        await check("2 1 1 0 1");
        await invoke("CmdCloseSplitView");
        await check("closed");
        await invoke("CmdSplitWithNextTab");
        await check("2 1 0 0 0");
        await invoke("CmdSwitchSplitPane");
        await check("1 2 0 1 0");
        await invoke("CmdClose");
        await check("closed");
        await invoke("CmdToggleSplitView");
        await check("2 2 0 0 1");
        await invoke("CmdToggleSplitView");
        await check("closed");
      }
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
