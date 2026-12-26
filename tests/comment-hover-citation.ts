// A highlight with a comment lies over a citation: hovering it shows the
// comment's card only. The citation preview used to open on top of the card.
// A highlight without a comment has no card, so its citation keeps the preview.
//
// Run: bun tests/comment-hover-citation.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, tmpPath } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

const kPageDy = 792;
const kLinkX = 80;
const kPlainY = 700;
const kCommentedY = 600;
const kUncommentedY = 500;

function makePdf(): string {
  const text = (y: number) => `BT /F1 10 Tf 72 ${y} Td ([1] cites the entry on page two) Tj ET`;
  const content1 = [kPlainY, kCommentedY, kUncommentedY].map(text).join("\n");
  const content2 = "BT /F1 10 Tf 72 700 Td ([1] A. Author, Some title, 2020.) Tj ET";
  const link = (y: number) =>
    `<< /Type /Annot /Subtype /Link /Rect [72 ${y - 2} 88 ${y + 10}] /Border [0 0 0] /Dest [4 0 R /XYZ 72 712 0] >>`;
  const highlight = (y: number, extra: string) =>
    `<< /Type /Annot /Subtype /Highlight /Rect [72 ${y - 2} 200 ${y + 10}] /C [1 1 0] /F 4 ` +
    `/QuadPoints [72 ${y + 10} 200 ${y + 10} 72 ${y - 2} 200 ${y - 2}] ${extra} >>`;
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> " +
      "/Contents 6 0 R /Annots [8 0 R 9 0 R 10 0 R 11 0 R 12 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 5 0 R >> >> /Contents 7 0 R >>",
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `<< /Length ${content1.length} >>\nstream\n${content1}\nendstream`,
    `<< /Length ${content2.length} >>\nstream\n${content2}\nendstream`,
    link(kPlainY),
    link(kCommentedY),
    link(kUncommentedY),
    highlight(kCommentedY, "/Contents (my comment)"),
    highlight(kUncommentedY, ""),
  ]);
}

// Is a citation preview due after moving the pointer to the "[1]" on line y?
async function previewDue(client: ControlClient, y: number): Promise<boolean> {
  const res = await client.request(ControlCommand.TestRefHover, ["move", kLinkX, kPageDy - y - 4, 1]);
  const raw = String(res[1] ?? "");
  if (!raw.startsWith("OK pending=")) {
    throw new Error(`comment-hover-citation: move failed: ${raw}`);
  }
  return raw.includes("pending=1");
}

// Start with an open preview. Merely cancelling the next preview leaves this
// one visible until CitationHoverDelay expires, overlapping the annotation.
async function checkOpenPreview(client: ControlClient, y: number): Promise<void> {
  const state = async () => String((await client.request(ControlCommand.TestRefHover, []))[1]);
  // A real mouse-leave from the preceding simulated move can cancel the
  // scheduled preview. Reopen it until we have a visible card to dismiss.
  await pollUntil(
    async () => {
      const [code, result] = await client.request(ControlCommand.TestRefHover, [
        "showat",
        kLinkX,
        kPageDy - kPlainY - 4,
        1,
      ]);
      if (code !== 0) return String(result);
      return state();
    },
    (s) => s.includes("visible=1"),
    {
      error: (s) => `comment-hover-citation: plain citation preview did not open before y=${y}: ${s}`,
    },
  );
  if ((await previewDue(client, y)) || !(await state()).includes("visible=0")) {
    throw new Error(`comment-hover-citation: citation preview still active over highlight at y=${y}`);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath("comment-hover-citation");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "doc.pdf");
  writeFileSync(pdf, makePdf(), "latin1");
  writeFileSync(
    join(dir, "SumatraPDF-settings.txt"),
    ["UiLanguage = en", "CheckForUpdates = false", "RestoreSession = false", "CitationHoverDelay = 1000", ""].join(
      "\n",
    ),
  );
  const args = ["-appdata", dir, "-view", "single page", "-zoom", "fit page", pdf];
  const { proc, client } = await launchControlled(args);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);

    // the page's links load in the background; the far move makes each try a new one
    await pollUntil(
      async () => {
        await previewDue(client, 300);
        return previewDue(client, kPlainY);
      },
      (due) => due,
      { error: () => "comment-hover-citation: no preview for a plain citation" },
    );
    if (await previewDue(client, kCommentedY)) {
      throw new Error("comment-hover-citation: the commented highlight also got a citation preview");
    }
    if (!(await previewDue(client, kUncommentedY))) {
      throw new Error("comment-hover-citation: no preview for a citation under a highlight without a comment");
    }
    await checkOpenPreview(client, kCommentedY);

    // In Edit PDF the highlight without a comment has a metadata card.
    await client.request(ControlCommand.TestInvokeCommand, ["CmdToggleEditPDF"]);
    await client.waitForRenderIdle();
    await checkOpenPreview(client, kUncommentedY);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
