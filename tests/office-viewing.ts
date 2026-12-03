// Exercise the native Office handler with small packages generated here.
// Run: bun tests/office-viewing.ts [--no-build] [-exe <exe>]

import { writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makeZip, runStandalone, tmpPath, writeAppdata } from "./util.ts";

const officeRel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const packageRel = "http://schemas.openxmlformats.org/package/2006/relationships";

function packageZip(entries: Record<string, string>) {
  return makeZip(Object.entries(entries).map(([name, xml]) => ({ name, data: Buffer.from(xml) })));
}

function relationships(type: string, target: string) {
  return `<Relationships xmlns="${packageRel}"><Relationship Id="rel1" Type="${officeRel}/${type}"
    Target="${target}"/></Relationships>`;
}

function presentation() {
  return packageZip({
    "_rels/.rels": relationships("officeDocument", "ppt/presentation.xml"),
    "ppt/presentation.xml": `<p:presentation xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"
      xmlns:r="${officeRel}"><p:sldIdLst><p:sldId id="256" r:id="rel1"/></p:sldIdLst></p:presentation>`,
    "ppt/_rels/presentation.xml.rels": relationships("slide", "slides/slide1.xml"),
    "ppt/slides/slide1.xml": `<p:sld xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"
      xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">
      <p:cSld><p:spTree><p:sp><p:txBody><a:p><a:r><a:t>Welcome to the presentation</a:t>
      </a:r></a:p></p:txBody></p:sp></p:spTree></p:cSld></p:sld>`,
  });
}

function spreadsheet() {
  return packageZip({
    "_rels/.rels": relationships("officeDocument", "xl/workbook.xml"),
    "xl/workbook.xml": `<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"
      xmlns:r="${officeRel}"><sheets><sheet name="Sample" sheetId="1" r:id="rel1"/></sheets></workbook>`,
    "xl/_rels/workbook.xml.rels": relationships("worksheet", "worksheets/sheet1.xml"),
    "xl/worksheets/sheet1.xml": `<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
      <sheetData><row r="1"><c r="A1"><v>123456</v></c></row></sheetData></worksheet>`,
  });
}

function hancom() {
  return packageZip({
    "META-INF/container.xml": `<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
      <rootfiles><rootfile full-path="Contents/content.hpf" media-type="application/hwpml-package+xml"/>
      </rootfiles></container>`,
    "Contents/content.hpf": `<opf:package xmlns:opf="http://www.idpf.org/2007/opf">
      <opf:manifest><opf:item id="section" href="Contents/section0.xml" media-type="application/xml"/>
      </opf:manifest><opf:spine><opf:itemref idref="section"/></opf:spine></opf:package>`,
    "Contents/section0.xml": `<hs:sec xmlns:hs="http://www.hancom.co.kr/hwpml/2011/section"
      xmlns:hp="http://www.hancom.co.kr/hwpml/2011/paragraph">
      <hp:p><hp:run><hp:t>Welcome to the Hancom document</hp:t></hp:run></hp:p></hs:sec>`,
  });
}

export async function testit(): Promise<void> {
  const appdata = writeAppdata(
    "office-viewing",
    ["UiLanguage = en", "RestoreSession = false", "OfficeUseExternalConverter = false"].join("\n"),
  );
  const fixtures = [
    { ext: "pptx", data: presentation() },
    { ext: "xlsx", data: spreadsheet() },
    { ext: "hwpx", data: hancom() },
  ];
  for (const { ext, data } of fixtures) {
    const path = tmpPath(`office-viewing.${ext}`);
    writeFileSync(path, data);
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        const [code, out] = await client.request(ControlCommand.TestDocumentProperties, []);
        const props = String(out).split(/\r?\n/);
        if (code !== 0 || !props.includes(`defaultExt=.${ext}`) || !props.includes(`fileTypeExt=.${ext}`)) {
          throw new Error(`The ${ext} document did not open with the expected format. ${out}`);
        }
      },
      ["-appdata", appdata, path],
    );
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
