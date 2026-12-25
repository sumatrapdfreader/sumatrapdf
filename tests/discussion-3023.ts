// DefaultFacingStepOne: documents opened for the first time have Step One Page
// on. A document with remembered state keeps its own choice.
// https://github.com/sumatrapdfreader/sumatrapdf/discussions/3023
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { makePdf, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

async function expectPages(client: ControlClient, what: string, want: string): Promise<void> {
  await pollUntil(
    async () => String((await client.request(ControlCommand.TestDisplayMode, ["pages"]))[1] ?? "").trim(),
    (got) => got === `OK ${want}`,
    { error: (got) => `discussion-3023: ${what}: got "${got}", want "${want}"` },
  );
}

// opens a 5-page document and checks the pages shown before and after Next Page
async function check(what: string, settings: string, first: string, next: string, fileState = ""): Promise<void> {
  const dir = writeAppdata("discussion-3023", "");
  const pdf = join(dir, "a.pdf");
  writeFileSync(pdf, makePdf(5, 612, 0, 0), "latin1");
  const states = fileState ? `FileStates [\n[\nFilePath = ${pdf}\nPageNo = 1\n${fileState}\n]\n]\n` : "";
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    `UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\n${settings}\n${states}`,
  );
  const { proc, client } = await launchControlled(["-appdata", dir, pdf]);
  try {
    await client.waitForRenderIdle();
    await expectPages(client, what, first);
    await client.request(ControlCommand.TestInvokeCommand, ["CmdGoToNextPage"]);
    await expectPages(client, `${what}, next page`, next);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const facing = "DefaultDisplayMode = facing\nDefaultZoom = fit page";
  const stepOne = `${facing}\nDefaultFacingStepOne = true`;
  const stepOff = ["mode=facing step=0 current=1 shown=1,2", "mode=facing step=0 current=3 shown=3,4"] as const;
  const stepOn = ["mode=facing step=1 current=1 shown=1,2", "mode=facing step=1 current=2 shown=2,3"] as const;

  await check("off by default", facing, ...stepOff);
  await check("new document", stepOne, ...stepOn);
  const remembered = "DisplayMode = facing\nZoom = fit page";
  await check("remembered as off", stepOne, ...stepOff, `${remembered}\nFacingStepOne = false`);
  await check("remembered as on", facing, ...stepOn, `${remembered}\nFacingStepOne = true`);
  await check(
    "state not remembered",
    `${stepOne}\nRememberStatePerDocument = false`,
    ...stepOn,
    "UseDefaultState = true",
  );
}

if (import.meta.main) await runStandalone(testit);
