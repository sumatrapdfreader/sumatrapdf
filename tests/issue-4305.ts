// Issue #4305: the Annotations window as a reading companion.
// - a highlight with no comment shows the text it marks, in quotes
// - AnnotationsWindowFollowPage scrolls the list to the page being read
import { writeFileSync } from "node:fs";
import { ControlCommand, type ControlClient } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

const kPages = 40;
// the note on page 5 has a comment; its row shows that, not the marked text
const kNotePage = 5;

// a page per word, "Alpha 1" ... with a highlight over it (no /Contents)
function makePdf(): string {
  const nPerPage = 3; // page, content stream, highlight
  const pageRef = (i: number) => 4 + i * nPerPage;
  const kids = Array.from({ length: kPages }, (_, i) => `${pageRef(i)} 0 R`);
  const objects = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count ${kPages} /Kids [${kids.join(" ")}] >>`,
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
  ];
  for (let i = 0; i < kPages; i++) {
    const n = pageRef(i);
    const stream = `BT /F1 24 Tf 72 700 Td (Alpha ${i + 1}) Tj ET`;
    objects.push(
      `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> ` +
        `/Contents ${n + 1} 0 R /Annots [${n + 2} 0 R] >>`,
    );
    objects.push(`<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`);
    const contents = i + 1 === kNotePage ? " /Contents (my own note)" : "";
    objects.push(
      `<< /Type /Annot /Subtype /Highlight /Rect [70 690 220 728] ` +
        `/QuadPoints [70 728 220 728 70 690 220 690] /C [1 1 0]${contents} >>`,
    );
  }
  return assemblePdf(objects);
}

async function annotState(client: ControlClient, ...args: (string | number)[]): Promise<string> {
  const [code, state] = await client.request(ControlCommand.TestAnnotFilter, args);
  if (code !== 0) throw new Error(`TestAnnotFilter ${args.join(" ")} failed: ${state}`);
  return String(state);
}

function topRow(state: string): number {
  const m = /\btopRow=(-?\d+)/.exec(state);
  if (!m) throw new Error(`no topRow in: ${state}`);
  return Number(m[1]);
}

async function goToPage(client: ControlClient, page: number): Promise<void> {
  const [code, res] = await client.request(ControlCommand.TestGoToLocation, [1, page]);
  if (code !== 0 || !String(res).includes(`page=${page}`)) {
    throw new Error(`could not go to page ${page}: ${res}`);
  }
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("issue-4305.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  const appdata = writeAppdata(
    "issue-4305",
    "RestoreSession = false\nCheckForUpdates = false\nShowAnnotationWindowOnOpen = true\n",
  );
  const { proc, client } = await launchControlled(["-appdata", appdata, "-view", "single page", pdf]);
  try {
    await client.waitForRenderIdle();
    let state = await pollUntil(
      () => annotState(client),
      (s) => new RegExp(`floatVisible=1\\b.*\\bnAll=${kPages}\\b`, "s").test(s),
      { error: (s) => `the Annotations window did not open with all ${kPages} highlights: ${s}` },
    );

    // rows show the marked text in quotes; the commented one its comment
    const rowText = /rowText=([^\n]*)/.exec(state)?.[1] ?? "";
    const rows = rowText.split("|");
    if (rows[0] !== '"Alpha 1"' || rows[1] !== '"Alpha 2"') {
      throw new Error(`highlight rows don't show their marked text: ${rowText}`);
    }
    if (rows[kNotePage - 1] !== "my own note") {
      throw new Error(`a highlight with a comment should show the comment: ${rowText}`);
    }

    // following is off by default: going to a page leaves the list alone
    if (!state.includes("follow=0")) throw new Error(`follow should default to off: ${state}`);
    await goToPage(client, 20);
    state = await annotState(client);
    if (topRow(state) !== 0) throw new Error(`list scrolled without follow: ${state}`);

    // turning it on scrolls to the current page right away
    state = await annotState(client, "follow");
    if (!state.includes("follow=1") || topRow(state) !== 19) {
      throw new Error(`turning follow on should scroll to page 20's row (19): ${state}`);
    }
    // and keeps up with page changes
    await goToPage(client, 10);
    state = await pollUntil(
      () => annotState(client),
      (s) => topRow(s) === 9,
      { error: (s) => `list did not follow to page 10's row (9): ${s}` },
    );

    // off again: page changes don't move the list
    state = await annotState(client, "follow");
    if (!state.includes("follow=0")) throw new Error(`follow did not turn off: ${state}`);
    await goToPage(client, 15);
    state = await annotState(client);
    if (topRow(state) !== 9) throw new Error(`list moved with follow off: ${state}`);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
