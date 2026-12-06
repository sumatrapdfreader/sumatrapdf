// Update EU Trusted List says it's on it: the button turns into a disabled
// "Updating... n/N" while the national lists download, then back (issue #6667).
// Downloads the real lists into a throw-away app data dir: needs the network
// and takes a minute, so it isn't in the suites.

import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { cmdId, pollUntil, ROOT, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const SIGNED_PDF = join(ROOT, "tests", "issue-5581-data", "test_sign_PAdES_B-T.pdf");
const UPDATE_TIMEOUT_MS = 300_000;

type EutlButton = { enabled: number; label: string; raw: string };

function parseButton(raw: string): EutlButton | null {
  const m = /eutlEnabled=(\d) eutlLabel=(.*)$/.exec(raw);
  return m ? { enabled: +m[1]!, label: m[2]!, raw } : null;
}

export async function testit(): Promise<void> {
  if (IS_MAC) {
    console.log("SKIP ad-hoc-issue-6667: the EU Trusted List is Windows only");
    return;
  }
  const appdata = writeAppdata("ad-hoc-6667", "RestoreSession = false\nCheckForUpdates = false\n");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, SIGNED_PDF]);
  try {
    await client.waitForRenderIdle();
    sendCommandSync(frame, cmdId("CmdProperties"));
    const button = async () => {
      const res = await client.request(ControlCommand.TestDocumentProperties, ["buttons"]);
      return parseButton(String(res[1] ?? ""));
    };
    const before = await pollUntil(button, (b) => b !== null, { error: (b) => `no button (${b?.raw ?? "empty"})` });
    if (before!.enabled !== 1 || before!.label !== "Update EU Trusted List") {
      throw new Error(`ad-hoc-issue-6667: before the click: ${before!.raw}`);
    }

    const click = await client.request(ControlCommand.TestDocumentProperties, ["update-eutl"]);
    if (click[0] !== 0) {
      throw new Error(`ad-hoc-issue-6667: click: ${click[1]}`);
    }
    const busy = await button();
    if (!busy || busy.enabled !== 0 || !busy.label.startsWith("Updating...")) {
      throw new Error(`ad-hoc-issue-6667: right after the click: ${busy?.raw}`);
    }
    // a second click while it runs doesn't start another download
    const again = await client.request(ControlCommand.TestDocumentProperties, ["update-eutl"]);
    if (again[0] !== 1) {
      throw new Error(`ad-hoc-issue-6667: second click: ${again[1]}`);
    }

    const labels = new Set<string>([busy.label]);
    const after = await pollUntil(
      async () => {
        const b = await button();
        if (b) {
          labels.add(b.label);
        }
        return b;
      },
      (b) => b !== null && b.enabled === 1,
      { timeoutMs: UPDATE_TIMEOUT_MS, intervalMs: 200, error: (b) => `still updating (${b?.raw})` },
    );
    console.log(`labels seen: ${[...labels].join(" | ")}`);
    if (after!.label !== "Update EU Trusted List") {
      throw new Error(`ad-hoc-issue-6667: after the update: ${after!.raw}`);
    }
    if (![...labels].some((l) => /^Updating\.\.\. \d+\/\d+$/.test(l))) {
      throw new Error("ad-hoc-issue-6667: never showed how many lists it got");
    }
    console.log("PASS: Update EU Trusted List shows it's updating and how far it got (issue #6667)");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
