import { writeFileSync } from "node:fs";
import { ControlCommand, type ControlClient } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, SLOW_BUILD_FACTOR, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { sendCopyDataWTimeout } from "./winapi.ts";

const kDdeExecute = 0x44646557;

function makePdf(): string {
  const pages = Array.from({ length: 10 }, (_, i) => `${i + 3} 0 R`);
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count ${pages.length} /Kids [${pages.join(" ")}] >>`,
    ...pages.map((_, i) => {
      const annots = i === pages.length - 1 ? ` /Annots [${pages.length + 3} 0 R]` : "";
      return `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792]${annots} >>`;
    }),
    "<< /Type /Annot /Subtype /Text /Rect [72 700 92 720] /Contents (Note on the last page) >>",
  ]);
}

async function annotationWindow(client: ControlClient): Promise<string> {
  const [code, state] = await client.request(ControlCommand.TestAnnotFilter, []);
  if (code !== 0) throw new Error(`Could not read the annotation window: ${state}`);
  return String(state);
}

async function checkPdf(path: string, appdata: string, nextPdf?: string): Promise<void> {
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, "-view", "single page", path]);
  try {
    await client.waitForRenderIdle();
    if (nextPdf) {
      await pollUntil(
        () => annotationWindow(client),
        (state) => /floatVisible=1\b.*\bnAll=1\b/.test(state),
        {
          error: (state) => `Find Annotation did not open with the note on the last page: ${state}`,
        },
      );
      const markup = String((await client.request(ControlCommand.TestMarkupAnnots, []))[1]);
      if (!markup.includes("editToolbar=0")) throw new Error(`Auto-opening annotations enabled Edit PDF: ${markup}`);
      const opened = USE_NG
        ? (await client.request(ControlCommand.TestOpenFiles, [nextPdf]))[0] === 0
        : sendCopyDataWTimeout(frame, kDdeExecute, `[Open("${nextPdf}", 0, 1, 0)]`, 8000 * SLOW_BUILD_FACTOR);
      if (!opened) {
        throw new Error("Could not open the link-only PDF");
      }
      await pollUntil(
        async () => String((await client.request(ControlCommand.TestCurrentTab, []))[1] ?? ""),
        (state) => state.includes("issue-6644-link-only.pdf page=1"),
        { error: (state) => `Link-only PDF did not load: ${state}` },
      );
      await client.waitForRenderIdle();
    }
    // The automatic check runs in the background after the PDF is loaded.
    await Bun.sleep(300);
    const state = await annotationWindow(client);
    if (!state.includes("floatVisible=0")) throw new Error(`Find Annotation opened unexpectedly: ${state}`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const annotated = tmpPath("issue-6644-annotated.pdf");
  writeFileSync(annotated, makePdf());
  const linkOnly = tmpPath("issue-6644-link-only.pdf");
  writeFileSync(
    linkOnly,
    assemblePdf([
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [4 0 R] >>",
      "<< /Type /Annot /Subtype /Link /Rect [72 700 92 720] /Dest [3 0 R /Fit] >>",
    ]),
  );

  const common = "RestoreSession = false\nCheckForUpdates = false\n";
  const enabled = writeAppdata("issue-6644-enabled", common + "ShowAnnotationWindowOnOpen = true\n");
  const defaults = writeAppdata("issue-6644-default", common);
  await checkPdf(annotated, enabled, linkOnly);
  await checkPdf(annotated, defaults);
}

if (import.meta.main) {
  await runStandalone(testit);
}
