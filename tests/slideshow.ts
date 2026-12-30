// Run: bun tests/slideshow.ts [--no-build] [-ng]

import { writeFileSync } from "node:fs";
import { ControlCommand } from "./control.ts";
import { makeBlankPdf, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { getFocusedHwnd, postMessage, sleep, VK_ESCAPE, VK_RIGHT, VK_SPACE, WM_KEYDOWN, WM_KEYUP } from "./winapi.ts";

export async function testit(): Promise<void> {
  const pdf = tmpPath("slideshow.pdf");
  writeFileSync(pdf, makeBlankPdf(3), "latin1");
  const { proc, client, frame } = await launchControlled(["-view", "continuous", pdf]);
  async function cmd(name: string) {
    const [code, detail] = await client.request(ControlCommand.TestInvokeCommand, [name]);
    if (code !== 0) throw new Error(`${name}: ${detail}`);
  }
  async function page() {
    const res = await client.request(ControlCommand.TestFavoriteNav, ["page", 0]);
    return Number(/OK page=(\d+)/.exec(String(res[1]))?.[1]);
  }
  async function expectPage(want: number, why: string) {
    await pollUntil(page, (n) => n === want, {
      timeoutMs: 3500,
      error: (n) => `slideshow: ${why}: page ${n}, expected ${want}`,
    });
  }
  async function expectPresentation(on: boolean) {
    await pollUntil(
      async () => String((await client.request(ControlCommand.TestDisplayMode, ["get"]))[1]),
      (s) => s.includes(on ? "mode=single page presentation=1" : "mode=continuous presentation=0"),
      { timeoutMs: 5000, error: (s) => `slideshow: expected presentation=${on}, got ${s}` },
    );
  }
  async function key(vk: number, held = false) {
    const hwnd = getFocusedHwnd(frame) || frame;
    postMessage(hwnd, WM_KEYDOWN, vk, 1);
    if (held) postMessage(hwnd, WM_KEYDOWN, vk, 0x40000001);
    postMessage(hwnd, WM_KEYUP, vk, 0xc0000001);
    await sleep(100);
  }
  async function stays(want: number, why: string) {
    await sleep(1300);
    const got = await page();
    if (got !== want) throw new Error(`slideshow: ${why}: page ${got}, expected ${want}`);
  }

  try {
    await client.waitForRenderIdle();
    await cmd("CmdStartSlideshow 1 corner: 4");
    await expectPresentation(true);
    await key(VK_SPACE, true);
    await stays(1, "paused");
    await key(VK_RIGHT);
    await expectPage(2, "manual advance");
    await stays(2, "manual advance while paused");
    await key(VK_SPACE);
    await expectPage(3, "resumed");
    await stays(3, "stop at the end");
    await expectPresentation(true);
    await key(VK_ESCAPE);
    await expectPresentation(false);

    await cmd("CmdStartSlideshow 1 reverse repeat corner: 1");
    await expectPresentation(true);
    await cmd("CmdPresentationBlackBackground");
    await stays(3, "blank screen");
    await cmd("CmdPresentationBlackBackground");
    await expectPage(2, "reverse from current page");
    await expectPage(1, "reverse");
    await expectPage(3, "wrap");
    await key(VK_ESCAPE);
    await expectPresentation(false);
    await cmd("CmdTogglePresentationMode");
    await expectPresentation(true);
    await stays(3, "ordinary presentation");
    await cmd("CmdTogglePresentationMode");
    await expectPresentation(false);
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("slideshow: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
