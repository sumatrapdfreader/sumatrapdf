// Typing a command palette prefix at the document opens the palette in that
// mode: ">" commands, "@" tabs, "#" history, "$" favorites, "%" table of
// contents, "&" thumbnails, "*" annotations, "=" settings. They are ASCII
// accelerators (matched on the typed character, so on any keyboard layout) for
// CmdCommandPalette, the CmdNavigate* aliases and CmdQuickEditSettings. A text
// field keeps the character: "#" typed into the find box must not open the
// palette. The numeric keypad's "*" rotates the page and only that (#6760).
//
// Run: bun tests/palette-prefix-keys.ts [--no-build]

import { ControlCommand, withControlledSumatra, type ControlClient } from "./control.ts";
import { cmdId, EXE, runStandalone, USE_NG } from "./util.ts";
import {
  findCanvas,
  findPalette,
  sendCommand,
  waitForFrame,
  paletteState,
  type PaletteState,
} from "./win-automation.ts";
import { WM_CHAR, WM_KEYDOWN, VK_ESCAPE, getFocusedHwnd, postMessage, sleep } from "./winapi.ts";
const PDF = "ext/a-zlib/zlib.3.pdf";
const VK_SHIFT = 0x10;
const VK_MULTIPLY = 0x6a;

// prefix key => the query length the palette shows (the default mode shows
// no prefix) and whether it is the thumbnail grid
const KEYS: { key: string; queryLen: number; thumb: boolean }[] = [
  { key: ">", queryLen: 0, thumb: false },
  { key: "@", queryLen: 1, thumb: false },
  { key: "#", queryLen: 1, thumb: false },
  { key: "$", queryLen: 1, thumb: false },
  { key: "%", queryLen: 1, thumb: false },
  { key: "&", queryLen: 1, thumb: true },
  { key: "*", queryLen: 1, thumb: false },
  { key: "=", queryLen: 1, thumb: false },
];

async function waitFor(client: ControlClient, what: string, pred: (p: PaletteState) => boolean): Promise<PaletteState> {
  const deadline = Date.now() + 8000;
  let last = await paletteState(client);
  while (!pred(last)) {
    if (Date.now() > deadline) {
      throw new Error(`palette-prefix-keys: ${what}; palette is ${JSON.stringify(last)}`);
    }
    await sleep(40);
    last = await paletteState(client);
  }
  return last;
}

async function closePalette(client: ControlClient, frame: number): Promise<void> {
  // the thumbnail grid takes one Esc for the grid and one for the palette
  for (let i = 0; i < 3 && (await paletteState(client)).open; i++) {
    postMessage(findPalette(frame).edit || getFocusedHwnd(frame), WM_KEYDOWN, VK_ESCAPE, 0);
    await sleep(150);
  }
  await waitFor(client, "Esc did not close the palette", (p) => !p.open);
}

// Fit Page zoom of the first page: a portrait page turned on its side gets another
async function pageZoom(client: ControlClient): Promise<number> {
  const raw = String((await client.request(ControlCommand.TestTrim, ["boxes"]))[1] ?? "");
  const m = /^page=1 .* zoom=([\d.]+)/m.exec(raw);
  if (!m) {
    throw new Error(`palette-prefix-keys: no zoom in ${raw}`);
  }
  return Number(m[1]);
}

async function checkKeypadMultiply(client: ControlClient, frame: number, canvas: number): Promise<void> {
  const before = await pageZoom(client);
  // orig's message loop types the '*' after the key; ng's test input types only
  // the characters of keys nobody handled
  postMessage(frame, WM_KEYDOWN, VK_MULTIPLY, 0);
  if (USE_NG) {
    postMessage(frame, WM_CHAR, "*".charCodeAt(0), 0);
  }
  const deadline = Date.now() + 8000;
  while ((await pageZoom(client)) === before) {
    if (Date.now() > deadline) {
      throw new Error("palette-prefix-keys: keypad '*' did not rotate the page");
    }
    await sleep(40);
  }
  await sleep(400);
  if ((await paletteState(client)).open) {
    throw new Error("palette-prefix-keys: keypad '*' opened the palette");
  }
  // the main keyboard's '*' right after it does open the palette
  if (USE_NG) {
    // GPUI tracks modifiers separately. Send the actual Shift+8 keydown
    // before its character so the last key is no longer keypad multiply.
    await client.request(ControlCommand.TestInput, ["key", "8".charCodeAt(0), 2, 0, 0]);
  } else {
    postMessage(frame, WM_KEYDOWN, VK_SHIFT, 0);
  }
  postMessage(canvas, WM_CHAR, "*".charCodeAt(0), 0);
  await waitFor(client, "'*' after keypad '*' did not open the palette", (p) => p.open && p.queryLen === 1);
  await closePalette(client, frame);
}

export async function testit(): Promise<void> {
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      const frame = await waitForFrame(proc.pid!);
      await client.waitForRenderIdle(30000);
      const canvas = findCanvas(frame);
      for (const k of KEYS) {
        postMessage(canvas, WM_CHAR, k.key.charCodeAt(0), 0);
        await waitFor(
          client,
          `'${k.key}' did not open the palette with queryLen ${k.queryLen}, thumb ${k.thumb}`,
          (p) => p.open && p.queryLen === k.queryLen && (p.thumb === 1) === k.thumb,
        );
        if (k.key === "@") {
          postMessage(findPalette(frame).edit || getFocusedHwnd(frame), WM_CHAR, "@".charCodeAt(0), 0);
          await waitFor(
            client,
            "'@@' did not show the open tab",
            (p) => p.open && p.queryLen === 2 && p.thumb === 1 && p.rendered === 1,
          );
        }
        await closePalette(client, frame);
      }

      await checkKeypadMultiply(client, frame, canvas);

      // the find box keeps a typed prefix
      sendCommand(frame, cmdId("CmdFindFirst"));
      await sleep(300);
      const edit = getFocusedHwnd(frame);
      // ng has one handle for the frame, the canvas and the focus: ask the find UI
      const findUi = USE_NG ? String((await client.request(ControlCommand.TestFindUiState, ["state"]))[1] ?? "") : "";
      const findOpen = USE_NG ? /compact=1|floating=1/.test(findUi) : edit !== canvas;
      if (!edit || !findOpen) {
        throw new Error("palette-prefix-keys: the find box did not take the focus");
      }
      postMessage(edit, WM_CHAR, "#".charCodeAt(0), 0);
      await sleep(400);
      if ((await paletteState(client)).open) {
        throw new Error("palette-prefix-keys: '#' typed into the find box opened the palette");
      }
      console.log("palette-prefix-keys: OK");
    },
    ["-window-pos", "1000x700@40x40", "-view", "single page", "-zoom", "fit page", PDF],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
