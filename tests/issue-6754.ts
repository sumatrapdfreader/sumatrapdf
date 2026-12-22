// Word exports a MathML attachment for each equation. Keep those files out of the outline.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { assemblePdf, EXE, pollUntil, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { waitForFrame } from "./win-automation.ts";
import {
  findVisibleChildWindow,
  treeExpand,
  treeGetNextItem,
  treeGetRoot,
  TVE_COLLAPSE,
  TVE_EXPAND,
  TVGN_NEXT,
} from "./winapi.ts";

function makeDocument(outline: boolean) {
  const files = ["equation-1.xml", "equation-2.xml"];
  return assemblePdf([
    `<< /Type /Catalog /Pages 2 0 R ${outline ? "/Outlines 8 0 R" : ""}
        /Names << /EmbeddedFiles << /Names [(${files[0]}) 4 0 R (${files[1]}) 6 0 R] >> >> >>`,
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>",
    ...files.flatMap((name, i) => [
      `<< /Type /Filespec /F (${name}) /EF << /F ${5 + i * 2} 0 R >> /AFRelationship /Supplement >>`,
      `<< /Type /EmbeddedFile /Subtype /application#2Fmathml+xml /Length 14 >>\nstream\n<math>${i}</math>\nendstream`,
    ]),
    "<< /Type /Outlines /First 9 0 R /Last 9 0 R /Count 1 >>",
    "<< /Title (Test Heading) /Parent 8 0 R /Dest [3 0 R /Fit] >>",
  ]);
}

async function checkDocument(outline: boolean) {
  const dir = writeAppdata(`issue-6754-${outline}`, "UiLanguage = en\nShowToc = true\n");
  const pdf = join(dir, "test.pdf");
  writeFileSync(pdf, makeDocument(outline), "latin1");
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      await client.waitForRenderIdle();
      const titles = outline ? ["Test Heading", "Attachments (2)"] : ["Attachments (2)"];
      const expanded = [...titles, "equation-1.xml", "equation-2.xml"];
      const waitForRows = (expected: string[]) =>
        pollUntil(
          async () => String((await client.request(ControlCommand.TestTocRows, []))[1]),
          (dump) => [...dump.matchAll(/^row .* title=(.*)$/gm)].map((m) => m[1]).join("|") === expected.join("|"),
          { error: (dump) => `expected ${expected.join(", ")}, got ${dump}` },
        );
      await waitForRows(outline ? titles : expanded);
      if (USE_NG) {
        await client.request(ControlCommand.TestUiState, [outline ? "expand-row" : "collapse-row", outline ? 1 : 0]);
      } else {
        const tree = findVisibleChildWindow(await waitForFrame(proc.pid!), "SysTreeView32");
        if (!tree) throw new Error("Bookmarks tree missing");
        const first = treeGetRoot(tree);
        treeExpand(
          tree,
          outline ? TVE_EXPAND : TVE_COLLAPSE,
          outline ? treeGetNextItem(tree, TVGN_NEXT, first) : first,
        );
      }
      await waitForRows(outline ? expanded : titles);
      // Rebuilding the sidebar must preserve the user's expansion choice.
      await client.request(ControlCommand.TestFavoriteNav, ["add", 1]);
      await waitForRows(["Favorites", "Page 1", ...(outline ? expanded : titles)]);
    },
    ["-appdata", dir, pdf],
  );
}

export async function testit(): Promise<void> {
  await checkDocument(true);
  await checkDocument(false);
}

if (import.meta.main) await runStandalone(testit);
