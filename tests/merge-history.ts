import { existsSync, renameSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_MAC } from "./host.ts";
import { EXE, makePdf, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";

function itemOrder(state: string) {
  const items = /items=(\S*)/.exec(state)?.[1];
  if (items === undefined) {
    throw new Error(`Merge PDF did not report its pages: ${state}`);
  }
  return items.replaceAll("s", "");
}

async function merge(client: ControlClient, action = "", arg = "", n = 0) {
  const [code, out] = await client.request(ControlCommand.TestMergePdf, [action, arg, n]);
  if (code !== 0) {
    throw new Error(`Merge PDF ${action || "state"} failed: ${out}`);
  }
  return String(out ?? "");
}

async function expectPages(client: ControlClient, expected: string) {
  return pollUntil(
    () => merge(client),
    (state) => itemOrder(state) === expected,
    { error: (state) => `Expected ${expected}, got ${state}` },
  );
}

async function pressHistoryKey(client: ControlClient, redo: boolean) {
  const key = redo && !IS_MAC ? "Y" : "Z";
  if (USE_NG) {
    const [code, result] = await client.request(ControlCommand.TestToolWindow, [
      "input",
      "mergepdf",
      "key",
      key.charCodeAt(0),
      IS_MAC ? 16 | (redo ? 2 : 0) : 1,
    ]);
    if (code !== 0 || !String(result).includes("eaten=1")) {
      throw new Error(`Merge PDF did not handle the history key: ${result}`);
    }
    return;
  }
  await merge(client, "ctrlkey", "", key.charCodeAt(0));
}

export async function testit(): Promise<void> {
  const base = tmpPath("merge-history-base.pdf");
  const imported = tmpPath("merge-history-imported.pdf");
  const movedFile = tmpPath("merge-history-imported-moved.pdf");
  const output = tmpPath("merge-history-saved.pdf");
  writeFileSync(base, makePdf(3, 500, 0, 0));
  writeFileSync(imported, makePdf(2, 550, 0, 0));
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await merge(client, "open");
      await expectPages(client, "0:1,0:2,0:3");
      if (USE_NG) {
        await pollUntil(
          async () => String((await client.request(ControlCommand.TestToolWindow, ["layout", "mergepdf"]))[1] ?? ""),
          (layout) => layout.includes("hit rect"),
        );
      }

      await merge(client, "add", imported, 3);
      await expectPages(client, "0:1,0:2,0:3,1:1,1:2");
      await pressHistoryKey(client, false);
      const undoneAdd = await expectPages(client, "0:1,0:2,0:3");
      if (!undoneAdd.includes("legend=0/0")) {
        throw new Error(`The undone source still appears in the legend: ${undoneAdd}`);
      }
      // The history keeps the source available for redo, but saving the
      // current selection must not reopen that source.
      renameSync(imported, movedFile);
      const saved = await merge(client, "saveselected", output);
      if (!saved.includes("saved=1") || !existsSync(output)) {
        throw new Error(`Saving after undo depended on the removed source: ${saved}`);
      }
      renameSync(movedFile, imported);
      await pressHistoryKey(client, true);
      await expectPages(client, "0:1,0:2,0:3,1:1,1:2");

      await merge(client, "move", "0,4", 5);
      await expectPages(client, "0:2,0:3,1:1,0:1,1:2");
      await merge(client, "rotate", "3", 90);
      await expectPages(client, "0:2,0:3,1:1,0:1@90,1:2");
      await merge(client, "remove", "0");
      const beforeCut = "0:2r,0:3,1:1,0:1@90,1:2";
      await expectPages(client, beforeCut);

      await merge(client, "undo");
      await expectPages(client, "0:2,0:3,1:1,0:1@90,1:2");
      await merge(client, "restore", "0");
      await merge(client, "redo");
      await expectPages(client, beforeCut);

      await merge(client, "cut", "1,4");
      const afterCut = "0:2r,1:1,0:1@90";
      await expectPages(client, afterCut);
      await merge(client, "paste", "2");
      await expectPages(client, "0:2r,1:1,0:1@90,0:3,1:2");
      await merge(client, "undo");
      await expectPages(client, afterCut);
      await merge(client, "undo");
      const restored = await expectPages(client, beforeCut);
      if (!restored.includes("0:3s") || !restored.includes("1:2s")) {
        throw new Error(`Undo did not restore the selection: ${restored}`);
      }
      await merge(client, "redo");
      await expectPages(client, afterCut);

      await merge(client, "cut", "0,1,2");
      await expectPages(client, "");
      await pressHistoryKey(client, false);
      await expectPages(client, afterCut);
      await merge(client, "rotate", "1", -90);
      const newBranch = "0:2r,1:1@270,0:1@90";
      await expectPages(client, newBranch);
      await merge(client, "redo");
      await expectPages(client, newBranch);
    },
    [base],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
