// Selection translation with the Custom AI engine against a fake OpenAI-compatible server.
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, runStandalone, writeAppdata } from "./util.ts";

// backend number of Custom AI in SelectionTranslateResultTemp
const kCustomAIBackend = 4;

export async function testit(): Promise<void> {
  const secret = "local-test-key-not-for-a-real-provider";
  // the server runs in a worker: see tests/custom-ai-server.ts
  const worker = new Worker(new URL("./custom-ai-server.ts", import.meta.url).href);
  const message = () =>
    new Promise<{ port?: number; unexpected?: number; lastPrompt?: string }>(
      (resolve) => (worker.onmessage = (e) => resolve(e.data)),
    );
  const started = message();
  worker.postMessage({ secret });
  const port = (await started).port!;
  const baseUrl = `http://127.0.0.1:${port}/v1`;
  const env = { ...process.env, SUMATRA_CUSTOM_AI_TEST_KEY: secret };
  const translate = (client: any, text: string) =>
    client.request(ControlCommand.TestSelectionTranslate, [kCustomAIBackend, "Auto", "Korean", text]);

  try {
    const configured = writeAppdata(
      "custom-ai-translate",
      `CustomAI [\n BaseURL = ${baseUrl}\n ApiKeyEnv = SUMATRA_CUSTOM_AI_TEST_KEY\n Model = fixture-model\n]\n`,
    );
    await withControlledSumatra(
      EXE,
      async (client) => {
        const res = await translate(client, "hello world");
        if (res[0] !== 0 || !String(res[1]).includes("你好 world")) throw new Error(`translation: ${res}`);
        const sent = message();
        worker.postMessage("lastPrompt");
        const prompt = (await sent).lastPrompt ?? "";
        if (!prompt.includes("Korean") || !prompt.includes("hello world")) {
          throw new Error(`prompt lacks target language or text: ${prompt}`);
        }

        const err = await translate(client, "translate-unauthorized");
        if (err[0] === 0 || !String(err[1]).includes("HTTP 401")) throw new Error(`provider error: ${err}`);
        if (String(err[1]).includes(secret)) throw new Error("API key leaked into the error");
      },
      ["-appdata", configured],
      { env },
    );

    const noKey = writeAppdata(
      "custom-ai-translate-no-key",
      `CustomAI [\n BaseURL = ${baseUrl}\n ApiKeyEnv = SUMATRA_CUSTOM_AI_TEST_KEY\n Model = fixture-model\n]\n`,
    );
    await withControlledSumatra(
      EXE,
      async (client) => {
        const res = await translate(client, "hello");
        if (res[0] === 0 || !String(res[1]).includes("CustomAI.ApiKey")) throw new Error(`missing key: ${res}`);
      },
      ["-appdata", noKey],
      { env: { ...process.env, SUMATRA_CUSTOM_AI_TEST_KEY: "" } },
    );

    const noModel = writeAppdata(
      "custom-ai-translate-no-model",
      `CustomAI [\n BaseURL = ${baseUrl}\n ApiKeyEnv = SUMATRA_CUSTOM_AI_TEST_KEY\n]\n`,
    );
    await withControlledSumatra(
      EXE,
      async (client) => {
        const res = await translate(client, "hello");
        if (res[0] === 0 || !String(res[1]).includes("CustomAI.Model")) throw new Error(`missing model: ${res}`);
      },
      ["-appdata", noModel],
      { env },
    );
  } finally {
    worker.postMessage("stop");
    await message();
    worker.terminate();
  }
}

if (import.meta.main) await runStandalone(testit);
