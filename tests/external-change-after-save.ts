// After saving annotations the app reloads the document itself and skips the file
// watcher's report of its own save. A change another program makes right after
// the save must not be skipped with it.
//
// Run: bun tests/external-change-after-save.ts [--no-build] [-ng]

import { mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { sleep } from "./winapi.ts";

const name = "external-change-after-save";
const kComboFlag = 1 << 17;

// the page count tells the versions of the file apart; the combo box on the
// first page is there to make an unsaved change with
function makePdf(nPages: number): string {
  const kids = Array.from({ length: nPages }, (_, i) => `${i + 4} 0 R`);
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [3 0 R] /DA (/Helv 0 Tf 0 g) >> >>",
    `<< /Type /Pages /Count ${nPages} /Kids [${kids.join(" ")}] >>`,
    `<< /Type /Annot /Subtype /Widget /FT /Ch /Ff ${kComboFlag} /T (Choice) /Opt [(A) (B)] ` +
      "/V (A) /I [0] /Rect [100 600 300 630] /F 4 /DA (/Helv 12 Tf 0 g) /P 4 0 R >>",
    ...kids.map((_, i) => {
      const annots = i === 0 ? " /Annots [3 0 R]" : "";
      return `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792]${annots} >>`;
    }),
  ]);
}

async function waitForPages(client: ControlClient, what: string, nPages: number): Promise<void> {
  await pollUntil(
    async () => String((await client.request(ControlCommand.TestPageInfo, []))[1] ?? ""),
    (s) => new RegExp(`pages=${nPages}\\b`).test(s),
    { error: (s) => `${name}: ${what}: expected ${nPages} pages:\n${s}`, timeoutMs: 6000 * SLOW_BUILD_FACTOR },
  );
}

async function save(client: ControlClient, pdf: string, choice: string): Promise<void> {
  const before = readFileSync(pdf, "latin1");
  const res = await client.request(ControlCommand.TestSetFormChoice, [1, 0, choice]);
  if (res[0] !== 0) {
    throw new Error(`${name}: TestSetFormChoice: ${res[1]}`);
  }
  await client.request(ControlCommand.TestInvokeCommand, ["CmdSaveAnnotations"]);
  await pollUntil(
    () => readFileSync(pdf, "latin1"),
    (s) => s !== before && s.trimEnd().endsWith("%%EOF"),
    { error: `${name}: the save didn't change the file` },
  );
  await client.waitForRenderIdle();
}

export async function testit(): Promise<void> {
  const dir = tmpPath(name);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "form.pdf");
  const logPath = join(dir, "app.log");
  writeFileSync(pdf, makePdf(2), "latin1");

  const { proc, client } = await launchControlled(["-log-to-file", logPath, pdf]);
  const autoReloads = () => (readFileSync(logPath, "utf8").match(/ReloadDocument: .*auto refresh: 1/g) ?? []).length;
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);

    // our own save is still skipped: no second reload
    const nBefore = autoReloads();
    await save(client, pdf, "B");
    await sleep(2000);
    const n = autoReloads() - nBefore;
    if (n !== 0) {
      throw new Error(`${name}: our own save was reloaded again (${n} times)`);
    }

    await save(client, pdf, "A");
    writeFileSync(pdf, makePdf(3), "latin1");
    await waitForPages(client, "changed right after a save", 3);

    // and the next one, with nothing left to skip
    writeFileSync(pdf, makePdf(4), "latin1");
    await waitForPages(client, "changed again", 4);
    // or the check of our own save proves nothing
    if (autoReloads() === nBefore) {
      throw new Error(`${name}: auto-reloads aren't in the log`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
