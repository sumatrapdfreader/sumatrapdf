// Next Annotation / Previous Annotation (CmdGoToNextAnnotation,
// CmdGoToPrevAnnotation) select the annotations in document order, across
// pages without any, wrap around at the ends, and start from the current page
// after the selected annotation was scrolled out of view (discussion #4199).
//
// Run: bun tests/annot-next-prev.ts [--no-build]

import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra, type ControlClient } from "./control.ts";
import { assemblePdf, EXE, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { sleep } from "./winapi.ts";

// annotations per page: "a" and "b" on page 2, "c" on page 4, none elsewhere
const PAGE_ANNOTS = [[], ["a", "b"], [], ["c"], []];

function makePdf(pageAnnots: string[][]): string {
  const nPages = pageAnnots.length;
  const pages: string[] = [];
  const annots: string[] = [];
  const firstAnnot = 3 + nPages;
  pageAnnots.forEach((names, i) => {
    const refs: string[] = [];
    names.forEach((name, j) => {
      refs.push(`${firstAnnot + annots.length} 0 R`);
      const y = 700 - j * 100;
      annots.push(
        `<< /Type /Annot /Subtype /Square /P ${3 + i} 0 R /Rect [72 ${y} 172 ${y + 50}] /C [1 0 0] /Contents (${name}) >>`,
      );
    });
    pages.push(`<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Annots [${refs.join(" ")}] >>`);
  });
  const kids = pages.map((_, i) => `${3 + i} 0 R`).join(" ");
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count ${nPages} /Kids [${kids}] >>`,
    ...pages,
    ...annots,
  ]);
}

async function selected(client: ControlClient): Promise<string> {
  const res = await client.request(ControlCommand.TestAnnotEditorLayout, [0, 0]);
  const raw = String(res[1] ?? "");
  if (res[0] !== 0) {
    throw new Error(`annot-next-prev: no annotation state: ${raw}`);
  }
  return / contents=(\S*)/.exec(raw)?.[1] ?? "";
}

async function expectState(client: ControlClient, what: string, name: string, page: number): Promise<void> {
  const deadline = Date.now() + 5_000 * SLOW_BUILD_FACTOR;
  for (;;) {
    const gotName = await selected(client);
    const gotPage = await currentPage(client);
    if (gotName === name && gotPage === page) {
      return;
    }
    if (Date.now() > deadline) {
      throw new Error(
        `annot-next-prev: ${what}: selected "${gotName}" on page ${gotPage}, expected "${name}" on page ${page}`,
      );
    }
    await sleep(40);
  }
}

async function currentPage(client: ControlClient): Promise<number> {
  const res = await client.request(ControlCommand.TestFavoriteNav, ["page", 0]);
  const m = /OK page=(\d+)/.exec(String(res[1] ?? ""));
  return m ? +m[1]! : 0;
}

export async function testit(): Promise<void> {
  const pdf = tmpPath("annot-next-prev.pdf");
  writeFileSync(pdf, makePdf(PAGE_ANNOTS), "latin1");
  const args = ["-view", "single page", "-zoom", "fit page"];
  const pdfArgs = [...args, pdf];
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      const run = async (cmd: string) => {
        await client.request(ControlCommand.TestInvokeCommand, [cmd]);
      };
      const step = async (cmd: string, name: string, page: number) => {
        await run(cmd);
        await expectState(client, `${cmd} to "${name}"`, name, page);
      };
      const next = "CmdGoToNextAnnotation";
      const prev = "CmdGoToPrevAnnotation";
      await expectState(client, "at start", "", 1);
      await step(next, "a", 2);
      await step(next, "b", 2);
      await step(next, "c", 4);
      await step(next, "a", 2); // wraps around
      await step(prev, "c", 4); // and back
      await step(prev, "b", 2);
      await step(prev, "a", 2);

      // scrolled away from the selected "a": continue from the page shown
      await run("CmdGoToLastPage");
      await expectState(client, "last page", "a", 5);
      await step(prev, "c", 4);
      await run("CmdGoToFirstPage");
      await expectState(client, "first page", "c", 1);
      await step(next, "a", 2);

      // faster than the page is shown: each press still moves by one
      await run(next);
      await run(next);
      await expectState(client, "two quick presses", "c", 4);
    },
    pdfArgs,
  );

  const none = tmpPath("annot-next-prev-none.pdf");
  writeFileSync(none, makePdf([[], []]), "latin1");
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await client.request(ControlCommand.TestInvokeCommand, ["CmdGoToNextAnnotation"]);
      await client.request(ControlCommand.TestInvokeCommand, ["CmdGoToPrevAnnotation"]);
      await expectState(client, "no annotations", "", 1);
    },
    [...args, none],
  );
  console.log("annot-next-prev: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
