// Update EU Trusted List says it's on it: the button turns into a disabled
// "Updating... n/N" while the national lists download, with a Cancel link next
// to it, then back (issue #6667). Canceling leaves no list behind.
// Downloads the real lists into a throw-away app data dir: needs the network
// and takes a minute, so it isn't in the suites.

import { existsSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { cmdId, pollUntil, ROOT, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

const SIGNED_PDF = join(ROOT, "tests", "issue-5581-data", "test_sign_PAdES_B-T.pdf");
const UPDATE_TIMEOUT_MS = 300_000;
// a canceled update stops between 32 KB chunks
const CANCEL_TIMEOUT_MS = 30_000;
const IDLE_LABEL = "Update EU Trusted List";

type EutlButton = { enabled: number; cancel: number; label: string; raw: string };

function parseButton(raw: string): EutlButton | null {
  const m = /eutlEnabled=(\d) eutlCancel=(\d) eutlLabel=(.*)$/.exec(raw);
  return m ? { enabled: +m[1]!, cancel: +m[2]!, label: m[3]!, raw } : null;
}

function fail(msg: string): never {
  throw new Error(`ad-hoc-issue-6667: ${msg}`);
}

export async function testit(): Promise<void> {
  if (IS_MAC) {
    console.log("SKIP ad-hoc-issue-6667: the EU Trusted List is Windows only");
    return;
  }
  const appdata = writeAppdata("ad-hoc-6667", "RestoreSession = false\nCheckForUpdates = false\n");
  const cachePath = join(appdata, "eutl-services.txt");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, SIGNED_PDF]);
  try {
    await client.waitForRenderIdle();
    sendCommandSync(frame, cmdId("CmdProperties"));
    const button = async () => {
      const res = await client.request(ControlCommand.TestDocumentProperties, ["buttons"]);
      return parseButton(String(res[1] ?? ""));
    };
    const props = async (action: string) => client.request(ControlCommand.TestDocumentProperties, [action]);
    const isIdle = (b: EutlButton | null) => b !== null && b.enabled === 1 && b.cancel === 0 && b.label === IDLE_LABEL;

    const before = await pollUntil(button, (b) => b !== null, { error: (b) => `no button (${b?.raw ?? "empty"})` });
    if (!isIdle(before)) {
      fail(`before the click: ${before!.raw}`);
    }

    // cancel part way: the button comes back and no list is written
    if ((await props("update-eutl"))[0] !== 0) {
      fail("first click");
    }
    const partway = await pollUntil(button, (b) => b !== null && /^Updating\.\.\. [2-9]\d*\/\d+$/.test(b.label), {
      timeoutMs: UPDATE_TIMEOUT_MS,
      intervalMs: 100,
      error: (b) => `never got 2 lists in (${b?.raw})`,
    });
    if (partway!.enabled !== 0 || partway!.cancel !== 1) {
      fail(`while updating: ${partway!.raw}`);
    }
    if ((await props("cancel-eutl"))[0] !== 0) {
      fail("cancel click");
    }
    const canceling = await button();
    console.log(`after cancel: ${canceling?.raw}`);
    if (canceling!.cancel !== 0 || canceling!.enabled !== 0) {
      fail(`right after cancel: ${canceling!.raw}`);
    }
    await pollUntil(button, isIdle, {
      timeoutMs: CANCEL_TIMEOUT_MS,
      intervalMs: 100,
      error: (b) => `cancel didn't stop it (${b?.raw})`,
    });
    if (existsSync(cachePath)) {
      fail("a canceled update wrote the list");
    }
    console.log("PASS: cancel stops the update and leaves no list");

    // a full update: disabled, counting, then back
    if ((await props("update-eutl"))[0] !== 0) {
      fail("second click");
    }
    const busy = await button();
    if (!busy || busy.enabled !== 0 || busy.cancel !== 1 || !busy.label.startsWith("Updating...")) {
      fail(`right after the click: ${busy?.raw}`);
    }
    // a second click while it runs doesn't start another download
    if ((await props("update-eutl"))[0] !== 1) {
      fail("a click while updating wasn't refused");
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
    if (!isIdle(after)) {
      fail(`after the update: ${after!.raw}`);
    }
    if (![...labels].some((l) => /^Updating\.\.\. \d+\/\d+$/.test(l))) {
      fail("never showed how many lists it got");
    }
    if (!existsSync(cachePath)) {
      fail("the update wrote no list");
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
