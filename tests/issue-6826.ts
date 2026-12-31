import assert from "node:assert/strict";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand as C } from "./control.ts";
import { cmdId, makeBlankPdf, makeMinimalPdf, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import {
  killAndWait,
  launchControlled,
  paletteSetText,
  paletteState,
  sendCommand,
  sendCommandSync,
  waitForExit,
  waitForPalette,
} from "./win-automation.ts";
import { getWindowText, postMessage, VK_RETURN, WM_KEYDOWN } from "./winapi.ts";

function settings(tabs: boolean, full: boolean, metadata: boolean) {
  return `UiLanguage = en
NoHomeTab = true
UseTabs = ${tabs}
ReuseInstance = false
CheckForUpdates = false
RestoreSession = true
RememberOpenedFiles = true
ShowCaption = true
FullPathInTitle = ${full}
UseDocumentTitle = ${metadata}
`;
}

// TestTabWidths reads the actual tab control, including its cached labels.
async function check(client: ControlClient, frame: number, title: string, labels: string[]) {
  const expected = [title + " - SumatraPDF", ...labels];
  const actual = await pollUntil(
    async () => {
      const raw = labels.length ? String((await client.request(C.TestTabWidths, []))[1]) : "";
      return [getWindowText(frame), ...Array.from(raw.matchAll(/^dx=\d+ text=(.*)$/gm), (m) => m[1])];
    },
    (names) => names.length === expected.length && names.every((name, i) => name === expected[i]),
    { timeoutMs: 5000, error: (last) => `expected ${JSON.stringify(expected)}, got ${JSON.stringify(last)}` },
  );
  assert.deepEqual(actual, expected);
}

async function live(tabs: boolean) {
  const dir = writeAppdata("issue-6826-live", settings(tabs, false, false));
  const paper = join(dir, "paper.pdf");
  const other = join(dir, "other.pdf");
  writeFileSync(paper, makeMinimalPdf("  A   study  "));
  writeFileSync(other, makeBlankPdf(), "latin1");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, ...(tabs ? [other, paper] : [paper])]);
  try {
    await client.waitForRenderIdle();
    await check(client, frame, "paper.pdf - [A study]", tabs ? ["other.pdf", "paper.pdf"] : []);
    writeFileSync(join(dir, "SumatraPDF-settings.txt"), settings(tabs, true, false));
    await check(client, frame, paper + " - [A study]", tabs ? [other, paper] : []);
    // The in-app setting editor changes the live preference before reloading.
    await client.request(C.TestSetSetting, ["UseDocumentTitle", "true"]);
    await check(client, frame, "A study", tabs ? [other, "A study"] : []);
    if (tabs) {
      await client.request(C.TestSetSetting, ["FullPathInTitle", "false"]);
      await check(client, frame, "A study", ["other.pdf", "A study"]);
      sendCommandSync(frame, cmdId("CmdNextTab"));
      await check(client, frame, "other.pdf", ["other.pdf", "A study"]);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

async function duplicate() {
  const dir = writeAppdata("issue-6826-session", settings(true, false, true));
  const paper = join(dir, "paper.pdf");
  writeFileSync(paper, makeMinimalPdf("Study"));
  for (const restore of [false, true]) {
    const { proc, client, frame } = await launchControlled(["-appdata", dir, ...(restore ? [] : [paper])], {
      saveSettings: true,
    });
    try {
      const rename = async (name: string) => {
        await client.request(C.TestDocumentText, [name]);
        sendCommandSync(frame, cmdId("CmdRenameTab"));
      };
      if (restore) await client.waitForSessionRestored();
      await client.waitForRenderIdle();
      if (!restore) {
        await rename("Reading");
        await check(client, frame, "Reading", ["Reading"]);
        sendCommandSync(frame, cmdId("CmdDuplicateInNewTab"));
        await check(client, frame, "Study", ["Reading", "Study"]);
        await rename("Bibliography");
      }
      await check(client, frame, "Bibliography", ["Reading", "Bibliography"]);
      if (restore) {
        await rename("   ");
        await check(client, frame, "Study", ["Reading", "Study"]);
        sendCommand(frame, cmdId("CmdNavigateTabs"));
        const handles = await waitForPalette(client, frame);
        await paletteSetText(client, handles, "@Reading");
        await pollUntil(
          () => paletteState(client),
          (s) => s.items === 1 && s.selText === "Reading",
          {
            error: (s) => "expected only the renamed tab in Navigate Tabs, got " + s.raw,
          },
        );
        postMessage(handles.palette, WM_KEYDOWN, VK_RETURN, 0);
        await check(client, frame, "Reading", ["Reading", "Study"]);
      }
      await client.request(C.TestInvokeCommand, ["WM_CLOSE"]);
      assert.ok(await waitForExit(proc));
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
}

export async function testit(): Promise<void> {
  await live(true);
  await live(false);
  await duplicate();
}

if (import.meta.main) await runStandalone(testit);
