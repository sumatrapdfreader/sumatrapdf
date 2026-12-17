// ng draws Markdown with its own elements instead of in a web view. Follows
// links and anchors, goes back and forward, searches a page and all pages,
// zooms, scrolls and selects, with no web view and nothing installed.
//
// Run: bun tests/ng-markdown-view.ts -ng [--no-build]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand as C, type ControlClient, withControlledSumatra } from "./control.ts";
import { EXE, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";

function fillers(n: number, text: string): string {
  return `${text}\n\n`.repeat(n);
}

// the links start the first lines of the page, so a click can find them
const FIRST = `[the far heading](#far-heading)

[the second page](sub/second.md#second-part)

[[sub/third|a wiki link]]

${fillers(60, "A needle in a paragraph.")}
## Far Heading

Here is ==a marked needle==.

${fillers(60, "More text.")}`;

const SECOND = `# Second page

${fillers(50, "Words.")}
## Second part

[Back](../first.md) to the needle.

${fillers(50, "Words.")}`;

async function text(client: ControlClient, cmd: number, args: (string | number)[]): Promise<string> {
  const res = await client.request(cmd, args);
  return String(res[1] ?? res[0] ?? "");
}

const command = (client: ControlClient, name: string) => client.request(C.TestInvokeCommand, [name]);

async function scrollY(client: ControlClient): Promise<number> {
  const s = await text(client, C.TestMarkdownTocNavigate, [0, 0]);
  const m = /scrollY=(-?\d+)/.exec(s);
  return m ? Number(m[1]) : -1;
}

async function waitScroll(client: ControlClient, what: string, ok: (y: number) => boolean): Promise<number> {
  const error = (y: number) => `ng-markdown-view: ${what}, scrollY=${y}`;
  return await pollUntil(() => scrollY(client), ok, { timeoutMs: 5000, error });
}

const currentFile = async (client: ControlClient) => text(client, C.TestCurrentTab, []);

async function waitFile(client: ControlClient, name: string): Promise<void> {
  await pollUntil(
    () => currentFile(client),
    (s) => s.includes(name),
    { timeoutMs: 5000, error: `ng-markdown-view: ${name} was not shown` },
  );
}

async function key(client: ControlClient, vk: number): Promise<void> {
  await client.request(C.TestInput, ["key", vk, 0, 0, 0]);
}

// the page's margins are 48 and 32 pixels, a line is 24 and its gap 16
const kPageTop = 70;

async function clickLink(client: ControlClient, line: number): Promise<void> {
  await client.request(C.TestInput, ["click", 48 + 30, kPageTop + 32 + 12 + line * 40, 0, 0]);
}

async function waitFind(client: ControlClient, want: RegExp, what: string): Promise<string> {
  return await pollUntil(
    () => text(client, C.TestFindUiState, []),
    (s) => want.test(s),
    { timeoutMs: 8000, error: `ng-markdown-view: ${what}` },
  );
}

export async function testit(): Promise<void> {
  if (!USE_NG) {
    console.log("SKIP ng-markdown-view: ng only");
    return;
  }
  const dir = tmpPath("ng-markdown-view-docs");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(join(dir, "sub"), { recursive: true });
  writeFileSync(join(dir, "first.md"), FIRST);
  writeFileSync(join(dir, "sub", "second.md"), SECOND);
  writeFileSync(join(dir, "sub", "third.md"), "# Third page\n\nThe last needle.\n");
  const appdata = writeAppdata("ng-markdown-view", "UiLanguage = en\nCheckForUpdates = false\nShowToc = false\n");

  await withControlledSumatra(
    EXE,
    async (client) => {
      await waitScroll(client, "the page did not load", (y) => y === 0);
      const shot = await text(client, C.TestCaptureWindow, [join(dir, "page.png")]);
      if (!shot.includes("webviews=0")) {
        throw new Error(`ng-markdown-view: a web view was made: ${shot}`);
      }

      // keys
      const VK_NEXT = 0x22;
      const VK_END = 0x23;
      const VK_HOME = 0x24;
      await key(client, VK_NEXT);
      const page = await waitScroll(client, "PageDown did not scroll", (y) => y > 100);
      await key(client, VK_END);
      const end = await waitScroll(client, "End did not go to the end", (y) => y > page * 2 && y < 1e6);
      await key(client, VK_HOME);
      await waitScroll(client, "Home did not go to the start", (y) => y === 0);

      // a heading of this page, then one of another, then back and forward
      await clickLink(client, 0);
      const far = await waitScroll(client, "#far-heading was not scrolled to", (y) => y > page && y < end);
      await key(client, VK_HOME);
      await waitScroll(client, "Home did not go back to the start", (y) => y === 0);
      await clickLink(client, 1);
      await waitFile(client, "second.md");
      const second = await waitScroll(client, "#second-part was not scrolled to", (y) => y > 500 && y !== far);
      await command(client, "CmdNavigateBack");
      await waitFile(client, "first.md");
      await waitScroll(client, "Back did not restore the position", (y) => y === 0);
      await clickLink(client, 2);
      await waitFile(client, "third.md");
      await command(client, "CmdNavigateBack");
      await waitFile(client, "first.md");
      await command(client, "CmdNavigateBack");
      await clickLink(client, 1);
      await waitFile(client, "second.md");
      await waitScroll(client, "the second visit went elsewhere", (y) => Math.abs(y - second) <= 1);

      // zoom keeps the place in the page
      await command(client, "CmdZoomIn");
      await waitScroll(client, "zooming moved the page", (y) => Math.abs(y - second) <= second * 0.05);
      await command(client, "CmdZoomActualSize");

      // the search covers all pages: 61 on the first, 1 on each other
      await command(client, "CmdFindFirst");
      for (const ch of "NEEDLE") {
        await client.request(C.TestInput, ["char", ch.charCodeAt(0), 0, 0, 0]);
      }
      console.log(await waitFind(client, /63/, "the search did not find every match"));
    },
    ["-appdata", appdata, join(dir, "first.md")],
  );
  console.log("ng-markdown-view: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
