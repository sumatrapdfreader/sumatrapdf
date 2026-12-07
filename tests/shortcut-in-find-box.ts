// A function-key shortcut must work while the search box has the focus, in the
// compact find bar and in the floating find window. ng's search edit took
// every key, so e.g. F13 bound in Shortcuts did nothing while searching.
//
// Run: bun tests/shortcut-in-find-box.ts [--no-build] [-ng]

import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { pollUntil, ROOT, runStandalone, writeAppdata } from "./util.ts";
import { getFocusedHwnd, isIconic, postMessage, sleep } from "./winapi.ts";
import { killAndWait, launchControlled, pressKey } from "./win-automation.ts";

const kTag = "shortcut-in-find-box";
const PDF = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
// no default binding
const VK_F13 = 0x7c;
const WM_SYSCOMMAND = 0x0112;
const SC_RESTORE = 0xf120;

async function check(floating: boolean): Promise<void> {
  const what = floating ? "floating find window" : "compact find bar";
  const appdata = writeAppdata(
    `${kTag}-${floating ? "floating" : "compact"}`,
    [
      "UiLanguage = en",
      "CheckForUpdates = false",
      "RestoreSession = false",
      `SearchUIFloating = ${floating}`,
      "Shortcuts [\n    [\n        Cmd = CmdMinimizeWindow\n        Key = F13\n    ]\n]",
    ].join("\n"),
  );
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, PDF]);
  try {
    await client.waitForRenderIdle();
    await client.request(ControlCommand.TestInvokeCommand, ["CmdFindFirst"]);
    await pollUntil(
      async () => String((await client.request(ControlCommand.TestFindUiState, ["state"]))[1] ?? ""),
      (s) => (floating ? /floating=1/ : /compact=1/).test(s),
      { error: (s) => `${kTag}: the ${what} didn't show: ${s}` },
    );
    await sleep(300);
    const focused = getFocusedHwnd(frame) || frame;
    await pressKey(focused, VK_F13);
    await pollUntil(
      () => isIconic(frame),
      (iconic) => iconic,
      { timeoutMs: 5000, error: `${kTag}: F13 in the ${what} didn't run its shortcut` },
    );
    postMessage(frame, WM_SYSCOMMAND, SC_RESTORE, 0);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await check(false);
  await check(true);
}

if (import.meta.main) {
  await runStandalone(testit);
}
