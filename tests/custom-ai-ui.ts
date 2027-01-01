import { renameSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, assemblePdf, makeLinesPdf, USE_NG, cmdId, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { FRAME_CLASS, sendCommandSync } from "./win-automation.ts";
import {
  CB_SETCURSEL,
  CBN_SELCHANGE,
  ES_MULTILINE,
  GWL_STYLE,
  MK_LBUTTON,
  VK_RETURN,
  WM_COMMAND,
  WM_KEYDOWN,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
  enumChildWindows,
  getClassName,
  getParentWindow,
  getWindowLong,
  getWindowText,
  isWindowEnabled,
  isWindowVisible,
  sendMessage,
  sendText,
  waitForTopWindow,
} from "./winapi.ts";

// All pages share a content stream, with over 1 MiB of text after extraction.
function largeDocument() {
  const content = "BT /F1 7 Tf 10 770 Td 9 TL " + ("(" + "a".repeat(90) + ") Tj T* ").repeat(75) + "ET";
  const kids = Array.from({ length: 165 }, (_, i) => 5 + i + " 0 R").join(" ");
  const large = assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [" + kids + "] /Count 165 >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    "<< /Length " + content.length + " >>\nstream\n" + content + "\nendstream",
    ...Array(165).fill(
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> /Contents 4 0 R >>",
    ),
  ]);
  return large;
}

type ChatBody = { model: string; messages: { role: string; content: string }[] };

