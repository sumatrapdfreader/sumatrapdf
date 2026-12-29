import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { drawStroke, invoke, verticalStroke } from "./ink-eraser.ts";
import { cmdId, makeBlankPdf, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { findCanvas, killAndWait, launchControlled } from "./win-automation.ts";
import { getClientRect, packCoords, sendMessage, sleep, WM_COMMAND } from "./winapi.ts";

export async function testit(): Promise<void> {
  const dir = writeAppdata("ink-grouping", "RestoreSession = false\n");
  const pdf = join(dir, "ink.pdf");
  writeFileSync(pdf, makeBlankPdf(2), "latin1");
  const args = ["-appdata", dir, "-view", "single page", "-zoom", "fit page", pdf];
  for (const reopen of [false, true]) {
    const { proc, client, frame } = await launchControlled(args);
    try {
      await client.waitForRenderIdle();
      await client.setNotificationsEnabled(false);
      const state = async (action = "") => {
        const [code, raw] = await client.request(ControlCommand.TestMarkupAnnots, [action, 0, 0]);
        assert.equal(code, 0, String(raw));
        return String(raw);
      };
      const expect = (counts: string) =>
        pollUntil(
          () => state(),
          (s) => [...s.matchAll(/ink strokes=(\d+)/g)].map((m) => m[1]).join(",") === counts,
          { error: (s) => `expected ink stroke counts ${counts}\n${s}` },
        );
      const cmd = async (name: string) => {
        await invoke(client, name);
        await client.waitForRenderIdle();
      };
      await cmd("CmdToggleEditPDF");
      const canvas = findCanvas(frame);
      const r = getClientRect(canvas);
      const x = Math.floor(r.right / 2),
        y = Math.floor(r.bottom / 2);
      const stroke = (offset: number) => drawStroke(client, canvas, verticalStroke(x + offset, y));
      if (reopen) {
        await expect("2,1");
        const set = async (name: string, value: string) => {
          const [code] = await client.request(ControlCommand.TestSetSetting, ["Annotations." + name, value]);
          assert.equal(code, 0, name);
        };
        await set("InkGroupDelay", "5000");
        await cmd("CmdCreateAnnotInk");
        await stroke(-80);
        await set("InkBorderWidth", "3");
        await stroke(-60);
        await set("InkColor", "#ff0000");
        await stroke(-40);
        await stroke(-20);
        await expect("2,1,1,1,2");
        await cmd("CmdGoToNextPage");
        assert.equal((await client.chapterInfo()).page, 2);
        await cmd("CmdGoToPrevPage");
        await stroke(20);
        await expect("2,1,1,1,2,1");
        continue;
      }
      await cmd("CmdCreateAnnotInk");
      await stroke(-50);
      await expect("1");
      await stroke(50);
      await expect("2");
      await cmd("CmdUndo");
      await expect("1");
      await cmd("CmdRedo");
      const rect = (s: string) => /inkRect=([^\n]+)/.exec(s)![1]!.split(",").map(Number);
      const before = rect(await expect("2"));
      // Redo keeps Ink active, but the next stroke starts a new group.
      await stroke(0);
      await expect("2,1");
      await cmd("CmdUndo");
      await expect("2");
      await state("cancel-ink");
      // Drag one stroke. Both strokes must move together without resizing.
      const hit = { x: x - 50, y: y + 16 };
      await drawStroke(client, canvas, [hit, hit]);
      await drawStroke(client, canvas, [hit, { x: hit.x + 20, y: hit.y + 25 }]);
      const after = rect(await expect("2"));
      assert(after[0]! > before[0]! && after[1]! > before[1]!, `move: ${before} -> ${after}`);
      assert(Math.abs(after[2]! - before[2]!) < 1 && Math.abs(after[3]! - before[3]!) < 1);
      await cmd("CmdUndo");
      await cmd("CmdInkEraser");
      await stroke(-50);
      await expect("1");
      await cmd("CmdUndo");
      await expect("2");
      await state("cancel-ink");
      sendMessage(frame, WM_COMMAND, cmdId("CmdDeleteAnnotation"), packCoords(x + 50, y));
      await expect("");
      await cmd("CmdUndo");
      await expect("2");
      await cmd("CmdCreateAnnotInk");
      await stroke(0);
      await expect("2,1");
      await sleep(1100);
      await stroke(90);
      await expect("2,1,1");
      await cmd("CmdUndo");
      await expect("2,1");
      await cmd("CmdSaveAnnotations");
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
}

if (import.meta.main) await runStandalone(testit);
