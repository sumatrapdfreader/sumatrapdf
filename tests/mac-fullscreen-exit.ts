// ng on macOS: the green button enters AppKit's full screen. There the title
// bar slides down over the window with the menu bar: the content must make
// room for it, so the green button and the tabs can both be clicked, and
// CmdToggleFullscreen (Ctrl+Cmd+F) must leave it. The title bar used to stay
// hidden, and the command toggled only the app's own full screen.
//
// Run: bun tests/mac-fullscreen-exit.ts [--no-build]

import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { ROOT, cmdId, runStandalone, USE_NG } from "./util.ts";
import { postMessage, sleep, WM_CLOSE } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommand, waitForExit } from "./win-automation.ts";

const name = "mac-fullscreen-exit";
const kState = 0;
const kToggleNative = 1;
const kReveal = 2;
const kHide = 3;
// AppKit animates into and out of full screen
const kAnimationMs = 1500;

async function nativeState(client: ControlClient, op: number): Promise<string> {
  return String((await client.request(ControlCommand.TestUiState, ["macfullscreen", op]))[1] ?? "");
}

async function appState(client: ControlClient): Promise<string> {
  const s = String((await client.request(ControlCommand.TestLayout, ["get"]))[1] ?? "");
  return /^window rect=.*$/m.exec(s)?.[0] ?? s.slice(0, 200);
}

function expect(what: string, ok: boolean, got: string): void {
  if (!ok) {
    throw new Error(`${name}: ${what}: ${got}`);
  }
}

export async function testit(): Promise<void> {
  if (!USE_NG || !IS_MAC) {
    console.log(`SKIP ${name}: ng on macOS only`);
    return;
  }
  const { proc, client, frame } = await launchControlled([join(ROOT, "ext", "a-zlib", "zlib.3.pdf")]);
  const toggle = async () => {
    sendCommand(frame, cmdId("CmdToggleFullscreen"));
    await sleep(kAnimationMs);
  };
  try {
    await client.waitForRenderIdle();
    const before = await appState(client);

    let app = "";
    for (const leaveRevealed of [false, true]) {
      await nativeState(client, kToggleNative);
      await sleep(kAnimationMs);
      let s = await nativeState(client, kState);
      expect("enters macOS full screen", s.startsWith("fullscreen=1 titleBarHidden=0"), s);
      // the bars are really down if the pointer happens to be at the top
      const pointerAtTop = !s.includes("titleBarAlpha=0 ");
      const atTop = (st: string) => pointerAtTop || st.includes("contentDy=0 tabHit=1");
      expect("the content is at the top", atTop(s), s);

      s = await nativeState(client, kReveal);
      const dy = Number(/contentDy=(-?\d+)/.exec(s)?.[1]);
      expect("the content makes room for the title bar", dy > 0 && s.includes("tabHit=1"), s);
      if (!leaveRevealed) {
        s = await nativeState(client, kHide);
        expect("the content goes back up", atTop(s), s);
      }

      await toggle();
      s = await nativeState(client, kState);
      expect("the command leaves macOS full screen", s.startsWith("fullscreen=0"), s);
      app = await appState(client);
      expect("the window is back as it was", app === before, `${app}, want ${before}`);
    }

    // the app's own full screen still works
    await toggle();
    app = await appState(client);
    expect("the command enters the app's full screen", app.includes("fullscreen=1"), app);
    await toggle();
    app = await appState(client);
    expect("the command leaves the app's full screen", app === before, `${app}, want ${before}`);

    await nativeState(client, kToggleNative);
    await sleep(kAnimationMs);
    postMessage(frame, WM_CLOSE, 0, 0);
    expect("closes in macOS full screen", await waitForExit(proc), "still running");
    expect("closes without a crash", proc.exitCode === 0, `exit ${proc.exitCode} ${proc.signalCode}`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
