// Alt+T (CmdTranslateSelectionTooltip) shows the translation of the selection
// in a tooltip next to it. Uses the Custom AI engine with a fake
// OpenAI-compatible server, so no external service is needed. Checks:
// - Alt+T runs the command, which does nothing without a selection
// - the tip shows the translation, and the prompt asks for TranslateToLang
// - Ctrl+C copies the translation and keeps the tip; Esc and a click close it
// - a failed translation shows the error in the tip
// - with Google as the engine it opens the Translate dialog instead
// Run: bun tests/translate-tooltip.ts [-ng] [--no-build]

import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { cmdId, ROOT, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, pressKey } from "./win-automation.ts";
import { getClipboardText, postMessage, setClipboardText, sleep, VK_ESCAPE, WM_LBUTTONDOWN } from "./winapi.ts";

const kTranslation = "你好 world";
const WM_LBUTTONUP = 0x0202;

type TipState = { tip: boolean; dialog: boolean; text: string };

async function tipState(client: ControlClient): Promise<TipState> {
  const res = await client.request(ControlCommand.TestTranslateTip, ["state"]);
  const out = String(res[1] ?? "");
  const m = /^tip=(\d) dialog=(\d) text=([\s\S]*)$/.exec(out.trim());
  if (res[0] !== 0 || !m) throw new Error(`translate-tooltip: bad state '${out}'`);
  return { tip: m[1] === "1", dialog: m[2] === "1", text: m[3] };
}

async function waitState(client: ControlClient, what: string, cond: (s: TipState) => boolean, ms = 10000) {
  const deadline = Date.now() + ms;
  let last: TipState = { tip: false, dialog: false, text: "" };
  while (Date.now() < deadline) {
    last = await tipState(client);
    if (cond(last)) return last;
    await sleep(100);
  }
  throw new Error(`translate-tooltip: ${what}; last state ${JSON.stringify(last)}`);
}

const invoke = (client: ControlClient, name: string) => client.request(ControlCommand.TestInvokeCommand, [name]);

async function runApp(
  name: string,
  settings: string,
  env: Record<string, string>,
  body: (client: ControlClient, frame: number) => Promise<void>,
) {
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const appdata = writeAppdata(name, settings);
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, pdf], { env });
  try {
    await client.waitForRenderIdle(30000);
    await body(client, frame);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const secret = "local-test-key-not-for-a-real-provider";
  // the server runs in a worker: see tests/custom-ai-server.ts
  const worker = new Worker(new URL("./custom-ai-server.ts", import.meta.url).href);
  const message = () =>
    new Promise<{ port?: number; lastPrompt?: string }>((resolve) => (worker.onmessage = (e) => resolve(e.data)));
  const started = message();
  worker.postMessage({ secret });
  const port = (await started).port!;
  const env = { ...(process.env as Record<string, string>), SUMATRA_CUSTOM_AI_TEST_KEY: secret };
  const customAI = `CustomAI [\n BaseURL = http://127.0.0.1:${port}/v1\n ApiKeyEnv = SUMATRA_CUSTOM_AI_TEST_KEY\n Model = fixture-model\n]\n`;
  const settings = `TranslateToLang = Korean\nTranslateEngine = Custom AI\n${customAI}`;

  try {
    await runApp("translate-tooltip", settings, env, async (client, frame) => {
      const accel = await client.request(ControlCommand.TestTranslateTip, ["accel"]);
      const want = `cmd=${cmdId("CmdTranslateSelectionTooltip")}`;
      if (String(accel[1]) !== want) throw new Error(`translate-tooltip: Alt+T runs ${accel[1]}, want ${want}`);

      await invoke(client, "CmdTranslateSelectionTooltip");
      await sleep(500);
      const none = await tipState(client);
      if (none.tip || none.dialog)
        throw new Error(`translate-tooltip: a tip without a selection: ${JSON.stringify(none)}`);

      await client.seedTextSelection(1);
      await invoke(client, "CmdTranslateSelectionTooltip");
      const shown = await waitState(client, "the tip didn't show the translation", (s) => s.text === kTranslation);
      if (shown.dialog) throw new Error("translate-tooltip: the tip also opened the dialog");
      const sent = message();
      worker.postMessage("lastPrompt");
      if (!((await sent).lastPrompt ?? "").includes("Korean")) {
        throw new Error("translate-tooltip: the prompt lacks the target language");
      }

      // Ctrl+C copies the translation, not the selection, and keeps the tip
      setClipboardText("before");
      await invoke(client, "CmdCopySelection");
      let clip = "";
      for (let i = 0; i < 30 && clip !== kTranslation; i++) {
        await sleep(100);
        clip = await getClipboardText();
      }
      if (clip !== kTranslation) throw new Error(`translate-tooltip: Ctrl+C copied '${clip}'`);
      if (!(await tipState(client)).tip) throw new Error("translate-tooltip: Ctrl+C closed the tip");

      await pressKey(frame, VK_ESCAPE);
      await waitState(client, "Esc didn't close the tip", (s) => !s.tip, 3000);

      await invoke(client, "CmdTranslateSelectionTooltip");
      await waitState(client, "the tip didn't show again", (s) => s.text === kTranslation);
      postMessage(frame, WM_LBUTTONDOWN, 0, 0);
      postMessage(frame, WM_LBUTTONUP, 0, 0);
      await waitState(client, "a click didn't close the tip", (s) => !s.tip, 3000);
    });

    // a failed translation shows the error: here Custom AI has no API key
    const noKeyEnv = { ...env, SUMATRA_CUSTOM_AI_TEST_KEY: "" };
    await runApp("translate-tooltip-no-key", settings, noKeyEnv, async (client) => {
      await client.seedTextSelection(1);
      await invoke(client, "CmdTranslateSelectionTooltip");
      await waitState(client, "the tip didn't show the error", (s) => s.text.includes("CustomAI.ApiKey"));
    });

    // Google translates in a browser: the dialog opens instead of a tip
    const google = `TranslateEngine = Google\n${customAI}`;
    await runApp("translate-tooltip-google", google, env, async (client) => {
      await client.seedTextSelection(1);
      await invoke(client, "CmdTranslateSelectionTooltip");
      const s = await waitState(client, "Google didn't open the dialog", (s) => s.dialog);
      if (s.tip) throw new Error("translate-tooltip: Google showed a tip");
    });
  } finally {
    worker.postMessage("stop");
    await message();
    worker.terminate();
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
