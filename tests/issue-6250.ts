// #6250: with EscToExit on, Esc in presentation / fullscreen mode leaves that
// mode first; only the next Esc closes the window.

import { copyFileSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control";
import { IS_MAC } from "./host";
import { pollUntil, ROOT, runStandalone, tmpPath, writeAppdata } from "./util";
import { getFocusedHwnd, isWindowVisible, postMessage, WM_KEYDOWN } from "./winapi";
import { killAndWait, launchControlled, waitForExit } from "./win-automation";

const VK_ESCAPE = 0x1b;
const SRC_PDF = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");

type Mode = { presentation: boolean; fullscreen: boolean };

// action "presentation" / "fullscreen" toggles that mode, "get" only reports
async function displayMode(client: ControlClient, action: string): Promise<Mode> {
  const res = await client.request(ControlCommand.TestDisplayMode, [action]);
  const raw = String(res[1] ?? "");
  const m = /presentation=(\d) fullscreen=(\d)/.exec(raw);
  if (res[0] !== 0 || !m) {
    throw new Error(`issue-6250: TestDisplayMode ${action} failed: ${raw}`);
  }
  return { presentation: m[1] === "1", fullscreen: m[2] === "1" };
}

// On mac the frame is a sentinel and the key goes through TestInput.
function pressKey(frame: number, key: number): void {
  postMessage(IS_MAC ? frame : getFocusedHwnd(frame), WM_KEYDOWN, key, 0);
}

async function windowOpen(client: ControlClient, frame: number): Promise<boolean> {
  if (!IS_MAC) {
    return isWindowVisible(frame);
  }
  try {
    await client.request(ControlCommand.Ping, []);
    return true;
  } catch {
    return false;
  }
}

async function escLeavesMode(client: ControlClient, frame: number, action: string): Promise<void> {
  const on = await displayMode(client, action);
  if (!on.presentation && !on.fullscreen) {
    throw new Error(`issue-6250: could not enter ${action} mode`);
  }
  pressKey(frame, VK_ESCAPE);
  if (!(await windowOpen(client, frame))) {
    throw new Error(`issue-6250: Esc in ${action} mode closed the window`);
  }
  const off = await pollUntil(
    () => displayMode(client, "get"),
    (mode) => !mode.presentation && !mode.fullscreen,
    { error: `issue-6250: Esc did not leave ${action} mode` },
  );
  if (off.presentation || off.fullscreen) {
    throw new Error(`issue-6250: Esc did not leave ${action} mode`);
  }
}

// #6761: an explicit Esc shortcut takes precedence over leaving fullscreen.
async function checkEscShortcut(): Promise<void> {
  const dir = writeAppdata(
    "issue-6761",
    `EscToExit = false
Shortcuts [
  [
    Cmd = CmdExit
    Key = Esc
  ]
  [
    Cmd = CmdDefaultEsc
    Key = F8
  ]
]
`,
  );
  const { proc, client, frame } = await launchControlled(["-appdata", dir, SRC_PDF]);
  try {
    await client.waitForRenderIdle();
    if (!(await displayMode(client, "fullscreen")).fullscreen) {
      throw new Error("issue-6761: could not enter fullscreen");
    }
    pressKey(frame, 0x77); // F8 now has the usual Esc behavior
    await pollUntil(
      () => displayMode(client, "get"),
      (mode) => !mode.fullscreen,
      { error: "CmdDefaultEsc on F8 did not leave fullscreen" },
    );
    if (!(await displayMode(client, "fullscreen")).fullscreen) {
      throw new Error("issue-6761: could not re-enter fullscreen");
    }
    pressKey(frame, VK_ESCAPE);
    if (!(await waitForExit(proc)) || proc.exitCode !== 0) {
      throw new Error("issue-6761: Esc bound to CmdExit did not quit cleanly from fullscreen");
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const appData = tmpPath("issue-6250");
  rmSync(appData, { recursive: true, force: true });
  mkdirSync(appData, { recursive: true });
  const pdf = join(appData, "doc.pdf");
  copyFileSync(SRC_PDF, pdf);
  writeFileSync(
    join(appData, "SumatraPDF-settings.txt"),
    ["UiLanguage = en", "CheckForUpdates = false", "RestoreSession = false", "EscToExit = true", ""].join("\n"),
  );

  const { proc, client, frame } = await launchControlled(["-appdata", appData, pdf], { saveSettings: true });
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);

    await escLeavesMode(client, frame, "presentation");
    await escLeavesMode(client, frame, "fullscreen");

    // out of both modes, EscToExit still closes
    pressKey(frame, VK_ESCAPE);
    await pollUntil(
      () => windowOpen(client, frame),
      (visible) => !visible,
      {
        error: "issue-6250: EscToExit stopped working outside presentation / fullscreen",
      },
    );
  } finally {
    client.close();
    await killAndWait(proc);
  }
  await checkEscShortcut();
}

if (import.meta.main) {
  await runStandalone(testit);
}
