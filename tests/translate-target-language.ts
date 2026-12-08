// The target language and the Claude Code translation model are user settings:
// the Advanced Settings dialog shows them when the settings file sets them.
import { rmSync } from "node:fs";
import { cmdId, runStandalone, writeAppdata } from "./util.ts";
import { ControlCommand } from "./control.ts";
import { sleep } from "./winapi.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

export async function testit(): Promise<void> {
  const appdata = writeAppdata(
    "translate-target-language",
    "TranslateToLang = Korean\nTranslateClaudeModel = sonnet\n",
  );
  const { proc, client, frame } = await launchControlled(["-appdata", appdata]);
  try {
    sendCommandSync(frame, cmdId("CmdAdvancedSettings"));
    const deadline = Date.now() + 8000;
    let out = "";
    while (Date.now() < deadline) {
      const res = await client.request(ControlCommand.TestAdvSettingsRows, ["nondefault"]);
      out = String(res[1] ?? "");
      if (res[0] === 0) break;
      if (res[0] !== 2) throw new Error(`translate-target-language: ${out.trim()}`);
      await sleep(50);
    }
    for (const name of ["TranslateToLang", "TranslateClaudeModel"]) {
      if (!out.includes(name)) throw new Error(`Advanced Settings does not show ${name}:\n${out.trim()}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
    rmSync(appdata, { recursive: true, force: true });
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
