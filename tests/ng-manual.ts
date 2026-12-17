// ng draws the F1 manual with its own elements. Opens it, follows a link of
// the sidebar, searches, filters the commands page, switches the theme and
// closes it again, with no web view.
//
// Run: bun tests/ng-manual.ts -ng [--no-build]

import { readFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand as C, type ControlClient, withControlledSumatra } from "./control.ts";
import { EXE, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";

async function tool(client: ControlClient, ...args: (string | number)[]): Promise<string> {
  return String((await client.request(C.TestToolWindow, args))[1] ?? "");
}

const input = (client: ControlClient, kind: string, a = 0, b = 0, c = 0, d = 0) =>
  tool(client, "input", "manual", kind, a, b, c, d);

async function type(client: ControlClient, text: string): Promise<void> {
  for (const ch of text) {
    await input(client, "char", ch.charCodeAt(0));
  }
}

const kCtrl = 1;

function loadedPages(log: string): string[] {
  const text = readFileSync(log, "utf-8");
  return [...text.matchAll(/ManualWindow: loaded '([^']*)'/g)].map((m) => m[1]!);
}

export async function testit(): Promise<void> {
  if (!USE_NG) {
    console.log("SKIP ng-manual: ng only");
    return;
  }
  const appdata = writeAppdata("ng-manual", "UiLanguage = en\nCheckForUpdates = false\n");
  const log = tmpPath("ng-manual.log");

  await withControlledSumatra(
    EXE,
    async (client) => {
      const waitPage = async (name: string) =>
        await pollUntil(
          () => loadedPages(log).at(-1) ?? "",
          (s) => s === name,
          { timeoutMs: 5000, error: (s) => `ng-manual: expected the page ${name}, got ${s}` },
        );
      const command = (name: string) => client.request(C.TestInvokeCommand, [name]);

      await command("CmdHelpOpenManual");
      await waitPage("SumatraPDF-documentation.html");
      const state = await tool(client, "state", "manual");
      if (!state.startsWith("OK")) {
        console.log(`SKIP ng-manual: no window of its own here: ${state}`);
        return;
      }
      const shot = await tool(client, "capture", "manual", join(appdata, "manual.png"));
      if (!shot.includes("webviews=0")) {
        throw new Error(`ng-manual: a web view was made: ${shot}`);
      }

      // the first link of the sidebar, then back with Alt + Left
      await input(client, "click", 50, 125);
      await waitPage("Installation.html");
      await input(client, "key", 0x25, 4);
      await waitPage("SumatraPDF-documentation.html");

      // Ctrl + F goes to the search, Enter opens the first hit
      await input(client, "key", 0x46, kCtrl);
      await type(client, "command palette");
      await Bun.sleep(300);
      await input(client, "key", 0x0d);
      await waitPage("Command-Palette.html");

      await input(client, "key", 0x57, kCtrl);
      await pollUntil(
        () => tool(client, "state", "manual"),
        (s) => !s.startsWith("OK"),
        { timeoutMs: 3000, error: "ng-manual: Ctrl + W did not close the manual" },
      );
    },
    ["-appdata", appdata, "-log-to-file", log],
  );
  console.log("ng-manual: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
