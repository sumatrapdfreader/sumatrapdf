// Back follows link origins even after pausing, turning pages and scrolling.
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { favNav } from "./edit-favorites.ts";
import { assemblePdf, cmdId, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";

function linkedPdf(): string {
  const objects = [
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 5 /Kids [3 0 R 4 0 R 5 0 R 6 0 R 7 0 R] >>",
  ];
  // Page 1 links to 4, page 5 links to 3. Page objects start at 3.
  for (const target of [4, 0, 0, 0, 3]) {
    const link = target ? `/Annots [<< /Subtype /Link /Rect [20 720 100 760] /Dest [${target + 2} 0 R /Fit] >>]` : "";
    objects.push(`<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] ${link} >>`);
  }
  return assemblePdf(objects);
}

export async function testit(): Promise<void> {
  const dir = writeAppdata("issue-6737", "DefaultDisplayMode = single page\nDefaultZoom = fit page");
  const pdf = join(dir, "links.pdf");
  writeFileSync(pdf, linkedPdf(), "latin1");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, pdf]);
  try {
    const command = (name: string) => sendCommand(frame, cmdId(name));
    const expectPage = (page: number) =>
      pollUntil(
        () => favNav(client, "page"),
        (s) => Number(/OK page=(\d+)/.exec(s)?.[1]) === page,
        { error: (last) => `expected page ${page}, got ${last}` },
      );
    async function followLink(page: number) {
      await client.waitForRenderIdle();
      command("CmdToggleKeyboardLinkFollowing");
      const hint = await pollUntil(
        async () => {
          const res = await client.request(ControlCommand.TestKeyboardLinkFollow, []);
          return / hint=([A-Z]+)$/m.exec(String(res[1]))?.[1] ?? "";
        },
        (s) => s.length > 0,
      );
      await client.request(ControlCommand.TestKeyboardLinkFollow, ["char", hint]);
      await expectPage(page);
    }

    await followLink(4);
    await Bun.sleep(1700); // Exceed the former 1.5 s history threshold.
    command("CmdGoToNextPage");
    await expectPage(5);
    await followLink(3);
    command("CmdGoToPrevPage");
    await expectPage(2);
    command("CmdZoom200");
    await client.waitForRenderIdle();
    command("CmdScrollDown");
    await pollUntil(
      async () => String((await client.request(ControlCommand.TestScrollState, []))[1]),
      (s) => Number(/ y=([\d.]+)/.exec(s)?.[1]) > 0,
    );
    command("CmdNavigateBack");
    await expectPage(5);
    command("CmdNavigateBack");
    await expectPage(1);
    command("CmdNavigateForward");
    await expectPage(5);
    command("CmdNavigateForward");
    await expectPage(2);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
