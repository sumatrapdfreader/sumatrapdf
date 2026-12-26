// Edit Page Content mode (Edit > Edit Page Content): select, move, resize,
// delete and retype the elements of a PDF page's content stream.
//
// A generated one-page PDF: three text lines in Helvetica, a filled rectangle
// and a 2x2 image. Checks, through the TestContentEdit control command:
//   - the element list: three text lines, a path and an image, sane boxes
//   - engine ops: move a text line, scale the rectangle, delete it, retype a
//     line with Latin text (the font and size stay) and with Cyrillic (needs a
//     fallback font), and the page text still has what was typed
//   - undo walks back through every step to the original list, redo forward
//   - the mode driven by posted input: hover, click select, mouse drag moves a
//     line, Ctrl+Z, arrows nudge by 1 pt (Shift: 10 pt), Delete removes the
//     rectangle and Ctrl+Z brings it back, a double-click opens the retype box
//     and typing + Enter changes the text, Esc twice leaves the mode
//   - the changes are saved like annotations (CmdSaveAnnotations) and a reopened
//     copy has the same elements
// Run: bun tests/edit-content.ts [--no-build] [-ng]

import { copyFileSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { assemblePdf, extractPageText, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG } from "./util.ts";
import {
  canvasBox,
  findCanvas,
  killAndWait,
  launchControlled,
  ngInput,
  ngKey,
  ngType,
  pressKey,
  waitForExit,
} from "./win-automation.ts";
import {
  clientToScreen,
  enumChildWindows,
  getClassName,
  MK_LBUTTON,
  packCoords,
  postChar,
  postKeyWithModifier,
  postMessage,
  setClipboardText,
  setCursorPos,
  setProcessDpiAware,
  sleep,
  VK_CONTROL,
  VK_ESCAPE,
  VK_LEFT,
  VK_RETURN,
  VK_SHIFT,
  WM_LBUTTONDBLCLK,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_MOUSEMOVE,
} from "./winapi.ts";

const kTag = "edit-content";
const kHardTimeoutMs = 180000 * SLOW_BUILD_FACTOR;
const VK_RIGHT = 0x27;
const VK_DELETE = 0x2e;
const VK_Z = 0x5a;

export function buildEditPdf(): Buffer {
  const pixels = "\xff\x00\x00".repeat(4);
  const content =
    // Relative positioning catches a multiline edit moving the following text.
    "BT /F1 18 Tf 72 700 Td (Line one) Tj\n" +
    "0 -50 Td (Line two) Tj ET\n" +
    // the font is set outside the text and a q .. Q changes it for a moment: the
    // third line must still be F1 18, not what the Q undid
    "/F1 18 Tf\n" +
    "q /F2 9 Tf Q\n" +
    "BT 72 600 Td (Line three) Tj ET\n" +
    "0.8 0.2 0.2 rg 100 300 100 50 re f\n" +
    "q 80 0 0 80 300 300 cm /Im1 Do Q\n";
  return Buffer.from(
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R " +
        "/Resources << /Font << /F1 6 0 R /F2 7 0 R >> /XObject << /Im1 5 0 R >> >> >>",
      `<< /Length ${content.length} >>\nstream\n${content}endstream`,
      `<< /Type /XObject /Subtype /Image /Width 2 /Height 2 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Length ${pixels.length} >>\nstream\n${pixels}\nendstream`,
      "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
      "<< /Type /Font /Subtype /Type1 /BaseFont /Courier >>",
    ]),
    "latin1",
  );
}

export type El = { idx: number; kind: string; bbox: number[]; bg: number; size: number; text: string };

export function parseList(raw: string): El[] {
  const out: El[] = [];
  for (const l of raw.split("\n")) {
    const m = /^(\d+) (\w+) bbox=([^ ]+) bg=(\d) size=([^ ]+) text='(.*)'$/.exec(l);
    if (m) {
      out.push({
        idx: +m[1]!,
        kind: m[2]!,
        bbox: m[3]!.split(",").map(Number),
        bg: +m[4]!,
        size: +m[5]!,
        text: m[6]!,
      });
    }
  }
  return out;
}

function check(cond: boolean, msg: string): void {
  if (!cond) {
    throw new Error(`${kTag}: ${msg}`);
  }
}

