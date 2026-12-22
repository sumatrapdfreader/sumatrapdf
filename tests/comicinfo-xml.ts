// ComicInfo.xml metadata and page bookmarks must survive empty elements (#6750).
import { strict as assert } from "node:assert";
import { EXE, runStandalone, tmpPath, writeStoredZip } from "./util.ts";

const png = Buffer.from(
  "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==",
  "base64",
);

function comic(name: string, fields: string, encoding: BufferEncoding = "utf8") {
  const path = tmpPath(`comicinfo-${name}.cbz`);
  const xml = `<ComicInfo>${fields}<Pages><Page Image="0" Bookmark="Cover"/><Page Image="1" Bookmark="End"/></Pages></ComicInfo>`;
  writeStoredZip(path, [
    { name: "1.png", data: png },
    { name: "2.png", data: png },
    { name: "ComicInfo.xml", data: Buffer.from(encoding === "utf16le" ? "\ufeff" + xml : xml, encoding) },
  ]);
  return path;
}

function cli(command: string, path: string) {
  const r = Bun.spawnSync([EXE, "cli", command, "--json", path]);
  assert.equal(r.exitCode, 0, `${command} ${path}: ${r.stderr}`);
  return JSON.parse(r.stdout.toString());
}

export async function testit(): Promise<void> {
  const empty = comic("empty", "<Title /><Writer /><Summary /><Penciller>Alice</Penciller>");
  const info = cli("info", empty);
  assert.equal(info.title, undefined);
  assert.equal(info.author, "Alice");
  assert.equal(info.subject, undefined);
  assert.deepEqual(cli("toc", empty).toc, [
    { title: "Cover", page: 1 },
    { title: "End", page: 2 },
  ]);

  for (const br of ["<br/>", "<br>"]) {
    const path = comic(
      "markup",
      `<Title><![CDATA[Tom & Jerry]]></Title><Summary>One${br}Two <i>words</i>.</Summary><Writer>Alice</Writer>`,
    );
    const meta = cli("info", path);
    assert.equal(meta.title, "Tom & Jerry");
    assert.equal(meta.subject, "One\nTwo words.");
    assert.equal(meta.author, "Alice");
  }
  const utf16 = comic("utf16", "<Title>Tom &amp; Jerry</Title>", "utf16le");
  assert.equal(cli("info", utf16).title, "Tom & Jerry");
}

if (import.meta.main) await runStandalone(testit);
