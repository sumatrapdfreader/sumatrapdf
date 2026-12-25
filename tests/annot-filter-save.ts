// Saving annotations reloads the PDF and frees the old engine. The Annotations
// list and the selection hold Annotation* into it, so they must be cleared first.
// Also covers the reload after another program changed the file.
//
// Run: bun tests/annot-filter-save.ts [--no-build] [-ng]
// Run against the ASan build to have a read of freed memory reported:
//   SUMATRA_TEST_EXE=out/dbg64_asan/SumatraPDF-static.exe bun tests/annot-filter-save.ts --no-build

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

const name = "annot-filter-save";
const kComboFlag = 1 << 17;

// a combo box to make an unsaved change with, and nNotes notes for the list
function makePdf(nNotes: number): string {
  const notes: string[] = [];
  let refs = "4 0 R";
  for (let i = 0; i < nNotes; i++) {
    const y = 20 + i * 25;
    notes.push(`<< /Type /Annot /Subtype /Text /Rect [20 ${y} 40 ${y + 20}] /T (kjk) /Contents (note ${i}) >>`);
    refs += ` ${i + 5} 0 R`;
  }
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [4 0 R] /DA (/Helv 0 Tf 0 g) >> >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [${refs}] >>`,
    `<< /Type /Annot /Subtype /Widget /FT /Ch /Ff ${kComboFlag} /T (Choice) /Opt [(A) (B)] ` +
      "/V (A) /I [0] /Rect [100 600 300 630] /F 4 /DA (/Helv 12 Tf 0 g) /P 3 0 R >>",
    ...notes,
  ]);
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "annots.pdf");
  writeFileSync(pdf, makePdf(10), "latin1");

  const { proc, client } = await launchControlled(["-view", "single page", "-zoom", "fit page", pdf]);
  const command = (cmd: string) => client.request(ControlCommand.TestInvokeCommand, [cmd]);
  const list = async (...args: string[]) => {
    const res = await client.request(ControlCommand.TestAnnotFilter, args);
    return String(res[1] ?? "");
  };
  const waitForList = (what: string, re: RegExp) =>
    pollUntil(
      () => list("paint"),
      (s) => re.test(s),
      { error: (s) => `${name}: ${what}: the list doesn't match ${re}:\n${s}`, timeoutMs: 10_000 * SLOW_BUILD_FACTOR },
    );
  const waitForState = (what: string, re: RegExp) =>
    pollUntil(
      async () => String((await client.request(ControlCommand.TestAnnotEditorLayout, []))[1] ?? ""),
      (s) => re.test(s),
      { error: (s) => `${name}: ${what}: the state doesn't match ${re}:\n${s}` },
    );
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    await command("CmdToggleEditPDF");
    await command("CmdFindAnnotation");
    await waitForList("open", /floatVisible=1[^]*nAll=10 /);

    for (let i = 0; i < 4; i++) {
      const what = `save ${i + 1}`;
      // every other save has a selected annotation
      if (i % 2 === 1) {
        // the first one is the combo box, which isn't in the list
        await command("CmdGoToNextAnnotation");
        await command("CmdGoToNextAnnotation");
        await waitForState(`${what}, select`, /annotType=/);
      }
      const before = readFileSync(pdf, "latin1");
      const res = await client.request(ControlCommand.TestSetFormChoice, [1, 0, i % 2 === 0 ? "B" : "A"]);
      if (res[0] !== 0) {
        throw new Error(`${name}: ${what}: TestSetFormChoice: ${res[1]}`);
      }
      await command("CmdSaveAnnotations");
      for (let k = 0; k < 3; k++) {
        await list("paint");
        await sleep(20);
      }
      await client.waitForRenderIdle();
      if (readFileSync(pdf, "latin1") === before) {
        throw new Error(`${name}: ${what}: the file didn't change`);
      }
      await waitForList(what, /nAll=10 /);
    }

    // another program writes the file: a reload in the background. The app skips
    // one change after a save, its own, so wait until it has seen that.
    await waitForState("after the saves", /ignoreReload=0/);
    writeFileSync(pdf, makePdf(12), "latin1");
    await waitForList("changed file", /nAll=12 /);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
