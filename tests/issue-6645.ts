import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { ROOT, runStandalone, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, readMenuBarTree } from "./win-automation.ts";

export async function testit(): Promise<void> {
  const pdf = join(ROOT, "docs", "test", "zlib.3.pdf");
  const { proc, client, frame } = await launchControlled(["-view", "single page", pdf]);
  try {
    await client.waitForRenderIdle();
    await client.request(ControlCommand.TestInvokeCommand, ["CmdSelectAll"]);

    if (USE_NG) {
      const [, raw] = await client.request(ControlCommand.TestMainMenu, []);
      const rows = String(raw ?? "")
        .split("\n")
        .map((line) => line.split("\t"));
      const selection = rows.find(
        ([path, kind, , , , title]) => !path.includes(".") && kind === "S" && title === "Selection",
      );
      const item = rows.find(([path, , cmd]) => path.startsWith(`${selection?.[0]}.`) && cmd === "CmdShowSelectedText");
      if (item?.[3] === "0") return;
    } else {
      const menus = await readMenuBarTree(frame);
      const selection = menus.find((items) => items.some((item) => item.text === "Select Current Page"));
      const item = selection?.find((item) => item.text === "Show Selected Text");
      if (item && !item.disabled) return;
    }

    throw new Error("Show Selected Text is missing or disabled in the Selection menu after Select All");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
