// #6797: a SAPI end event from a stopped stream must not advance the
// highlight to the prefetched chunk when restarting at the cursor.
// Run: bun tests/issue-6797.ts [--no-build] [-ng]

import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { ControlCommand } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { cmdId, makeLinesPdf, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { findCanvas, killAndWait, launchControlled } from "./win-automation.ts";
import { clientToScreen, hasAudioOutput, packCoords, sendMessage, sleep, WM_COMMAND, WM_MOUSEMOVE } from "./winapi.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  // One line per page. The first page takes several seconds to read, and
  // the next 1024-byte chunk starts many pages away.
  const pdf = tmpPath("issue-6797.pdf");
  writeFileSync(pdf, makeLinesPdf(Array(48).fill("The little brown dog went for a long walk in the park.")));
  const dir = writeAppdata("issue-6797", "ReadAloudSpeed = 1\nRestoreSession = false");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-zoom", "fitpage", pdf], {
    env: { SUMATRA_TTS_FORCE_SAPI: "1" },
  });
  try {
    await client.waitForRenderIdle();
    const state = async () => String((await client.request(ControlCommand.TestReadAloudPlaybackBar, []))[1]);
    if ((await state()).includes("voices=0")) {
      console.log("SKIP issue-6797: no SAPI voices");
      return;
    }
    const canPlay = hasAudioOutput();
    const canvas = findCanvas(frame);
    for (const word of ["little", "dog", "brown"]) {
      const [, pos] = await client.request(ControlCommand.TestTouchSel, ["word", word]);
      const m = /^OK (-?\d+) (-?\d+)/.exec(String(pos));
      assert(m, String(pos));
      const origin = clientToScreen(canvas, 0, 0);
      const point = packCoords(+m[1]! - origin.x, +m[2]! - origin.y);
      // ng reads the last mouse position. Windows also accepts a point
      // with the command, as sent by the command palette.
      if (USE_NG) sendMessage(canvas, WM_MOUSEMOVE, 0, point);
      sendMessage(frame, WM_COMMAND, cmdId("CmdReadAloudFromCursorPosition"), point);
      // Let the speech notifications from both the purge and restart run.
      await sleep(500);
      const s = await state();
      if (!canPlay) {
        // SAPI can't open a stream. The failed start must leave the UI idle.
        assert.match(s, /speaking=0/, s);
        assert.match(s, /NOTREADY no-bar/, s);
        continue;
      }
      assert.match(s, /speaking=1/, s);
      assert.match(s, /progress page=1 /, `Restart at '${word}' jumped ahead: ${s}`);
    }
    if (!canPlay) {
      console.log("SKIP issue-6797: no audio output for SAPI restart. Verified failed-start cleanup.");
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) await runStandalone(testit);
