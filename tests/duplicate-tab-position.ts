// Duplicate Tab (CmdDuplicateInNewTab) puts the new tab right after its source,
// not at the end of the strip, and in the source's tab group (#6708).
//
// Run: bun tests/duplicate-tab-position.ts [-ng]

import { copyFileSync, mkdirSync, rmSync } from "node:fs";
import { join } from "node:path";
import { ControlClient, ControlCommand } from "./control.ts";
import { ROOT, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

const SRC_PDF = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");

// "Home a.pdf b.pdf:1 [b.pdf:1]": group after ':', the current tab in []
async function strip(client: ControlClient, args: (string | number)[] = [""]): Promise<string> {
  const res = await client.request(ControlCommand.TestStripGroups, args);
  if (res[0] !== 0) {
    throw new Error(`duplicate-tab-position: TestStripGroups: ${String(res[1] ?? "")}`);
  }
  const tabs: string[] = [];
  for (const line of String(res[1] ?? "").split("\n")) {
    const m = /^tab \d+ name=(.+) group=(\d+) hidden=\d current=(\d)$/.exec(line.trim());
    if (m) {
      const s = m[1]! + (m[2] !== "0" ? `:${m[2]}` : "");
      tabs.push(m[3] === "1" ? `[${s}]` : s);
    }
  }
  return tabs.join(" ");
}

// commands are posted: poll until the strip looks like `want`
async function waitFor(client: ControlClient, want: string, what: string): Promise<void> {
  const deadline = Date.now() + 8000 * SLOW_BUILD_FACTOR;
  let got = await strip(client);
  while (got !== want && Date.now() < deadline) {
    await sleep(50);
    got = await strip(client);
  }
  if (got !== want) {
    throw new Error(`duplicate-tab-position: ${what}: want '${want}', got '${got}'`);
  }
}

async function invoke(client: ControlClient, cmd: string): Promise<void> {
  const res = await client.request(ControlCommand.TestInvokeCommand, [cmd]);
  if (res[0] !== 0) {
    throw new Error(`duplicate-tab-position: ${cmd}: ${String(res[1] ?? "")}`);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath("duplicate-tab-position");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const docs = ["a", "b", "c"].map((n) => {
    const p = join(dir, `${n}.pdf`);
    copyFileSync(SRC_PDF, p);
    return p;
  });

  const { proc, client } = await launchControlled(docs);
  try {
    await client.waitForRenderIdle();
    await waitFor(client, "Home a.pdf b.pdf [c.pdf]", "opened");

    // a tab in the middle: the duplicate is next to it, not after c.pdf
    await strip(client, ["select", 1]);
    await invoke(client, "CmdDuplicateInNewTab");
    await waitFor(client, "Home a.pdf [a.pdf] b.pdf c.pdf", "duplicate a.pdf");
    await client.waitForRenderIdle();

    // a grouped tab: the duplicate joins the group
    await strip(client, ["select", 3]);
    await invoke(client, "CmdStripGroupNew");
    await waitFor(client, "Home a.pdf a.pdf [b.pdf:1] c.pdf", "new group");
    await invoke(client, "CmdDuplicateInNewTab");
    await waitFor(client, "Home a.pdf a.pdf b.pdf:1 [b.pdf:1] c.pdf", "duplicate grouped b.pdf");
    await client.waitForRenderIdle();

    // the last tab: the duplicate is still last
    await strip(client, ["select", 5]);
    await invoke(client, "CmdDuplicateInNewTab");
    await waitFor(client, "Home a.pdf a.pdf b.pdf:1 b.pdf:1 c.pdf [c.pdf]", "duplicate c.pdf");
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("duplicate-tab-position: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
