import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra, type ControlClient } from "./control.ts";
import { EXE, makeZip, pollUntil, runStandalone, tmpPath } from "./util.ts";

function makeEpub(): Buffer {
  const files = {
    mimetype: "application/epub+zip",
    "META-INF/container.xml": `<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0">
      <rootfiles><rootfile full-path="book.opf" media-type="application/oebps-package+xml"/></rootfiles>
    </container>`,
    "book.opf": `<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
      <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
        <dc:identifier id="id">issue-6655</dc:identifier><dc:title>Notes</dc:title><dc:language>en</dc:language>
      </metadata>
      <manifest>
        <item id="source" href="source.xhtml" media-type="application/xhtml+xml"/>
        <item id="notes" href="notes.xhtml" media-type="application/xhtml+xml"/>
      </manifest>
      <spine><itemref idref="source"/><itemref idref="notes"/></spine>
    </package>`,
    "source.xhtml": chapter(
      `<p>First citation<sup><a id="footnote_reference_1" href="notes.xhtml#footnote_number_1">*</a></sup></p>
       <p>Second citation<sup><a id="footnote_reference_2" href="notes.xhtml#footnote_number_2">*</a></sup></p>`,
    ),
    "notes.xhtml": chapter(
      `<p>Notes for this chapter.</p>
       <p><sup><a id="footnote_number_1"/></sup><a href="source.xhtml#footnote_reference_1">*</a> First note.</p>
       <p><sup><a id="footnote_number_2"/></sup><a href="source.xhtml#footnote_reference_2">*</a> Second note.</p>`,
    ),
  };
  return makeZip(
    Object.entries(files).map(([name, text]) => ({ name, data: Buffer.from(text), store: name === "mimetype" })),
  );
}

function chapter(body: string): string {
  return `<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Notes</title>
    <style>@page { margin: 48pt 24pt; } p { font-size: 12pt; line-height: 16pt; margin: 0; }</style>
    </head><body>${body}</body></html>`;
}

async function linkCenters(client: ControlClient, epub: string, page: number): Promise<{ x: number; y: number }[]> {
  const [code, data] = await client.request(ControlCommand.TestPageLinks, [epub, page]);
  const text = String(data ?? "");
  const links = Array.from(text.matchAll(/src=([\d.]+),([\d.]+),([\d.]+),([\d.]+)/g))
    .map(([, x, y, w, h]) => ({ x: +x!, y: +y!, w: +w!, h: +h! }))
    .filter(({ w, h }) => w > 0 && h > 0)
    .sort((a, b) => a.y - b.y);
  if (code !== 0 || links.length !== 2) throw new Error(`Expected two links on page ${page}\n${text}`);
  return links.map(({ x, y, w, h }) => ({ x: Math.round(x + w / 2), y: Math.round(y + h / 2) }));
}

export async function testit(): Promise<void> {
  const epub = tmpPath("issue-6655.epub");
  writeFileSync(epub, makeEpub());
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await client.setNotificationsEnabled(false);
      const markers = await linkCenters(client, epub, 1);
      const targets = await linkCenters(client, epub, 2);
      let previous = "";
      for (const [i, marker] of markers.entries()) {
        const [code, data] = await client.request(ControlCommand.TestRefHover, ["showat", marker.x, marker.y, 1]);
        if (code !== 0) throw new Error(`Could not hover citation ${i + 1}: ${data}`);
        const raw = await pollUntil(
          async () => String((await client.request(ControlCommand.TestRefHover))[1]),
          (state) => state.includes("visible=1") && state !== previous,
        );
        previous = raw;
        const page = Number(/ page=(\d+)/.exec(raw)?.[1]);
        const top = Number(/ y=(-?\d+)/.exec(raw)?.[1]);
        const bottom = top + Number(/ h=(\d+)/.exec(raw)?.[1]);
        const target = targets[i]!.y;
        const other = targets[1 - i]!.y;
        if (page !== 2 || !(top <= target && target < bottom) || (top <= other && other < bottom)) {
          throw new Error(
            `Citation ${i + 1} should show only its own note (target y=${target}, other y=${other}): ${raw}`,
          );
        }
      }
    },
    [epub],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
