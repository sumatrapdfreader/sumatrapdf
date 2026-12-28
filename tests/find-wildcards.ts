// Exercise the real Find worker and the independent match counter in both UIs.
import { strict as assert } from "node:assert";
import { ControlCommand } from "./control.ts";
import { pdf } from "./issue-6789.ts";
import { pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

async function check(floating: boolean) {
  const dir = writeAppdata("wildcards", "SearchUIFloating = " + floating);
  const doc = pdf("glob", ["cat Cat scatter c?t", "cart ct c*t", "coconut"]);
  const { proc, client } = await launchControlled(["-appdata", dir, doc]);
  try {
    await client.waitForRenderIdle();
    async function ui(action = "state") {
      const [code, text] = await client.request(ControlCommand.TestFindUiState, [action]);
      assert.equal(code, 0, String(text));
      return String(text).trim();
    }
    async function command(name: string) {
      const [code, msg] = await client.request(ControlCommand.TestInvokeCommand, [name]);
      assert.equal(code, 0, String(msg));
    }
    async function expect(term: string, count: number, index = 0) {
      await pollUntil(
        () => ui(),
        (s) =>
          s.endsWith("term=" + term) &&
          s.includes("matches=" + count + " ") &&
          s.includes("busy=0") &&
          s.includes("index=" + index + " "),
        { error: (s) => "expected " + term + " count " + count + " index " + index + ", got " + s },
      );
    }
    await ui("search:c?t");
    await expect("c?t", 1);
    await command("CmdFindToggleWildcards");
    await expect("c?t", 5);
    await command("CmdFindToggleMatchWholeWord");
    await expect("c?t", 4);
    await command("CmdFindToggleMatchCase");
    await expect("c?t", 3);
    await ui("search:c*t");
    await expect("c*t", 6);
    await command("CmdFindNext");
    await expect("c*t", 6, 1);
    await command("CmdFindPrev");
    await expect("c*t", 6);
    await ui("search:c?t C*t");
    await expect("c?t C*t", 1);
    await ui("search:**");
    await expect("**", 8);
    await ui("search:c\\*t");
    await expect("c\\*t", 1);
    await ui("search:c\\?t");
    await expect("c\\?t", 1);
    await command("CmdFindToggleWildcards");
    await ui("search:c*t");
    await expect("c*t", 1);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await check(false);
  await check(true);
}

if (import.meta.main) await runStandalone(testit);
