// #6778: the green button enters AppKit full screen, even on Home.
// Only the Space transitions require an unlocked Mac.
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { EXE, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { ngInput, waitForExit } from "./win-automation.ts";
import { VK_ESCAPE } from "./winapi.ts";

async function nativeState(client: ControlClient, op = 0): Promise<string> {
  const [code, state] = await client.request(ControlCommand.TestUiState, ["macfullscreen", op]);
  if (code !== 0) throw new Error(String(state));
  return String(state);
}

async function waitForMode(client: ControlClient, native: boolean, app = false) {
  // Wait for AppKit's completion notification and the existing menu to
  // update, without building a new one.
  return pollUntil(
    async () => {
      const state = await nativeState(client);
      const menu = String((await client.request(ControlCommand.TestMainMenu, ["installed"]))[1]);
      const item = menu
        .split("\n")
        .find((s) => s.includes("\tCmdToggleFullscreen\t"))
        ?.split("\t");
      const layout = String((await client.request(ControlCommand.TestLayout, []))[1]);
      const rect = /window rect=(\S+)/.exec(layout)?.[1];
      return { state, item, rect, appMode: /window .* fullscreen=(\d)/.exec(layout)?.[1] };
    },
    ({ state, item, appMode }) =>
      state.startsWith(native ? "fullscreen=1" : "fullscreen=0") &&
      item?.[3] === "0" &&
      item[5] === (native ? "Exit Full Screen" : "Fullscreen") &&
      appMode === (app ? "1" : "0"),
    { error: (last) => `expected native=${native} app=${app}, got ${JSON.stringify(last)}` },
  );
}

// macOS can ignore a second toggle just after the completion notification.
// Space the requests at least 1.5 s apart, even with reduced motion (#6780).
async function waitForTransition(client: ControlClient, native: boolean) {
  const start = performance.now();
  const mode = await waitForMode(client, native);
  await Bun.sleep(Math.max(250, 1500 - (performance.now() - start)));
  return mode;
}

async function enterNative(client: ControlClient) {
  await nativeState(client, 1);
  return waitForTransition(client, true);
}

// Exercise the two endpoints without moving the system pointer.
async function checkReveal(client: ControlClient, shown: boolean) {
  const s = await nativeState(client, shown ? 2 : 3);
  const dy = Number(/contentDy=(-?\d+)/.exec(s)?.[1]);
  if (!s.includes("titleBarHidden=0") || !(shown ? dy > 0 : dy === 0) || !s.includes("bottom=0")) {
    throw new Error(`title bar shown=${shown}: ${s}`);
  }
  if (!s.includes("tabHit=1")) throw new Error(`first tab is covered: ${s}`);
}

export async function testit(): Promise<void> {
  if (!IS_MAC) return;
  const dir = writeAppdata("mac-native-fullscreen", "UiLanguage = en\nEscToExit = true\nRestoreSession = false");
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      const before = await waitForMode(client, false);
      // #6780: closing an unrelated borderless window must not throw.
      await nativeState(client, 4);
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
        const { state } = await enterNative(client);
        if (state.includes("tracking=1")) {
          // A helper closing must leave the main window's tracker intact.
          await nativeState(client, 4);
          await checkReveal(client, true);
          if (key !== "menu") await checkReveal(client, false);
        } else if (!state.includes("titleBarHidden=1")) {
          throw new Error(`title bar fallback failed: ${state}`);
        }
        if (key === "shortcut") {
          await ngInput(client, ["key", 0x46, 1 | 16]); // Control+Command+F
        } else if (key === "escape") {
          await ngInput(client, ["key", VK_ESCAPE, 0]);
        } else {
          await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleFullscreen"]);
        }
        const after = await waitForTransition(client, false);
        if (!before.rect || after.rect !== before.rect) throw new Error(`${key}: ${before.rect} became ${after.rect}`);
      }
      await enterNative(client);
      await client.request(ControlCommand.TestInvokeCommand, ["WM_CLOSE"]);
      if (!(await waitForExit(proc)) || proc.exitCode !== 0) {
        throw new Error(`closing in native fullscreen failed: ${proc.exitCode} ${proc.signalCode}`);
      }
    },
    ["-appdata", dir],
    { defaultWindowPos: true },
  );
}

if (import.meta.main) await runStandalone(testit);