type App = Awaited<ReturnType<typeof launchControlled>>;

// runs fn on the PDF; a hard timeout kills only the process started here
async function withApp<T>(pdf: string, fn: (a: App) => Promise<T>): Promise<T> {
  const app = await launchControlled(["-view", "single page", "-zoom", "fit page", pdf]);
  const dog = setTimeout(() => {
    console.error(`${kTag}: hard timeout`);
    app.proc.kill();
    process.exit(1);
  }, kHardTimeoutMs);
  try {
    await app.client.setNotificationsEnabled(false);
    await app.client.waitForRenderIdle();
    return await fn(app);
  } finally {
    clearTimeout(dog);
    app.client.close();
    await killAndWait(app.proc);
  }
}

function helpers(client: App["client"]) {
  const ce = async (...a: (string | number)[]) =>
    String((await client.request(ControlCommand.TestContentEdit, a.map(String)))[1] ?? "").trim();
  const list = async () => parseList(await ce("list", 1));
  const state = () => ce("state");
  const invoke = async (c: string) => {
    await client.request(ControlCommand.TestInvokeCommand, [c]);
    await client.waitForRenderIdle();
  };
  return { ce, list, state, invoke };
}

const same = (a: El[], b: El[]) => JSON.stringify(a) === JSON.stringify(b);

