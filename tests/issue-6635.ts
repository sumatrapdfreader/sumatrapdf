// Read Aloud uses this extracted text with a position per codepoint.
// Soft wraps must retain the source's spacing in both EPUB and TXT.
import { writeFileSync } from "node:fs";
import { extractPageText, makeZip, runStandalone, tmpPath } from "./util.ts";

const word = "가나다라마바사아자차카타파하".repeat(350);
const spaced = "실제 띄어쓰기 ".repeat(32).trimEnd();
const ascii = "abcdefghijklmnopqrstuvwxyz".repeat(12);
const firstLine = "첫째 줄";
const secondLine = "둘째 줄";

function makeEpub(): Buffer {
  const entries = [
    ["mimetype", "application/epub+zip"],
    [
      "META-INF/container.xml",
      '<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0">' +
        '<rootfiles><rootfile full-path="book.opf" media-type="application/oebps-package+xml"/></rootfiles></container>',
    ],
    [
      "book.opf",
      '<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">' +
        '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">6635</dc:identifier>' +
        "<dc:title>Wrap test</dc:title><dc:language>ko</dc:language></metadata>" +
        '<manifest><item id="chapter" href="chapter.xhtml" media-type="application/xhtml+xml"/></manifest>' +
        '<spine><itemref idref="chapter"/></spine></package>',
    ],
    [
      "chapter.xhtml",
      '<html xmlns="http://www.w3.org/1999/xhtml" lang="ko" xml:lang="ko"><head><title>Wrap test</title></head>' +
        `<body><p>${word}</p><p>${spaced}</p><p>${firstLine}<br/>${secondLine}</p>` +
        `<p style="overflow-wrap:break-word">${ascii}</p></body></html>`,
    ],
  ] as const;
  return makeZip(entries.map(([name, data]) => ({ name, data: Buffer.from(data), store: name === "mimetype" })));
}

export async function testit(): Promise<void> {
  for (const [ext, contents] of [
    ["epub", makeEpub()],
    ["txt", `${word}\n${spaced}\n${firstLine}\n${secondLine}\n${ascii}\n`],
  ] as const) {
    const path = tmpPath(`issue-6635.${ext}`);
    writeFileSync(path, contents);
    if (extractPageText(path, 1).includes(word)) {
      throw new Error(`${ext}: the test word did not wrap across pages`);
    }
    const text = extractPageText(path).trimEnd();
    const expected = [word, spaced, firstLine, secondLine, ascii].join("\n");
    if (text !== expected) {
      let i = 0;
      while (i < expected.length && text[i] === expected[i]) i++;
      const start = Math.max(0, i - 16);
      throw new Error(
        `${ext}: extraction diverged at character ${i} in ${JSON.stringify(text.slice(start, i + 32))}; ` +
          `expected ${JSON.stringify(expected.slice(start, i + 32))}`,
      );
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
