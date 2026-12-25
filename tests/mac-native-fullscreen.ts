// #6778: the green button enters AppKit full screen, even on Home.
// Run on an unlocked Mac with bun tests/mac-native-fullscreen.ts
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { EXE, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { ngInput } from "./win-automation.ts";
import { VK_ESCAPE } from "./winapi.ts";

async function waitForMode(client: ControlClient, native: boolean, app = false): Promise<void> {
  // AppKit sets the style mask before the animation ends. Wait for the
  // notification to update the existing menu too, without building a new one.
  await pollUntil(
    async () => {
      const state = String((await client.request(ControlCommand.TestUiState, ["macfullscreen", 0]))[1]);
      const menu = String((await client.request(ControlCommand.TestMainMenu, ["installed"]))[1]);
      const item = menu
        .split("\n")
        .find((s) => s.includes("\tCmdToggleFullscreen\t"))
        ?.split("\t");
      const layout = String((await client.request(ControlCommand.TestLayout, []))[1]);
      return { state, item, appMode: /window .* fullscreen=(\d)/.exec(layout)?.[1] };
    },
    ({ state, item, appMode }) =>
      state.startsWith(native ? "fullscreen=1" : "fullscreen=0") &&
      item?.[3] === "0" &&
      item[5] === (native ? "Exit Full Screen" : "Fullscreen") &&
      appMode === (app ? "1" : "0"),
    { error: (last) => `expected native=${native} app=${app}, got ${JSON.stringify(last)}` },
  );
}

export async function testit(): Promise<void> {
  if (!IS_MAC) return;
  const dir = writeAppdata("mac-native-fullscreen", "UiLanguage = en\nEscToExit = true\nRestoreSession = false");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await waitForMode(client, false);
      // Outside a native Space the command still toggles our fullscreen.
      for (const on of [true, false]) {
        await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleFullscreen"]);
        await waitForMode(client, false, on);
      }
      // AppKit cancels Space transitions on a locked desktop.
      const session = Bun.spawnSync(["/usr/sbin/ioreg", "-n", "Root", "-d1"]);
      if (session.stdout.toString().includes('"CGSSessionScreenIsLocked"=Yes')) {
        console.log("SKIP native fullscreen transitions on a locked Mac");
        return;
      }
      for (const key of ["shortcut", "escape", "menu"]) {
        await client.request(ControlCommand.TestUiState, ["macfullscreen", 1]);
        await waitForMode(client, true);
        if (key === "shortcut") {
          await ngInput(client, ["key", 0x46, 1 | 16]); // Control+Command+F
        } else if (key === "escape") {
          await ngInput(client, ["key", VK_ESCAPE, 0]);
        } else {
          await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleFullscreen"]);
        }
        await waitForMode(client, false);
      }
    },
    ["-appdata", dir],
    { defaultWindowPos: true },
  );
}

if (import.meta.main) await runStandalone(testit);