export async function testit(): Promise<void> {
  if (process.platform !== "win32" || USE_NG) return;
  const requests: ChatBody[] = [];
  let pending: ReadableStreamDefaultController<Uint8Array> | undefined;
  const server = Bun.serve({
    hostname: "127.0.0.1",
    port: 0,
    async fetch(request) {
      const body = (await request.json()) as ChatBody;
      requests.push(body);
      if (body.model !== "Fixture-Model") throw new Error("Model ID casing was changed");
      if (body.messages.at(-1)?.content === "stop me") {
        return new Response(
          new ReadableStream<Uint8Array>({
            start(controller) {
              pending = controller;
              controller.enqueue(new TextEncoder().encode(": waiting\n\n"));
            },
            cancel() {
              pending = undefined;
            },
          }),
          { headers: { "content-type": "text/event-stream" } },
        );
      }
      return new Response('data: {"choices":[{"index":0,"delta":{"content":"mock answer"}}]}\n\ndata: [DONE]\n\n', {
        headers: { "content-type": "text/event-stream" },
      });
    },
  });
  const appdata = writeAppdata(
    "custom-ai-ui",
    `ReloadModifiedDocuments = false\nCustomAI [\n BaseURL = http://127.0.0.1:${server.port}/v1\n Model = Fixture-Model\n ApiKeyEnv = SUMATRA_CUSTOM_AI_UI_TEST_KEY\n ApiKey = ui-test-key\n]\n`,
  );
  const pdf = join(appdata, "context.pdf");
  writeFileSync(pdf, makeLinesPdf(["PageOneText", "PageTwoText", "PageThreeText", " "]));
  try {
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        const frame = await waitForTopWindow(proc.pid!, FRAME_CLASS);
        await client.waitForRenderIdle();
        sendCommandSync(frame, cmdId("CmdAIChatWithCustomAPI"));
        let input = 0;
        await pollUntil(
          async () => {
            enumChildWindows(frame, (hwnd) => {
              if (
                isWindowVisible(hwnd) &&
                /edit/i.test(getClassName(hwnd)) &&
                getWindowLong(hwnd, GWL_STYLE) & ES_MULTILINE
              )
                input = hwnd;
              return true;
            });
            return input;
          },
          (hwnd) => hwnd !== 0,
          { timeoutMs: 10000, error: "Custom AI input did not appear" },
        );
        const send = async (message: string, count: number) => {
          sendText(input, message);
          sendMessage(input, WM_KEYDOWN, VK_RETURN, 0);
          await pollUntil(
            async () => requests.length,
            (n) => n === count,
          );
        };
        const idle = () =>
          pollUntil(
            async () => isWindowEnabled(input),
            (enabled) => enabled,
          );
        await send("first message", 1);
        await idle();
        await send("second message", 2);
        await idle();
        if (
          requests[0]!.messages.length !== 1 ||
          requests[1]!.messages.length !== 3 ||
          requests[1]!.messages[1]!.content !== "mock answer"
        ) {
          throw new Error("Custom AI did not preserve multi-turn history");
        }
        const panel = getParentWindow(input);
        let session = 0;
        enumChildWindows(panel, (hwnd) => {
          if (!session && isWindowVisible(hwnd) && getClassName(hwnd) === "ComboBox") session = hwnd;
          return true;
        });
        if (!session) throw new Error("Missing Custom AI session/Stop controls");
        // The session list is populated asynchronously.
        await pollUntil(
          async () => sendMessage(session, 0x0146 /* CB_GETCOUNT */, 0, 0),
          (count) => count > 0,
        );
        sendMessage(session, CB_SETCURSEL, 0, 0); // New Session
        sendMessage(panel, WM_COMMAND, CBN_SELCHANGE << 16, session);
        await send("new session", 3);
        await idle();
        if (requests[2]!.messages.length !== 1) throw new Error("New Session retained the previous conversation");
        await send("stop me", 4);
        const stopTurn = async () => {
          const layout = String((await client.request(ControlCommand.TestLayout, ["get"]))[1]);
          const stop = /layout path=aiChat\S* kind=virtCtrlButton visibility=0 rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(
            layout,
          );
          if (!stop) throw new Error("Stop button was not shown while an API request was running");
          const x = +stop[1]! + Math.floor(+stop[3]! / 2);
          const y = +stop[2]! + Math.floor(+stop[4]! / 2);
          const point = (y << 16) | (x & 0xffff);
          sendMessage(panel, WM_MOUSEMOVE, 0, point);
          sendMessage(panel, WM_LBUTTONDOWN, MK_LBUTTON, point);
          sendMessage(panel, WM_LBUTTONUP, 0, point);
          await idle();
        };
        await stopTurn();
        await pollUntil(
          async () => pending === undefined,
          (disconnected) => disconnected,
          {
            error: "Stop did not disconnect the HTTP stream",
          },
        );
        await send("after stop", 5);
        await idle();
        if (requests[4]!.messages.length !== 3 || requests[4]!.messages.some((m) => m.content === "stop me")) {
          throw new Error("Stopped request was committed to conversation history");
        }
        const radios = new Map<string, number>();
        enumChildWindows(panel, (hwnd) => {
          if (getClassName(hwnd) === "Button" && isWindowVisible(hwnd)) radios.set(getWindowText(hwnd), hwnd);
          return true;
        });
        for (const label of ["None", "Current page", "Entire document", "Page range"]) {
          if (!radios.has(label)) throw new Error("Missing context radio " + label);
        }
        const select = (label: string) => sendMessage(radios.get(label)!, 0x00f5 /* BM_CLICK */, 0, 0);
        const checkPages = async (pages: number[]) => {
          await send("read", requests.length + 1);
          await idle();
          const messages = requests.at(-1)!.messages;
          const prompt = messages.at(-1)!.content;
          if (prompt.includes("[p. 7](#page=7)") !== pages.length > 0)
            throw new Error("Unexpected citation instructions: " + prompt);
          const markers = Array.from(prompt.matchAll(/\[Page (\d+)\]/g), (m) => Number(m[1]));
          if (String(markers) !== String(pages)) throw new Error("Unexpected context: " + prompt);
          for (const [i, word] of ["PageOneText", "PageTwoText", "PageThreeText"].entries()) {
            if (prompt.includes(word) !== pages.includes(i + 1)) throw new Error("Unexpected page text: " + prompt);
          }
          if (messages.slice(0, -1).some((m) => m.content.includes("[Page ")))
            throw new Error("Context duplicated in history");
        };
        select("Current page");
        await checkPages([1]);
        select("Entire document");
        await checkPages([1, 2, 3]);
        await checkPages([1, 2, 3]);
        // Replacing a PDF with the same page count must invalidate the cache.
        writeFileSync(pdf + ".new", makeLinesPdf(["PageOneText revised", "PageTwoText", "PageThreeText", " "]));
        renameSync(pdf + ".new", pdf);
        sendCommandSync(frame, cmdId("CmdReloadDocument"));
        await client.waitForRenderIdle();
        await checkPages([1, 2, 3]);
        if (!requests.at(-1)!.messages.at(-1)!.content.includes("revised")) throw new Error("Old text after reload");
        select("Page range");
        let range = 0;
        enumChildWindows(panel, (hwnd) => {
          if (hwnd !== input && isWindowVisible(hwnd) && /edit/i.test(getClassName(hwnd))) range = hwnd;
          return true;
        });
        if (!range) throw new Error("Missing page range field");
        sendText(range, "1,3");
        await checkPages([1, 3]);
        sendText(range, "2-3,3-");
        await checkPages([2, 3]);
        for (const bad of ["0", "1-8", "4", "bad"]) {
          sendText(range, bad);
          const before = requests.length;
          sendText(input, "invalid context");
          sendMessage(input, WM_KEYDOWN, VK_RETURN, 0);
          await idle();
          if (requests.length !== before) throw new Error("Sent invalid or empty context: " + bad);
        }
        select("None");
        await checkPages([]);

        writeFileSync(pdf + ".new", largeDocument(), "latin1");
        renameSync(pdf + ".new", pdf);
        sendCommandSync(frame, cmdId("CmdReloadDocument"));
        await client.waitForRenderIdle();
        select("Entire document");
        const before = requests.length;
        sendText(input, "cancel during extraction");
        sendMessage(input, WM_KEYDOWN, VK_RETURN, 0);
        await stopTurn();
        if (requests.length !== before) throw new Error("Sent after cancellation");
        sendText(input, "too large");
        sendMessage(input, WM_KEYDOWN, VK_RETURN, 0);
        await pollUntil(
          async () => isWindowEnabled(input),
          (enabled) => enabled,
          { timeoutMs: 60000 },
        );
        if (requests.length !== before) throw new Error("Oversized document reached provider");
        select("Page range");
        sendText(range, "1-2");
        await send("smaller", before + 1);
        await idle();
        if (requests.at(-1)!.messages.at(-1)!.content.length < 13000) throw new Error("Missing text in smaller range");
      },
      ["-appdata", appdata, pdf],
    );
  } finally {
    pending?.close();
    server.stop(true);
  }
}

if (import.meta.main) await runStandalone(testit);
