// Both toolbar sections wrap in narrow windows (#6822). Button coordinates
// are relative to the toolbar in the original app and to the frame in ng.
import assert from "node:assert/strict";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { pollUntil, ROOT, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { moveWindow } from "./winapi.ts";

async function readToolbar(client: ControlClient) {
  const [code, text] = await client.request(ControlCommand.TestToolbarButtons, []);
  assert.equal(code, 0, String(text));
  const raw = String(text);
  const host = /^host dx=(\d+) dy=(\d+) overlay=(\d)(?: x=(-?\d+) y=(-?\d+))?/m.exec(raw);
  assert(host, "no toolbar bounds");
  const x = Number(host[4] ?? 0);
  const y = Number(host[5] ?? 0);
  const main = Array.from(raw.matchAll(/^idx=\d+ cmd=[1-9]\d* hidden=0 rect=(-?\d+),-?\d+,(-?\d+),/gm));
  const left = Math.min(...main.map((m) => +m[1]! - x));
  const right = Math.max(...main.map((m) => +m[2]! - x));
  const buttons = [];
  for (const line of raw.split("\n")) {
    if (!line.startsWith("annotation-idx=") || line.includes(" hidden=1 ") || line.includes(" cmd=0 ")) continue;
    const m = /cmd=(\d+) hidden=0 enabled=\d rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/.exec(line);
    assert(m, line);
    buttons.push({ cmd: +m[1]!, left: +m[2]! - x, top: +m[3]! - y, right: +m[4]! - x, bottom: +m[5]! - y });
  }
  return { dx: +host[1]!, dy: +host[2]!, overlay: host[3] === "1", buttons, left, right };
}

async function checkLanguage(lang: string) {
  const dir = writeAppdata("toolbar-wrap-" + lang, `UiLanguage = ${lang}\nToolbar = show\nRestoreSession = false\n`);
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, "-window-pos", "1400x700@0x0", pdf]);
  async function invoke(cmd: string) {
    const [code, detail] = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
    assert.equal(code, 0, String(detail));
    await client.waitForRenderIdle();
  }
  let commands: number[] | undefined;
  async function check(width: number, overlay: boolean) {
    const label = `${lang} ${width}px overlay=${overlay}`;
    const bar = await pollUntil(
      () => readToolbar(client),
      (b) => b.overlay === overlay && b.dx > 0 && b.buttons.length >= 2 && b.buttons.every((r) => r.bottom > r.top),
      { error: (b) => `${label}: no edit toolbar: ${JSON.stringify(b)}` },
    );
    const { dx, dy, buttons } = bar;
    const ids = buttons.map((b) => b.cmd);
    commands ??= ids;
    assert.deepEqual(ids, commands, label);
    const clipped = buttons.filter(
      (b) => b.left < 0 || b.top < 0 || b.left >= b.right || b.right > dx || b.bottom > dy,
    );
    assert(!clipped.length, `${label}: outside ${dx}x${dy}: ${JSON.stringify(clipped)}`);
    assert.equal(buttons[0]!.left > buttons[1]!.left, lang === "ar", label);
    const rows = new Set(buttons.map((b) => b.top)).size;
    assert.equal(rows > 1, width < 1400, `${label}: ${rows} edit rows`);
    if (overlay && width === 1400) {
      assert(
        Math.abs(bar.left - (dx - bar.right)) <= 2,
        `${label}: main toolbar margins ${bar.left}, ${dx - bar.right}`,
      );
    }
    console.log(`  ${label}: buttons=${buttons.length} editRows=${rows} toolbar=${dx}x${dy}`);
    return bar;
  }
  try {
    await client.waitForRenderIdle();
    const wide = await pollUntil(
      () => readToolbar(client),
      (b) => b.dy > 0,
    );
    // Resize before entering Edit PDF, then resize again with the tools open.
    moveWindow(frame, 0, 0, 420, 700);
    const narrow = await pollUntil(
      () => readToolbar(client),
      (b) => b.dy >= 2 * wide.dy,
    );
    await invoke("CmdToggleEditPDF");
    for (const width of [420, 1400, 680]) {
      if (width !== 420) {
        moveWindow(frame, 0, 0, width, 700);
        await client.waitForRenderIdle();
      }
      const docked = await check(width, false);
      if (width === 420) assert(docked.dy >= narrow.dy + 2 * wide.dy);
      if (width === 1400) assert.equal(docked.dy, 2 * wide.dy);
      await invoke("CmdSetToolbarMode overlay");
      const floating = await check(width, true);
      assert(floating.dx <= docked.dx, "overlay wider than the window");
      await invoke("CmdSetToolbarMode show");
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await checkLanguage("en");
  await checkLanguage("ar");
}

if (import.meta.main) await runStandalone(testit);
