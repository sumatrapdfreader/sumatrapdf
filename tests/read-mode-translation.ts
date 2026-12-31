import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand as C } from "./control.ts";
import { pdfOf } from "./cli-markdown-cases.ts";
import { pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

export async function testit(): Promise<void> {
  const prompts: string[] = [];
  let release: () => void = () => {};
  let delayed = new Promise<void>((resolve) => {
    release = resolve;
  });
  const server = Bun.serve({
    hostname: "127.0.0.1",
    port: 0,
    async fetch(req) {
      const body = (await req.json()) as { messages: { content: string }[] };
      const prompt = body.messages.at(-1)!.content;
      prompts.push(prompt);
      if (prompt.includes("Fail me")) return Response.json({ error: { message: "Unavailable" } }, { status: 401 });
      if (prompt.includes("Delayed")) await delayed;
      const content = prompt.includes("Sunlight") ? "Soleil" : prompt.includes("Brook") ? "Ruisseau" : "Lune";
      return new Response(
        "data: " + JSON.stringify({ choices: [{ index: 0, delta: { content } }] }) + "\n\ndata: [DONE]\n\n",
        { headers: { "content-type": "text/event-stream" } },
      );
    },
  });
  const dir = writeAppdata(
    "read-mode-translation",
    `UiLanguage = en
CheckForUpdates = false
TranslateEngine = Custom AI
TranslateToLang = French
CustomAI [
 BaseURL = http://127.0.0.1:${server.port}/v1
 ApiKeyEnv = SUMATRA_CUSTOM_AI_TEST_KEY
 Model = fixture-model
]
`,
  );
  const file = join(dir, "original.pdf");
  const para = (text: string, y = 700) => `BT /F1 14 Tf 50 ${y} Td (${text}) Tj ET\n`;
  writeFileSync(
    file,
    pdfOf([
      para("Sunlight. Bright day at 3.25 degrees.") + para("Brook", 580),
      para("Moon"),
      para("Fail me"),
      para("Delayed") + para("Never send", 580),
    ]),
    "latin1",
  );
  try {
    const { proc, client } = await launchControlled(["-appdata", dir, file], {
      env: { ...process.env, SUMATRA_CUSTOM_AI_TEST_KEY: "local-test-only" },
    });
    try {
      const invoke = (cmd: string) => client.request(C.TestInvokeCommand, [cmd]);
      const served = async () => String((await client.request(C.TestMarkdownServed, []))[1]);
      const wait = (pattern: RegExp) =>
        pollUntil(served, (s) => pattern.test(s), {
          timeoutMs: 8000,
          error: (s) => pattern + " " + s.slice(-500) + " prompts " + JSON.stringify(prompts),
        });
      const visibility = async (cmd: string) =>
        String((await client.request(C.TestCommandVisibility, [cmd, "menu"]))[1]);
      const both = "CmdReadModeBilingual",
        translated = "CmdReadModeTranslated",
        original = "CmdReadModeOriginal";
      await client.waitForRenderIdle();
      assert.doesNotMatch(await visibility(both), /vis=show/);
      await invoke("CmdToggleReadMode");
      await wait(/Sunlight/);
      for (const cmd of [both, translated, original]) assert.match(await visibility(cmd), /vis=show/, cmd);
      const lines = "CmdReadModeSentenceLines";
      assert.match(await visibility(lines), /vis=show/);
      await invoke(lines);
      const split = await wait(USE_NG ? /Sunlight.*  \nBright day/ : /Sunlight\.<br ?\/>\s*Bright day/);
      assert.match(split, /3\\?\.25 degrees/);
      await invoke(lines);
      await wait(/Sunlight\. Bright day/);
      assert.equal(prompts.length, 0);
      await invoke(both);
      await wait(/Sunlight[\s\S]*Soleil[\s\S]*Brook[\s\S]*Ruisseau/);
      assert.equal(prompts.length, 2);
      assert.match(prompts[0]!, /French.*Sunlight/);
      assert.doesNotMatch(prompts[0]!, /Brook|source-|Moon/);
      await invoke(translated);
      await pollUntil(served, (s) => s.includes("Ruisseau") && !s.includes("Sunlight"));
      await invoke("CmdGoToNextPage");
      assert.doesNotMatch(await wait(/Lune/), /Moon/);
      await invoke(original);
      assert.doesNotMatch(await wait(/Moon/), /Lune/);
      await invoke("CmdGoToFirstPage");
      await wait(/Sunlight/);
      await invoke(both);
      await wait(/Soleil/);
      assert.equal(prompts.length, 3, "cached translations");
      await invoke("CmdGoToNextPage");
      await wait(/Lune/);
      await invoke("CmdGoToNextPage");
      await pollUntil(
        () => prompts.length,
        (n) => n === 4,
      );
      await pollUntil(served, (s) => s.includes("Fail me") && !s.includes("Translating this page"));
      await invoke("CmdGoToNextPage");
      await wait(/Delayed/);
      assert.equal(prompts.length, 4, "failure should stop translation");
      await invoke(both);
      await pollUntil(
        () => prompts.length,
        (n) => n === 5,
      );
      await invoke(original);
      release();
      await Bun.sleep(350);
      assert.doesNotMatch(await served(), /Lune|Translating this page/);
      assert.equal(prompts.length, 5, "stale reply scheduled another paragraph");

      delayed = new Promise<void>((resolve) => {
        release = resolve;
      });
      await invoke(both);
      await pollUntil(
        () => prompts.length,
        (n) => n === 6,
      );
      await invoke("CmdPrevTab");
      await wait(/no-markdown/);
      release();
      await Bun.sleep(350);
      assert.equal(prompts.length, 6, "hidden reader should pause");
      await invoke("CmdNextTab");
      await wait(/Delayed[\s\S]*Lune[\s\S]*Never send[\s\S]*Lune/);
      assert.equal(prompts.length, 7, "returning should resume, reusing the completed passage");
    } finally {
      client.close();
      await killAndWait(proc);
    }
  } finally {
    release();
    server.stop(true);
  }
}
if (import.meta.main) await runStandalone(testit);