export async function testit(): Promise<void> {
  setProcessDpiAware();
  const dir = tmpPath(kTag);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "doc.pdf");
  writeFileSync(pdf, buildEditPdf());
  const saved = join(dir, "saved.pdf");
  let finalList: El[] = [];

  await withApp(pdf, async ({ proc, client, frame }) => {
    const { ce, list, state, invoke } = helpers(client);

    // ---- the element list
    const L0 = await list();
    check(L0.length === 5, `want 5 elements, got ${L0.length}`);
    check(L0.filter((e) => e.kind === "text").length === 3, "want 3 text lines");
    check(
      L0.filter((e) => e.kind === "path").length === 1 && L0.filter((e) => e.kind === "image").length === 1,
      "want a path and an image",
    );
    for (const e of L0) {
      check(e.bbox[2]! > 1 && e.bbox[3]! > 1, `element ${e.idx} has an empty box`);
      check(
        e.bbox[0]! >= 0 && e.bbox[1]! >= 0 && e.bbox[0]! + e.bbox[2]! <= 612.5 && e.bbox[1]! + e.bbox[3]! <= 792.5,
        `element ${e.idx} is off the page`,
      );
    }
    const two = L0.findIndex((e) => e.text === "Line two");
    const rectIdx = L0.findIndex((e) => e.kind === "path");
    check(two >= 0 && rectIdx >= 0, "Line two and the rectangle not found");

    // ---- engine ops
    // #6776: CRLF counts once, blank lines add space, and the next relative
    // line stays put. Each new line can be moved without moving the others.
    let r = await ce("settext", 1, 0, "Line A\r\n\nLine B");
    check(r.startsWith("OK"), `multiline: ${r}`);
    const split = await list();
    check(split[0]!.text === "Line A" && split[1]!.text === "Line B", `split: ${JSON.stringify(split)}`);
    check(
      Math.abs(split[1]!.bbox[1]! - split[0]!.bbox[1]! - 43.2) < 0.1,
      `wrong blank line spacing: ${JSON.stringify(split)}`,
    );
    check(same([{ ...split[2]!, idx: two }], [L0[two]!]), "splitting moved the following line");
    await ce("move", 1, 1, 20, 0);
    const moved = await list();
    check(Math.abs(moved[1]!.bbox[0]! - split[1]!.bbox[0]! - 20) < 0.1, "second line did not move");
    check(same([moved[0]!, moved[2]!], [split[0]!, split[2]!]), "moving one line moved its neighbors");
    await invoke("CmdUndo");
    check(same(await list(), split), "undo move failed");
    await invoke("CmdUndo");
    check(same(await list(), L0), "multiline edit was not one undo step");

    r = await ce("move", 1, two, 50, 20);
    check(r.startsWith("OK"), `move: ${r}`);
    const L1 = await list();
    check(Math.abs(L1[two]!.bbox[0]! - L0[two]!.bbox[0]! - 50) < 1, "move: x not changed by 50");
    check(Math.abs(L1[two]!.bbox[1]! - L0[two]!.bbox[1]! - 20) < 1, "move: y not changed by 20");

    r = await ce("scale", 1, rectIdx, 2, 2);
    check(r.startsWith("OK"), `scale: ${r}`);
    const L2 = await list();
    check(Math.abs(L2[rectIdx]!.bbox[2]! / L1[rectIdx]!.bbox[2]! - 2) < 0.05, "scale: width not doubled");
    check(Math.abs(L2[rectIdx]!.bbox[0]! - L1[rectIdx]!.bbox[0]!) < 0.5, "scale: top-left x moved");

    r = await ce("delete", 1, rectIdx);
    check(r.startsWith("OK"), `delete: ${r}`);
    const L3 = await list();
    check(L3.length === 4 && !L3.some((e) => e.kind === "path"), "delete: the rectangle is still there");

    r = await ce("settext", 1, 0, "Hello edited");
    check(r.startsWith("OK"), `settext Latin: ${r}`);
    const L4 = await list();
    check(L4[0]!.text === "Hello edited", `settext Latin: text is '${L4[0]!.text}'`);
    check(L4[0]!.size === L3[0]!.size, `settext Latin: size ${L3[0]!.size} became ${L4[0]!.size}`);
    check(L4[0]!.kind === "text" && L4.length === L3.length, "settext Latin: elements changed");

    const three = L4.findIndex((e) => e.text === "Line three");
    r = await ce("settext", 1, three, "Привет\nмир");
    check(r.startsWith("OK"), `settext Cyrillic (fallback font): ${r}`);
    const L5 = await list();
    check(L5[three]!.text === "Привет" && L5[three + 1]!.text === "мир", `Cyrillic text is '${L5[three]!.text}'`);
    check(
      Math.abs(L5[three]!.size - L4[three]!.size) < 0.5,
      `q/Q font state: size ${L4[three]!.size} became ${L5[three]!.size}`,
    );

    // ---- undo walks back, redo forward
    const stages = [L4, L3, L2, L1, L0];
    for (let i = 0; i < 5; i++) {
      await invoke("CmdUndo");
      check(same(await list(), stages[i]!), `after undo ${i + 1} the list differs`);
    }
    for (let i = 0; i < 5; i++) {
      await invoke("CmdRedo");
    }
    check(same(await list(), L5), "redo did not restore the edits");
    for (let i = 0; i < 5; i++) {
      await invoke("CmdUndo");
    }
    check(same(await list(), L0), "undoing everything did not restore the original");

    // ---- the mode, driven by posted input
    const canvas = findCanvas(frame);
    const box = await canvasBox(client, canvas);
    // ng takes mouse input over TestInput (client pixels); orig gets posted messages
    const mouse = async (msg: number, x: number, y: number, wp = 0) => {
      if (!USE_NG) {
        postMessage(canvas, msg, wp, packCoords(x + box.x, y + box.y));
        return;
      }
      const kind = msg === WM_MOUSEMOVE ? "move" : msg === WM_LBUTTONUP ? "up" : "down";
      const held = msg === WM_MOUSEMOVE && wp !== 0 ? 1 : 0;
      // the second quick press of a double-click counts as clicks=2 in gpui
      await ngInput(client, [kind, x + box.x, y + box.y, held, 0]);
    };
    // a key with Ctrl / Shift held: ng takes the modifier bits (1 ctrl, 2 shift) over TestInput
    const modKey = async (vk: number, modVk: number, settle: number) => {
      if (USE_NG) {
        await ngInput(client, ["key", vk, modVk === VK_CONTROL ? 1 : 2]);
        await sleep(settle);
        return;
      }
      const rel = postKeyWithModifier(canvas, vk, modVk);
      await sleep(settle);
      rel();
    };
    r = await ce("mode", "on");
    check(r.startsWith("OK"), `mode on: ${r}`);
    check((await state()).includes("on=1"), "mode is not on");
    await client.waitForRenderIdle();
    await ce("select", 1, two);
    const rect = (await ce("selrect")).replace("OK ", "").split(" ").map(Number) as [number, number, number, number];
    const zoom = rect[2] / L0[two]!.bbox[2]!;
    const cx = Math.round(rect[0] + rect[2] / 2);
    const cy = Math.round(rect[1] + rect[3] / 2);
    await pressKey(canvas, VK_ESCAPE);
    check((await state()).includes("sel=0:-1"), "Esc did not clear the selection");
    check((await state()).includes("on=1"), "one Esc left the mode");

    // Capture and cursor updates also generate moves at the real pointer.
    if (!USE_NG) {
      const screen = clientToScreen(canvas, cx + box.x, cy + box.y);
      setCursorPos(screen.x, screen.y);
    }
    await mouse(WM_MOUSEMOVE, cx, cy);
    await sleep(300);
    check((await state()).includes(`hover=1:${two}`), `hover not on the line: ${await state()}`);
    await mouse(WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
    await sleep(100);
    await mouse(WM_LBUTTONUP, cx, cy);
    await sleep(300);
    check((await state()).includes(`sel=1:${two}`), `click did not select: ${await state()}`);
    check((await list()).length === L0.length && same(await list(), L0), "a click changed the page");

    // drag by 60,30 px (not a double-click with the press before)
    await sleep(800);
    // Queue the complete Win32 drag together. When the queue drains after
    // SetCapture, Windows synthesizes a move with the physical button up,
    // which correctly cancels a drag before the next posted move.
    await mouse(WM_LBUTTONDOWN, cx, cy, MK_LBUTTON);
    for (let i = 1; i <= 6; i++) {
      await mouse(WM_MOUSEMOVE, cx + i * 10, cy + i * 5, MK_LBUTTON);
    }
    await mouse(WM_LBUTTONUP, cx + 60, cy + 30);
    await sleep(500);
    await client.waitForRenderIdle();
    const D1 = await list();
    const ddx = D1[two]!.bbox[0]! - L0[two]!.bbox[0]!;
    const ddy = D1[two]!.bbox[1]! - L0[two]!.bbox[1]!;
    check(
      Math.abs(ddx - 60 / zoom) < 1.5 && Math.abs(ddy - 30 / zoom) < 1.5,
      `drag moved by ${ddx},${ddy} pt, want ~${60 / zoom},${30 / zoom}`,
    );
    check((await state()).includes(`sel=1:${two}`), "the line is not selected after the drag");
    await modKey(VK_Z, VK_CONTROL, 500);
    await client.waitForRenderIdle();
    check(same(await list(), L0), "Ctrl+Z did not undo the drag");
    check((await state()).includes("sel=0:-1"), "undo kept the selection");

    // arrows: 1 pt, Shift 10 pt
    await ce("select", 1, two);
    const dx = async () => (await list())[two]!.bbox[0]! - L0[two]!.bbox[0]!;
    await pressKey(canvas, VK_RIGHT);
    await sleep(300);
    check(Math.abs((await dx()) - 1) < 0.1, `Right moved by ${await dx()} pt, want 1`);
    await modKey(VK_RIGHT, VK_SHIFT, 400);
    check(Math.abs((await dx()) - 11) < 0.1, `Shift+Right moved to ${await dx()} pt, want 11`);
    await pressKey(canvas, VK_LEFT);
    await sleep(300);
    check(Math.abs((await dx()) - 10) < 0.1, `Left moved to ${await dx()} pt, want 10`);

    // Delete and undo
    await ce("select", 1, rectIdx);
    await pressKey(canvas, VK_DELETE);
    await sleep(400);
    const D2 = await list();
    check(D2.length === L0.length - 1 && !D2.some((e) => e.kind === "path"), "Delete did not remove the rectangle");
    check((await state()).includes("sel=0:-1"), "a selection is left after Delete");
    await modKey(VK_Z, VK_CONTROL, 500);
    await client.waitForRenderIdle();
    const D3 = await list();
    check(D3.length === L0.length && D3.some((e) => e.kind === "path"), "Ctrl+Z did not bring the rectangle back");

    // retype: double-click, type, Enter
    const one = D3.findIndex((e) => e.text === "Line one");
    await ce("select", 1, one);
    const rc1 = (await ce("selrect")).replace("OK ", "").split(" ").map(Number) as number[];
    await pressKey(canvas, VK_ESCAPE);
    const dx1 = Math.round(rc1[0]! + rc1[2]! / 2);
    const dy1 = Math.round(rc1[1]! + rc1[3]! / 2);
    await mouse(WM_LBUTTONDOWN, dx1, dy1, MK_LBUTTON);
    await sleep(60);
    await mouse(WM_LBUTTONUP, dx1, dy1);
    await sleep(100);
    await mouse(WM_LBUTTONDBLCLK, dx1, dy1, MK_LBUTTON);
    await sleep(60);
    await mouse(WM_LBUTTONUP, dx1, dy1);
    await sleep(400);
    check((await state()).includes("editing=1"), `double-click did not open the retype box: ${await state()}`);
    const nativeEdit = () => {
      const edits: number[] = [];
      enumChildWindows(canvas, (h) => {
        if (getClassName(h) === "Edit") {
          edits.push(h);
        }
        return true;
      });
      const edit = edits[edits.length - 1] ?? 0;
      check(edit !== 0, "the retype box has no edit control");
      return edit;
    };
    if (USE_NG) {
      await ngType(client, "Typed text");
      await ngInput(client, ["key", VK_RETURN, 2]); // Shift+Enter
      check(setClipboardText("Second\r\nThird"), "clipboard unavailable");
      await ngInput(client, ["key", 0x56, 1]); // Ctrl+V
      await sleep(300);
      await ngKey(client, VK_RETURN);
    } else {
      const edit = nativeEdit();
      for (const ch of "Typed text") await postChar(edit, ch);
      await sleep(150);
      const release = postKeyWithModifier(edit, VK_RETURN, VK_SHIFT);
      await sleep(200);
      release();
      check(setClipboardText("Second\r\nThird"), "clipboard unavailable");
      postMessage(edit, 0x0302, 0, 0); // WM_PASTE
      await sleep(150);
      await pressKey(edit, VK_RETURN);
    }
    await sleep(500);
    await client.waitForRenderIdle();
    const D4 = await list();
    check(D4[one]!.text === "Typed text", `retyped text is '${D4[one]!.text}'`);
    check(
      D4[one + 1]!.text === "Second" && D4[one + 2]!.text === "Third",
      `Shift+Enter / paste: ${JSON.stringify(D4)}`,
    );
    check(D4[one]!.size === L0[one]!.size, "retyping changed the font size");
    check((await state()).includes("editing=0"), "the retype box is still open after Enter");
    // the Enter that closed the box must not open it again
    await sleep(500);
    check((await state()).includes("editing=0"), "the retype box opened again");

    // Reopen an inserted line and discard a change with Escape.
    await ce("select", 1, one + 1);
    await pressKey(canvas, VK_RETURN);
    await sleep(250);
    check((await state()).includes("editing=1"), "could not retype the second line");
    if (USE_NG) {
      await ngType(client, "Discard");
      await ngKey(client, VK_ESCAPE);
    } else {
      const edit = nativeEdit();
      await postChar(edit, "X");
      await pressKey(edit, VK_ESCAPE);
    }
    await sleep(250);
    check((await state()).includes("editing=0") && same(await list(), D4), "Esc did not cancel the edit");

    // Esc twice leaves the mode
    await pressKey(canvas, VK_ESCAPE);
    check((await state()).includes("on=1"), "the first Esc left the mode");
    await pressKey(canvas, VK_ESCAPE);
    check((await state()).includes("on=0"), "the second Esc did not leave the mode");

    // ---- save like annotations
    finalList = await list();
    check(
      finalList[one]!.text === "Typed text" && Math.abs(finalList[two + 2]!.bbox[0]! - L0[two]!.bbox[0]! - 10) < 0.1,
      "edits are not in place before saving",
    );
    await invoke("CmdSaveAnnotations");
    await sleep(500);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdExit"]);
    check(await waitForExit(proc), "the app did not exit");
  });

  copyFileSync(pdf, saved);
  await withApp(saved, async ({ client }) => {
    const { list } = helpers(client);
    const Ls = await list();
    check(same(Ls, finalList), `the reopened copy differs:\n${JSON.stringify(Ls)}\n${JSON.stringify(finalList)}`);
  });
  const txt = extractPageText(saved, 1);
  check(
    ["Typed text", "Second", "Third", "Line three"].every((line) => txt.includes(line)),
    `saved page text is ${JSON.stringify(txt)}`,
  );
  rmSync(dir, { recursive: true, force: true });
  console.log(`${kTag}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
