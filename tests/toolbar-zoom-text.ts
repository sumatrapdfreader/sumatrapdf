// The toolbar shows the current zoom between Zoom Out and Zoom In ("125%"), a
// click on it opens Custom Zoom. It follows zoom changes and, in a fit mode,
// the canvas size; it is as wide as the widest zoom, so Zoom In doesn't move.

import { rmSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makePdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, writeAppdata } from "./util.ts";

const kCmdZoomCustom = 293;

type ZoomState = { text: string; tip: string; shown: boolean; zoomInX: number; raw: string };

async function request(client: ControlClient, cmd: ControlCommand, args: (string | number)[] = []): Promise<string> {
  const [code, output] = await client.request(cmd, args);
  if (code !== 0) {
    throw new Error(`toolbar-zoom-text: ${ControlCommand[cmd]} failed: ${String(output ?? "")}`);
  }
  return String(output ?? "");
}

async function invoke(client: ControlClient, name: string): Promise<void> {
  await request(client, ControlCommand.TestInvokeCommand, [name]);
}

async function zoomState(client: ControlClient): Promise<ZoomState> {
  const raw = await request(client, ControlCommand.TestToolbarButtons);
  const text = /^zoomText=(.*)$/m.exec(raw)?.[1]?.trim() ?? "";
  const tip = /^zoomTip=(.*)$/m.exec(raw)?.[1]?.trim() ?? "";
  const lines = raw.split(/\r?\n/).filter((l) => l.startsWith("idx="));
  const at = lines.findIndex((l) => l.includes(` cmd=${kCmdZoomCustom} `));
  const shown = at >= 0 && / hidden=0 rect=(\d+),\d+,(\d+),/.test(lines[at]!) && !/rect=0,0,0,0/.test(lines[at]!);
  const next = at >= 0 ? lines[at + 1] : undefined;
  const zoomInX = next ? +(/rect=(-?\d+),/.exec(next)?.[1] ?? -1) : -1;
  return { text, tip, shown, zoomInX, raw };
}

async function waitZoom(client: ControlClient, pred: (s: ZoomState) => boolean, what: string): Promise<ZoomState> {
  return pollUntil(() => zoomState(client), pred, {
    timeoutMs: 8_000 * SLOW_BUILD_FACTOR,
    error: (s) => `toolbar-zoom-text: ${what}\n${s.raw}`,
  });
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("toolbar-zoom-text.pdf");
  rmSync(pdf, { force: true });
  // a bookmark, so there is a sidebar to show
  writeFileSync(pdf, makePdf(3, 600, 2, 0), "latin1");
  const appdata = writeAppdata("toolbar-zoom-text", "UiLanguage = en\nRestoreSession = false\n");

  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      const at100 = await waitZoom(client, (s) => s.text === "100%" && s.shown, "not showing 100%");

      await invoke(client, "CmdZoomIn");
      const zoomedIn = await waitZoom(
        client,
        (s) => /^\d+%$/.test(s.text) && +s.text.slice(0, -1) > 100,
        "Zoom In did not raise the zoom shown",
      );
      if (zoomedIn.zoomInX !== at100.zoomInX) {
        throw new Error(`toolbar-zoom-text: Zoom In moved from x=${at100.zoomInX} to ${zoomedIn.zoomInX}`);
      }

      // fit width: the zoom follows the canvas, which the sidebar narrows
      await invoke(client, "CmdZoomFitWidth");
      const fit = await waitZoom(
        client,
        (s) => /^\d+%$/.test(s.text) && s.text !== zoomedIn.text,
        "no new zoom shown for fit width",
      );
      await invoke(client, "CmdToggleBookmarks");
      await waitZoom(
        client,
        (s) => /^\d+%$/.test(s.text) && s.text !== fit.text,
        `toggling the sidebar did not change the fit-width zoom from ${fit.text}`,
      );
      await invoke(client, "CmdToggleBookmarks");
      await waitZoom(client, (s) => s.text === fit.text, `toggling the sidebar back did not show ${fit.text} again`);
    },
    ["-appdata", appdata, "-view", "continuous", "-zoom", "100", pdf],
  );

  // the tooltip of the zoom is translated
  const german = writeAppdata("toolbar-zoom-text-de", "UiLanguage = de\nRestoreSession = false\n");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await waitZoom(client, (s) => s.tip.startsWith("Benutzerdefinierter Zoom"), "the tooltip is not in German");
    },
    ["-appdata", german, "-view", "continuous", "-zoom", "100", pdf],
  );

  console.log("toolbar-zoom-text: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
