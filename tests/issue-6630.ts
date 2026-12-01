// A custom markup shortcut falls through when there is no text to mark up.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { LINE1, makeTextPdf, waitForState } from "./issue-4684.ts";
import { cmdId, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { postChar, postMessage, VK_END, WM_KEYDOWN, WM_KEYUP } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

export async function testit(): Promise<void> {
  const appdata = writeAppdata(
    "issue-6630",
    `RestoreSession = false
CheckForUpdates = false
Shortcuts [
    [
        Cmd = CmdCreateAnnotStrikeOut
        Key = +
    ]
    [
        Cmd = CmdCreateAnnotUnderline
        Key = End
    ]
    [
        Cmd = CmdCreateAnnotHighlight
        Key = *
    ]
]
`,
  );
  const pdf = join(appdata, "text.pdf");
  writeFileSync(pdf, makeTextPdf());
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, "-zoom", "100", pdf]);
  try {
    const zoom = async (): Promise<number> => {
      const state = await client.waitForRenderIdle();
      const m = /zoomV=([\d.]+)/.exec(state);
      if (!m) throw new Error(`Could not read zoom from ${state}`);
      return Number(m[1]);
    };
    const initialZoom = await zoom();
    await postChar(frame, "+");
    const zoomed = await pollUntil(zoom, (z) => z > initialZoom, {
      error: (z) => `+ with no selection did not zoom in (${initialZoom} to ${z})`,
    });

    postMessage(frame, WM_KEYDOWN, VK_END, 0);
    postMessage(frame, WM_KEYUP, VK_END, 0);
    await pollUntil(
      async () => String((await client.request(ControlCommand.TestCurrentTab, []))[1]),
      (tab) => / page=2\b/.test(tab),
      { error: (tab) => `End with no selection did not go to the last page\n${tab}` },
    );
    sendCommandSync(frame, cmdId("CmdGoToFirstPage"));

    sendCommandSync(frame, cmdId("CmdSelectTextViaKeyboard"));
    await waitForState(client, (s) => s.active);
    await postChar(frame, "v");
    await waitForState(client, (s) => s.visual);
    sendCommandSync(frame, cmdId("CmdCaretWordRight"));
    await waitForState(client, (s) => s.selRects > 0);
    await postChar(frame, "+");
    const annotations = async () => String((await client.request(ControlCommand.TestMarkupAnnots, []))[1]);
    await pollUntil(annotations, (raw) => /type=StrikeOut /.test(raw), {
      error: (raw) => `+ with selected text did not make a strikeout\n${raw}`,
    });
    if ((await zoom()) !== zoomed) throw new Error("+ with selected text also zoomed in");

    const [code, rect] = await client.request(ControlCommand.TestDrawRectSelection, [LINE1]);
    if (code !== 0) throw new Error(`Could not select the test rectangle\n${rect}`);
    await postChar(frame, "+");
    await pollUntil(zoom, (z) => z > zoomed, { error: "+ with a rectangle did not zoom in" });
    await postChar(frame, "*");
    await pollUntil(annotations, (raw) => /type=Highlight /.test(raw), {
      error: (raw) => `* with a rectangle did not make a highlight\n${raw}`,
    });
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
