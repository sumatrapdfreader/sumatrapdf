// Alt + a top-row number selects a tab by virtual key. On French AZERTY
// the unshifted key for 1 types '&'. On US keyboards Shift+1 types '!'.
import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { ControlCommand as C } from "./control.ts";
import { makeTextPdf, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, waitForContextMenu } from "./win-automation.ts";
import { holdModifiers, postMessage, sleep, VK_CONTROL, VK_MENU, VK_SHIFT } from "./winapi.ts";

const WM_SYSKEYDOWN = 0x0104;
const WM_SYSKEYUP = 0x0105;
const VK_NUMPAD1 = 0x61;

export async function testit(): Promise<void> {
  const files = [1, 2, 3].map((n) => {
    const path = tmpPath("issue-6804-" + n + ".pdf");
    writeFileSync(path, makeTextPdf("Tab " + n));
    return path;
  });
  const settings = `UiLanguage = fr
UseTabs = true
NoHomeTab = true
ShowMenubar = true
ShowMenubarWithTabs = false
CheckForUpdates = false
RestoreSession = false
Shortcuts [
  [
    Cmd = CmdNextTab
    Key = Alt + 3
  ]
]
`;
  const dir = writeAppdata("issue-6804", settings);
  const { proc, client, frame } = await launchControlled(["-appdata", dir, ...files]);
  try {
    await client.waitForRenderIdle();
    const current = async () => String((await client.request(C.TestCurrentTab, []))[1]);
    assert.ok((await current()).includes(files[2]!));
    async function alt(vk: number, expected: number, extra?: number) {
      if (USE_NG) {
        const mods = 4 | (extra === VK_SHIFT ? 2 : extra === VK_CONTROL ? 1 : 0);
        await client.request(C.TestInput, ["key", vk, mods]);
        await client.request(C.TestInput, ["keyup", vk, mods]);
      } else {
        const release = holdModifiers(frame, VK_MENU, ...(extra ? [extra] : []));
        try {
          // System key with Alt down (bit 29), before character translation.
          const scan = vk === VK_NUMPAD1 ? 0x4f : vk - 0x30 + 1;
          const lp = 0x20000001 | (scan << 16);
          postMessage(frame, WM_SYSKEYDOWN, VK_MENU, 0x20380001);
          postMessage(frame, WM_SYSKEYDOWN, vk, lp);
          postMessage(frame, WM_SYSKEYUP, vk, lp | 0xc0000000);
          await sleep(120);
        } finally {
          release();
        }
        postMessage(frame, WM_SYSKEYUP, VK_MENU, 0xc0380001);
        assert.equal(await waitForContextMenu(100, proc.pid), 0, "Alt opened the menu");
      }
      const tab = await current();
      assert.ok(tab.includes(files[expected - 1]!), `Alt+VK ${vk}, extra ${extra}: wanted tab ${expected}, got ${tab}`);
    }
    await alt(0x31, 1);
    await alt(0x33, 2); // custom Alt+3 wins
    await alt(0x38, 2); // no eighth tab
    await alt(0x39, 3); // last tab
    await alt(0x31, 3, VK_CONTROL); // AltGr
    await alt(VK_NUMPAD1, 3);
    await alt(0x31, 1, VK_SHIFT);
    await alt(0x32, 2);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) await runStandalone(testit);
