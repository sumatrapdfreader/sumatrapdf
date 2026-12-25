// DOCX formatting: styles, fonts, paragraph layout, paper size, tracked changes.
// Text is checked in mupdf's structured text (`SumatraPDF draw`, which lays out
// the page given to it), paper size and outline in the app.
// Run: bun tests/docx-rendering.ts [--no-build] [-ng]

import { readFileSync, writeFileSync } from "node:fs";
import { ControlCommand, runControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makePng, makeZip, runStandalone, tmpPath, writeAppdata } from "./util.ts";

const W = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
const R = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const PKG = "http://schemas.openxmlformats.org/package/2006/relationships";
const MC = "http://schemas.openxmlformats.org/markup-compatibility/2006";

// 500 x 700 pt paper, margins: top 36, left and right 54
const PAGE_W = 500;
const PAGE_H = 700;
const LEFT = 54;
const RIGHT = PAGE_W - 54;

const SECT = `<w:sectPr><w:pgSz w:w="${PAGE_W * 20}" w:h="${PAGE_H * 20}"/>
  <w:pgMar w:top="720" w:right="1080" w:bottom="720" w:left="1080"/></w:sectPr>`;

const run = (text: string, rpr = "") => `<w:r><w:rPr>${rpr}</w:rPr><w:t xml:space="preserve">${text}</w:t></w:r>`;
const para = (content: string, ppr = "") => `<w:p><w:pPr>${ppr}</w:pPr>${content}</w:p>`;
const style = (id: string, name: string, body: string, attrs = 'w:type="paragraph"') =>
  `<w:style ${attrs} w:styleId="${id}"><w:name w:val="${name}"/>${body}</w:style>`;

const STYLES = `<w:styles xmlns:w="${W}">
  <w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii="Helvetica" w:hAnsi="Helvetica"/>
  <w:sz w:val="24"/></w:rPr></w:rPrDefault></w:docDefaults>
  ${style("Normal", "Normal", "", 'w:type="paragraph" w:default="1"')}
  ${style("Base", "Base", '<w:basedOn w:val="Normal"/><w:rPr><w:i/><w:color w:val="0000FF"/></w:rPr>')}
  ${style("Derived", "Derived", '<w:basedOn w:val="Base"/><w:rPr><w:b/><w:sz w:val="36"/></w:rPr>')}
  ${style("Loud", "Loud", '<w:rPr><w:b/><w:color w:val="FF0000"/></w:rPr>', 'w:type="character"')}
  ${style("berschrift1", "heading 1", '<w:basedOn w:val="Normal"/><w:pPr><w:outlineLvl w:val="0"/></w:pPr>')}
  ${style("CycleA", "Cycle A", '<w:basedOn w:val="CycleB"/><w:rPr><w:sz w:val="32"/></w:rPr>')}
  ${style("CycleB", "Cycle B", '<w:basedOn w:val="CycleA"/>')}
</w:styles>`;

const THEME = `<a:theme xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"><a:themeElements>
  <a:fontScheme name="t"><a:majorFont><a:latin typeface="Helvetica"/></a:majorFont>
  <a:minorFont><a:latin typeface="Courier"/></a:minorFont></a:fontScheme></a:themeElements></a:theme>`;

const BODY = [
  para(run("plain")),
  para(run("derived"), '<w:pStyle w:val="Derived"/>'),
  para(run("unbolded", '<w:b w:val="0"/>'), '<w:pStyle w:val="Derived"/>'),
  para(run("charstyle", '<w:rStyle w:val="Loud"/>')),
  para(run("direct", '<w:rFonts w:ascii="Courier" w:hAnsi="Courier"/><w:sz w:val="40"/><w:color w:val="008000"/>')),
  para(run("themed", '<w:rFonts w:asciiTheme="minorHAnsi" w:hAnsiTheme="minorHAnsi"/>')),
  para(run("cycled"), '<w:pStyle w:val="CycleA"/>'),
  para(run("centered"), '<w:jc w:val="center"/>'),
  para(run("righted"), '<w:jc w:val="right"/>'),
  para(run("indented"), '<w:ind w:left="720" w:firstLine="360"/>'),
  para(run("gapA")),
  para(run("gapB"), '<w:spacing w:before="480" w:after="360"/>'),
  para(run("gapC"), '<w:spacing w:before="240"/>'),
  para(run("Chapter One"), '<w:pStyle w:val="berschrift1"/>'),
  para(run("a&lt;b&gt;&amp;&quot;c")),
  para(`${run("kept ")}<w:ins w:id="1">${run("inserted")}</w:ins>
    <w:del w:id="2"><w:r><w:delText>deleted</w:delText></w:r></w:del>
    <w:moveFrom w:id="3">${run("movedaway")}</w:moveFrom>`),
  para(`<w:r><mc:AlternateContent><mc:Choice Requires="w14"><w:t>onlyonce</w:t></mc:Choice>
    <mc:Fallback><w:t>onlyonce</w:t></mc:Fallback></mc:AlternateContent></w:r>`),
  `<w:sdt><w:sdtPr/><w:sdtContent>${para(`<w:smartTag>${run("wrapped")}</w:smartTag>`)}</w:sdtContent></w:sdt>`,
  para(run("seen") + run("secret", "<w:vanish/>") + run("shout", "<w:caps/>")),
  para(run("t1") + "<w:r><w:tab/></w:r>" + run("t2")),
  para(run("marked", '<w:highlight w:val="yellow"/>')),
  `<w:tbl><w:tr><w:tc>${para(run("cellone"))}</w:tc><w:tc>${para(run("celltwo"))}</w:tc></w:tr></w:tbl>`,
  para(run("noted") + '<w:r><w:footnoteReference w:id="7"/></w:r>'),
  para('<w:r><w:br w:type="page"/></w:r>' + run("secondpage")),
  para(run("thirdpage"), "<w:pageBreakBefore/>"),
].join("\n");

const FOOTNOTES = `<w:footnotes xmlns:w="${W}"><w:footnote w:type="separator" w:id="0">${para("")}</w:footnote>
  <w:footnote w:id="7">${para("<w:r><w:footnoteRef/></w:r>" + run(" footbody"))}</w:footnote></w:footnotes>`;

function docx(body: string, styles: string, parts: Record<string, string | Buffer> = {}, extraRels = ""): Buffer {
  const rel = (id: string, type: string, target: string) =>
    `<Relationship Id="${id}" Type="${R}/${type}" Target="${target}"/>`;
  const entries: Record<string, string | Buffer> = {
    "_rels/.rels": `<Relationships xmlns="${PKG}">${rel("r1", "officeDocument", "word/document.xml")}</Relationships>`,
    "word/_rels/document.xml.rels": `<Relationships xmlns="${PKG}">${rel("r1", "styles", "styles.xml")}
      ${rel("r2", "theme", "theme/theme1.xml")}${rel("r3", "footnotes", "footnotes.xml")}${extraRels}</Relationships>`,
    "word/document.xml": `<w:document xmlns:w="${W}" xmlns:r="${R}" xmlns:mc="${MC}"><w:body>${body}${SECT}</w:body></w:document>`,
    "word/styles.xml": styles,
    "word/theme/theme1.xml": THEME,
    "word/footnotes.xml": FOOTNOTES,
    ...parts,
  };
  return makeZip(Object.entries(entries).map(([name, data]) => ({ name, data: Buffer.from(data) })));
}

type Line = {
  page: number;
  text: string;
  font: string;
  size: number;
  color: string;
  x0: number;
  x1: number;
  y: number;
};

function unescapeXml(s: string): string {
  return s
    .replace(/&#x([0-9a-f]+);/gi, (_, h) => String.fromCodePoint(parseInt(h, 16)))
    .replace(/&lt;/g, "<")
    .replace(/&gt;/g, ">")
    .replace(/&quot;/g, '"')
    .replace(/&apos;/g, "'")
    .replace(/&amp;/g, "&");
}

async function draw(format: string, src: string, page = 1): Promise<Buffer> {
  const out = tmpPath(`docx-rendering.${format}`);
  writeFileSync(out, "");
  const args = ["draw", "-r", "72", "-W", String(PAGE_W), "-H", String(PAGE_H), "-o", out, src];
  if (format === "ppm") {
    args.push(String(page));
  }
  const proc = Bun.spawn([EXE, ...args], { stdout: "ignore", stderr: "ignore" });
  const code = await proc.exited;
  const data = readFileSync(out);
  if (code !== 0 || data.length === 0) {
    throw new Error(`docx-rendering: 'draw' to ${format} failed with exit code ${code}`);
  }
  return data;
}

// one entry per run of same font, size and color in a line
async function textRuns(src: string): Promise<Line[]> {
  const xml = (await draw("stext", src)).toString("utf8");
  const res: Line[] = [];
  xml
    .split(/<page /)
    .slice(1)
    .forEach((page, i) => {
      for (const line of page.split(/<line /).slice(1)) {
        for (const m of line.matchAll(/<font name="([^"]*)" size="([^"]*)">([\s\S]*?)<\/font>/g)) {
          let cur: Line | undefined;
          for (const c of m[3]!.matchAll(
            /<char c="([^"]*)" quad="([^"]*)" x="[^"]*" y="([^"]*)"[^>]*? color="([^"]*)"/g,
          )) {
            const quad = c[2]!.split(" ").map(Number);
            if (!cur || cur.color !== c[4]) {
              cur = {
                page: i + 1,
                text: "",
                font: m[1]!,
                size: Number(m[2]),
                color: c[4]!,
                x0: quad[0]!,
                x1: 0,
                y: Number(c[3]),
              };
              res.push(cur);
            }
            cur.text += unescapeXml(c[1]!);
            cur.x1 = quad[2]!;
          }
        }
      }
    });
  return res;
}

function check(ok: boolean, what: string, got?: unknown): void {
  if (!ok) {
    throw new Error(`docx-rendering: ${what}${got === undefined ? "" : `, got ${JSON.stringify(got)}`}`);
  }
}

const near = (a: number, b: number, slack = 1.5) => Math.abs(a - b) <= slack;

function find(runs: Line[], text: string): Line {
  const res = runs.find((r) => r.text.trim() === text);
  check(
    !!res,
    `no text '${text}'`,
    runs.map((r) => r.text),
  );
  return res!;
}

function checkFont(runs: Line[], text: string, font: RegExp, size: number, color: string): void {
  const r = find(runs, text);
  check(font.test(r.font), `'${text}' font ${font}`, r.font);
  check(near(r.size, size, 0.1), `'${text}' size ${size}`, r.size);
  check(r.color === color, `'${text}' color ${color}`, r.color);
}

async function checkText(src: string): Promise<void> {
  const runs = await textRuns(src);
  const all = runs.map((r) => r.text).join("\n");

  const regular = /^(?!.*(Bold|Italic|Oblique)).*/;
  checkFont(runs, "plain", /Sans(?!.*(Bold|Italic))/, 12, "#000000");
  checkFont(runs, "derived", /Sans.*Bold.*Italic/, 18, "#0000ff");
  checkFont(runs, "unbolded", /Sans(?!.*Bold).*Italic/, 18, "#0000ff");
  checkFont(runs, "charstyle", /Sans.*Bold(?!.*Italic)/, 12, "#ff0000");
  checkFont(runs, "direct", /Mono/, 20, "#008000");
  checkFont(runs, "themed", /Mono/, 12, "#000000");
  checkFont(runs, "cycled", regular, 16, "#000000");

  check(near(find(runs, "plain").x0, LEFT), "left margin", find(runs, "plain").x0);
  // the baseline of the first line: top margin plus part of a line
  const top = find(runs, "plain").y;
  check(top > 36 + 6 && top < 36 + 16, "top margin", top);
  const centered = find(runs, "centered");
  check(near((centered.x0 + centered.x1) / 2, (LEFT + RIGHT) / 2), "centered", centered);
  check(near(find(runs, "righted").x1, RIGHT), "right aligned", find(runs, "righted"));
  check(near(find(runs, "indented").x0, LEFT + 36 + 18), "left and first line indent", find(runs, "indented").x0);
  const [a, b, c] = ["gapA", "gapB", "gapC"].map((t) => find(runs, t).y);
  check(near(b! - a!, 14.4 + 24), "space before", b! - a!);
  check(near(c! - b!, 14.4 + 18 + 12), "space after adds to space before", c! - b!);

  check(all.includes('a<b>&"c'), "special characters", all);
  check(all.includes("inserted"), "inserted text is shown", all);
  check(!all.includes("deleted") && !all.includes("movedaway"), "deleted text is hidden", all);
  check(all.split("onlyonce").length === 2, "one branch of AlternateContent", all);
  check(all.includes("wrapped"), "content controls and smart tags", all);
  check(!all.includes("secret"), "hidden text", all);
  check(all.includes("SHOUT"), "caps", all);
  // "t1", a tab and "t2" in Helvetica 12 is 33pt wide; with one space 23pt
  const tabbed = runs.find((r) => r.text.startsWith("t1"));
  check(!!tabbed && tabbed.x1 - tabbed.x0 > 30, "tab is a gap", tabbed);
  check(all.includes("cellone") && all.includes("celltwo"), "table cell text", all);
  check(all.includes("footbody"), "footnote text", all);
  check(find(runs, "secondpage").page === 2, "page break", find(runs, "secondpage").page);
  check(find(runs, "thirdpage").page === 3, "pageBreakBefore", find(runs, "thirdpage").page);

  // the highlight is a yellow box behind the word
  const marked = find(runs, "marked");
  const ppm = await draw("ppm", src);
  const header = /^P6\n(\d+) (\d+)\n255\n/.exec(ppm.subarray(0, 32).toString("latin1"));
  check(!!header && Number(header[1]) === PAGE_W, "page image", header?.[0]);
  let yellow = 0;
  // below the baseline: no glyph of "marked" reaches there
  const y = Math.floor(marked.y + 1);
  for (let x = Math.ceil(marked.x0); x < marked.x1; x++) {
    const i = header![0].length + (y * PAGE_W + x) * 3;
    yellow += ppm[i] === 255 && ppm[i + 1] === 255 && ppm[i + 2] === 0 ? 1 : 0;
  }
  check(yellow > (marked.x1 - marked.x0) / 3, "highlight", yellow);
}

// lists, links and notes
const lvl = (ilvl: number, fmt: string, text: string, left: number, extra = "") =>
  `<w:lvl w:ilvl="${ilvl}"><w:start w:val="1"/><w:numFmt w:val="${fmt}"/><w:lvlText w:val="${text}"/>${extra}
    <w:pPr><w:ind w:left="${left}" w:hanging="360"/></w:pPr></w:lvl>`;
const abstractNum = (id: number, body: string) => `<w:abstractNum w:abstractNumId="${id}">${body}</w:abstractNum>`;
const num = (id: number, abs: number, body = "") =>
  `<w:num w:numId="${id}"><w:abstractNumId w:val="${abs}"/>${body}</w:num>`;
const from = (n: number) => `<w:lvlOverride w:ilvl="0"><w:startOverride w:val="${n}"/></w:lvlOverride>`;
const numPr = (id: number, ilvl?: number) =>
  `<w:numPr>${ilvl === undefined ? "" : `<w:ilvl w:val="${ilvl}"/>`}<w:numId w:val="${id}"/></w:numPr>`;
const item = (text: string, id: number, ilvl = 0) => para(run(text), numPr(id, ilvl));

const NUMBERING = `<w:numbering xmlns:w="${W}">
  ${abstractNum(1, lvl(0, "decimal", "%1.", 720) + lvl(1, "lowerLetter", "%2)", 1440) + lvl(2, "lowerRoman", "(%3)", 2160))}
  ${abstractNum(2, lvl(0, "decimal", "Part %1", 720, '<w:pStyle w:val="berschrift1"/>'))}
  ${abstractNum(3, lvl(0, "upperLetter", "%1.", 720))}
  ${abstractNum(4, lvl(0, "bullet", "&#xF0B7;", 720, '<w:rPr><w:rFonts w:ascii="Symbol" w:hAnsi="Symbol"/></w:rPr>'))}
  ${abstractNum(5, '<w:styleLink w:val="LoopA"/><w:numStyleLink w:val="LoopB"/>')}
  ${abstractNum(6, '<w:styleLink w:val="LoopB"/><w:numStyleLink w:val="LoopA"/>')}
  ${abstractNum(8, '<w:numStyleLink w:val="Lettered"/>')}
  ${abstractNum(9, lvl(0, "decimal", "%1.", 720, '<w:lvlJc w:val="right"/>'))}
  ${abstractNum(10, lvl(0, "upperRoman", "%1", 720) + lvl(1, "decimal", "%1.%2", 1440, "<w:isLgl/>"))}
  ${abstractNum(11, lvl(0, "chineseCounting", "%1", 720))}
  ${abstractNum(12, lvl(0, "ordinal", "%1", 720))}
  ${abstractNum(13, lvl(0, "decimalEnclosedCircle", "%1", 720))}
  ${num(10, 10)}${num(11, 11, from(105))}${num(12, 12, from(12))}${num(13, 13)}
  ${num(1, 1)}${num(2, 1, '<w:lvlOverride w:ilvl="0"><w:startOverride w:val="5"/></w:lvlOverride>')}
  ${num(3, 2)}${num(4, 3)}${num(5, 4)}${num(6, 5)}${num(7, 6)}${num(8, 8)}${num(9, 9)}
</w:numbering>`;

const LIST_STYLES = STYLES.replace('<w:outlineLvl w:val="0"/>', `<w:outlineLvl w:val="0"/>${numPr(3)}`).replace(
  "</w:styles>",
  `${style("Listed", "Listed", `<w:pPr>${numPr(1)}</w:pPr>`)}
  ${style("Lettered", "Lettered", `<w:pPr>${numPr(4)}</w:pPr>`, 'w:type="numbering"')}</w:styles>`,
);

const fld = (type: string) => `<w:r><w:fldChar w:fldCharType="${type}"/></w:r>`;
const instr = (text: string) => `<w:r><w:instrText xml:space="preserve">${text}</w:instrText></w:r>`;

const LIST_BODY = [
  item("one", 1),
  item("sub", 1, 1),
  item("deep", 1, 2),
  item("deeper", 1, 2),
  item("subb", 1, 1),
  item("two", 1),
  item("suba", 1, 1),
  item("five", 2),
  item("six", 2),
  para(run("bystyle"), '<w:pStyle w:val="Listed"/>'),
  para(run("unlisted"), `<w:pStyle w:val="Listed"/>${numPr(0)}`),
  item("lettered", 4),
  item("linked", 8),
  item("bulleted", 5),
  item("cyclic", 6),
  item("righta", 9),
  item("roman", 10),
  item("legal", 10, 1),
  item("chinese", 11),
  item("nth", 12),
  item("circled", 13),
  para(
    fld("begin") +
      instr(" IF ") +
      fld("begin") +
      instr(" PAGE ") +
      fld("separate") +
      run("nestedcode") +
      fld("end") +
      instr(" = 1 ") +
      fld("separate") +
      run("ifresult") +
      fld("end"),
  ),
  para(`<w:r><w:sym w:font="Wingdings" w:char="F0E0"/></w:r>${run(" arrow")}`),
  para(run("Alpha"), '<w:pStyle w:val="berschrift1"/>'),
  para(`<w:hyperlink r:id="rExt" w:anchor="frag">${run("extlink")}</w:hyperlink>`),
  para(`<w:hyperlink w:anchor="spot">${run("golink")}</w:hyperlink>`),
  para(`<w:hyperlink r:id="rJs">${run("badlink")}</w:hyperlink>`),
  para(
    fld("begin") +
      instr(" HYPERL") +
      instr('INK "https://example.org/f" ') +
      fld("separate") +
      run("field") +
      run("link") +
      fld("end") +
      run(" after", "<w:b/>"),
  ),
  para(
    fld("begin") +
      instr(' HYPERLINK \\l "spot" ') +
      fld("separate") +
      run("entry ") +
      fld("begin") +
      instr(" PAGEREF spot \\h ") +
      fld("separate") +
      run("77") +
      fld("end") +
      fld("end"),
  ),
  para(`<w:fldSimple w:instr=" HYPERLINK &quot;mailto:a@example.com&quot; ">${run("maillink")}</w:fldSimple>`),
  para(run("cited") + '<w:r><w:footnoteReference w:id="7"/></w:r>'),
  para(run("ended") + '<w:r><w:endnoteReference w:id="9"/></w:r>'),
  '<w:bookmarkStart w:id="1" w:name="spot"/>',
  para(run("thespot"), "<w:pageBreakBefore/>"),
].join("\n");

const ENDNOTES = `<w:endnotes xmlns:w="${W}"><w:endnote w:id="9">
  ${para("<w:r><w:endnoteRef/></w:r>" + run(" endbody"))}</w:endnote></w:endnotes>`;

function listDocx(numbering: string): Buffer {
  const rel = (id: string, type: string, target: string, mode = "") =>
    `<Relationship Id="${id}" Type="${R}/${type}" Target="${target}"${mode}/>`;
  const external = ' TargetMode="External"';
  return docx(
    LIST_BODY,
    LIST_STYLES,
    { "word/numbering.xml": numbering, "word/endnotes.xml": ENDNOTES },
    rel("r4", "numbering", "numbering.xml") +
      rel("r5", "endnotes", "endnotes.xml") +
      rel("rExt", "hyperlink", "https://example.com/page", external) +
      rel("rJs", "hyperlink", "javascript:alert(1)", external),
  );
}

type Link = { toPage: number; x: number; y: number; dx: number; dy: number; destY: number; value: string };

async function pageLinks(path: string, pageNo: number, settings = ""): Promise<Link[]> {
  const appdata = writeAppdata("docx-rendering", `UiLanguage = en\nRestoreSession = false\n${settings}`);
  const [code, out] = await runControlCommand(EXE, ControlCommand.TestPageLinks, [path, pageNo], ["-appdata", appdata]);
  check(code === 0, `links of page ${pageNo}`, out);
  const re = /page=(-?\d+) src=([^,]+),([^,]+),([^,]+),(\S+) dest=[^,]+,([^,]+),\S+ value=(.*)/g;
  return [...String(out).matchAll(re)].map((m) => ({
    toPage: Number(m[1]),
    x: Number(m[2]),
    y: Number(m[3]),
    dx: Number(m[4]),
    dy: Number(m[5]),
    destY: Number(m[6]),
    value: m[7]!.trim(),
  }));
}

// the link over a run of text
function linkAt(links: Link[], r: Line): Link | undefined {
  const x = (r.x0 + r.x1) / 2;
  const y = r.y - 3;
  return links.find((l) => x >= l.x && x <= l.x + l.dx && y >= l.y && y <= l.y + l.dy);
}

// the line of text a run is in
const lineOf = (runs: Line[], r: Line) =>
  runs
    .filter((o) => o.page === r.page && near(o.y, r.y, 0.5))
    .map((o) => o.text)
    .join("");

async function checkLists(path: string): Promise<void> {
  const runs = await textRuns(path);
  const all = runs.map((r) => r.text).join("\n");
  const marked = (text: string, marker: string, x?: number) => {
    const r = find(runs, text);
    const line = lineOf(runs, r).replace(/\s+/g, " ");
    check(line === `${marker} ${text}`, `marker of '${text}' is '${marker}'`, line);
    if (x !== undefined) {
      // left indent x, the marker hangs 18pt to the left of it
      check(near(r.x0, LEFT + x), `'${text}' starts at its indent`, r.x0);
      const m = runs.find((o) => o.text.trim() === marker && near(o.y, r.y, 0.5));
      check(!!m && near(m.x0, LEFT + x - 18), `marker of '${text}' hangs`, m);
    }
  };
  marked("one", "1.", 36);
  marked("sub", "a)", 72);
  marked("deep", "(i)", 108);
  marked("deeper", "(ii)");
  marked("subb", "b)");
  marked("two", "2.");
  marked("suba", "a)");
  marked("five", "5.");
  marked("six", "6.");
  marked("bystyle", "7.", 36);
  check(lineOf(runs, find(runs, "unlisted")) === "unlisted", "numId 0 switches numbering off", all);
  check(near(find(runs, "unlisted").x0, LEFT), "numId 0 has no indent", find(runs, "unlisted").x0);
  marked("lettered", "A.", 36);
  marked("linked", "B.", 36);
  marked("bulleted", "\u{2022}", 36);
  check(!/Symbol/.test(find(runs, "\u{2022}").font), "bullet is not in the symbol font", find(runs, "\u{2022}").font);
  check(all.includes("cyclic"), "cyclic numStyleLink", all);
  marked("roman", "I");
  marked("legal", "1.1");
  marked("chinese", "\u{4e00}\u{767e}\u{96f6}\u{4e94}");
  marked("nth", "12th");
  marked("circled", "\u{2460}");
  check(all.includes("ifresult") && !all.includes("nestedcode"), "a field inside an instruction is hidden", all);
  // a right aligned marker ends where the hanging indent starts
  marked("righta", "1.");
  check(near(find(runs, "righta").x0, LEFT + 36), "text after a right aligned marker", find(runs, "righta").x0);
  const right = runs.find((r) => r.text.trim() === "1." && near(r.y, find(runs, "righta").y, 0.5));
  check(near(right?.x1 ?? 0, LEFT + 18), "right aligned marker", right);
  check(all.includes("\u{2192}"), "mapped w:sym", all);
  check(lineOf(runs, find(runs, "Alpha")).replace(/\s+/g, " ") === "Part 1 Alpha", "numbered heading", all);

  check(!all.includes("HYPER") && !all.includes("PAGEREF"), "field codes are hidden", all);
  check(lineOf(runs, find(runs, "after")) === "fieldlink after", "field result", all);
  check(all.split("entry 77").length === 2, "nested field result, once", all);
  check(all.includes("badlink"), "text of a dropped link", all);
  checkFont(runs, "extlink", /Sans(?!.*Bold)/, 12, "#000000");

  const links = await pageLinks(path, 1);
  const value = (text: string) => linkAt(links, find(runs, text))?.value;
  check(value("extlink") === "https://example.com/page#frag", "external link with anchor", links);
  check(value("fieldlink") === "https://example.org/f", "HYPERLINK field", links);
  check(value("maillink") === "mailto:a@example.com", "fldSimple HYPERLINK", links);
  check(
    !links.some((l) => l.value.includes("javascript")) && !linkAt(links, find(runs, "badlink")),
    "javascript",
    links,
  );
  check(!linkAt(links, find(runs, "after")), "a field's link ends with it", links);
  const spot = find(runs, "thespot");
  check(spot.page === 2, "bookmarked paragraph is on page 2", spot.page);
  for (const text of ["golink", "entry 77"]) {
    const l = linkAt(links, find(runs, text));
    check(!!l && l.toPage === 2 && l.destY >= 0 && l.destY < 20, `'${text}' goes to the bookmark`, l);
  }

  // footnotes are numbered 1, 2 ... and endnotes i, ii ...
  find(runs, "1 footbody");
  find(runs, "i endbody");
  const cited = find(runs, "cited");
  const ended = find(runs, "ended");
  const back = await pageLinks(path, 2);
  const notes: [Line, string][] = [
    [cited, "1 footbody"],
    [ended, "i endbody"],
  ];
  for (const [i, [ref, body]] of notes.entries()) {
    const num = runs.find((r) => r.page === 1 && near(r.x0, ref.x1, 1) && near(r.y, ref.y, 8) && r !== ref)!;
    check(num?.text === ["1", "i"][i], `reference after '${ref.text}'`, all);
    const to = num && linkAt(links, num);
    check(to?.toPage === 2, `reference of ${body} links to the note`, links);
    const line = find(runs, body);
    // over the number at the start of the note
    const from = linkAt(back, { ...line, x1: line.x0 + 2 });
    check(from?.toPage === 1, `number of ${body} links back`, back);
  }

  // a thin rule between the text and the notes
  const ppm = await draw("ppm", path, 2);
  const header = /^P6\n(\d+) (\d+)\n255\n/.exec(ppm.subarray(0, 32).toString("latin1"))!;
  let rule = false;
  for (let y = Math.ceil(spot.y + 4); y < find(runs, "1 footbody").y - 10 && !rule; y++) {
    rule = [LEFT + 1, LEFT + 70, LEFT + 140].every((x) => ppm[header[0].length + (y * PAGE_W + x) * 3]! < 200);
  }
  check(rule, "rule above the notes");

  const appdata = writeAppdata("docx-rendering", "UiLanguage = en\nRestoreSession = false\n");
  const [code, toc] = await runControlCommand(EXE, ControlCommand.TestGetToc, [path], ["-appdata", appdata]);
  check(code === 0 && /Part 1\s+Alpha/.test(String(toc)), "heading number is in the outline", toc);
}

// tables
const cell = (content: string, pr = "") => `<w:tc><w:tcPr>${pr}</w:tcPr>${content}</w:tc>`;
const tc = (text: string, pr = "") => cell(para(run(text)), pr);
const tr = (cells: string, pr = "") => `<w:tr><w:trPr>${pr}</w:trPr>${cells}</w:tr>`;
const grid = (...w: number[]) => `<w:tblGrid>${w.map((x) => `<w:gridCol w:w="${x * 20}"/>`).join("")}</w:tblGrid>`;
const tbl = (pr: string, g: string, rows: string) => `<w:tbl><w:tblPr>${pr}</w:tblPr>${g}${rows}</w:tbl>`;
const lines = ["top", "left", "bottom", "right", "insideH", "insideV"]
  .map((s) => `<w:${s} w:val="single" w:sz="8" w:color="000000"/>`)
  .join("");
const BORDERS = `<w:tblBorders>${lines}</w:tblBorders>`;
const span = (n: number) => `<w:gridSpan w:val="${n}"/>`;
const VSTART = '<w:vMerge w:val="restart"/>';
const VCONT = "<w:vMerge/>";

const TABLE_STYLES = STYLES.replace(
  "</w:styles>",
  `<w:style w:type="table" w:styleId="Fancy"><w:name w:val="Fancy"/><w:tblPr>${BORDERS}</w:tblPr>
  <w:tblStylePr w:type="firstRow"><w:rPr><w:b/></w:rPr><w:tcPr><w:shd w:val="clear" w:fill="FF0000"/></w:tcPr></w:tblStylePr>
  <w:tblStylePr w:type="band1Horz"><w:tcPr><w:shd w:val="clear" w:fill="00FF00"/></w:tcPr></w:tblStylePr></w:style></w:styles>`,
);

const TABLE_BODY = [
  para(run("before")),
  tbl(
    BORDERS,
    grid(100, 150, 80),
    tr(tc("a1") + tc("b1") + tc("c1")) +
      tr(tc("spanned", span(2)) + tc("merged", VSTART + '<w:vAlign w:val="center"/>')) +
      tr(tc("a3") + tc("b3") + tc("", VCONT)) +
      tr(tc("a4") + tc("b4") + tc("", VCONT)),
  ),
  para(run("bare")),
  tbl("", grid(100, 100), tr(tc("n1") + tc("n2")) + tr(tc("n3") + tc("n4"))),
  para(run("styled")),
  tbl(
    '<w:tblStyle w:val="Fancy"/><w:tblLook w:val="04A0"/>',
    grid(100, 100),
    tr(tc("head") + tc("h2")) + tr(tc("band") + tc("x2")) + tr(tc("plainrow") + tc("x3")),
  ),
  para(run("unstyled")),
  tbl(
    '<w:tblStyle w:val="Fancy"/><w:tblLook w:firstRow="0" w:noHBand="1"/>',
    grid(100, 100),
    tr(tc("nohead") + tc("o2")),
  ),
  para(run("margins")),
  tbl(
    BORDERS + '<w:tblCellMar><w:left w:w="400" w:type="dxa"/></w:tblCellMar>',
    grid(100, 100),
    tr(tc("m1") + tc("m2", '<w:tcMar><w:left w:w="800" w:type="dxa"/></w:tcMar>')),
  ),
  para(run("centred")),
  tbl(
    BORDERS + '<w:jc w:val="center"/>',
    grid(60, 60),
    tr(tc("high") + tc("low", '<w:vAlign w:val="center"/>'), '<w:trHeight w:val="800"/>'),
  ),
  para(run("nested")),
  tbl(
    BORDERS,
    grid(200, 100),
    tr(cell(tbl(BORDERS, grid(50, 50), tr(tc("in1") + tc("in2"))) + para("")) + tc("outer")),
  ),
  para(run("wide")),
  tbl(BORDERS, grid(300, 300, 300), tr(tc("w1") + tc("w2") + tc("w3"))),
  para(run("linked")),
  tbl(
    BORDERS,
    grid(200),
    tr(cell(para(run("item"), numPr(1)) + para(`<w:hyperlink r:id="rExt">${run("celllink")}</w:hyperlink>`))),
  ),
].join("\n");

const nest = (n: number): string =>
  n ? tbl(BORDERS, grid(300), tr(cell(para(run(`level${n}`)) + nest(n - 1) + para("")))) : para(run("innermost"));

const LONG_BODY = [
  tbl(
    BORDERS,
    grid(100, 200),
    tr(tc("label ".repeat(30), VSTART) + tc("r1")) + tr(tc("", VCONT) + tc("r2")) + tr(tc("under") + tc("r3")),
  ),
  // no grid, spans that don't add up, a continuation of nothing
  tbl(
    BORDERS,
    "",
    tr(tc("bad1", span(9)) + tc("bad2", VCONT)) +
      tr(tc("bad3")) +
      tr(tc("bad4", span(-3)) + tc("bad5") + tc("bad6"), '<w:gridBefore w:val="2"/>') +
      para(run("stray")),
  ),
  tbl(BORDERS, "", tr(tc("huge1", span(99999999)) + tc("huge2"))),
  nest(12),
  tbl(
    BORDERS,
    grid(100),
    tr(
      cell(
        para(run("pb1") + '<w:r><w:br w:type="page"/></w:r>' + run("pb2")) + para(run("pb3"), "<w:pageBreakBefore/>"),
      ),
    ) +
      tr(tc("gone"), '<w:del w:id="5"/>') +
      `<w:sdt><w:sdtContent>${tr(tc("sdtrow"), '<w:ins w:id="6"/>')}</w:sdtContent></w:sdt>`,
  ),
  tbl(BORDERS, grid(100, 100), Array.from({ length: 60 }, (_, i) => tr(tc(`row${i}`) + tc(`val${i}`))).join("")),
].join("\n");

type Pixels = (x: number, y: number) => [number, number, number];

async function pixels(src: string, page = 1): Promise<Pixels> {
  const ppm = await draw("ppm", src, page);
  const header = /^P6\n(\d+) (\d+)\n255\n/.exec(ppm.subarray(0, 32).toString("latin1"))!;
  return (x, y) => {
    const i = header[0].length + (Math.floor(y) * PAGE_W + Math.floor(x)) * 3;
    return [ppm[i]!, ppm[i + 1]!, ppm[i + 2]!];
  };
}

// a line within 1.5 pt of the point
const lineAt = (px: Pixels, x: number, y: number, vertical: boolean) =>
  [-1.5, -0.5, 0.5, 1.5].some((d) => px(vertical ? x + d : x, vertical ? y : y + d)[0] < 160);

async function checkTables(path: string): Promise<void> {
  const runs = await textRuns(path);
  const at = (text: string) => find(runs, text);
  const px = await pixels(path);
  // text starts after the 1pt border and Word's 5.4pt cell margin
  const inset = 6.4;
  const column = (text: string, x: number) =>
    check(near(at(text).x0, LEFT + x + inset), `column of '${text}'`, at(text).x0);

  column("a1", 0);
  column("b1", 100);
  column("c1", 250);
  column("merged", 250);
  // the empty cells merged into it add no height
  check(near(at("a4").y - at("a3").y, at("a3").y - at("spanned").y, 2), "even rows", [at("a3").y, at("a4").y]);
  check(lineAt(px, LEFT + 100.5, at("a1").y - 4, true), "border between columns");
  check(!lineAt(px, LEFT + 100.5, at("spanned").y - 4, true), "gridSpan has no line inside");
  const middle = (at("spanned").y + at("a4").y) / 2;
  check(near(at("merged").y, middle, 3), "vMerge: centred over its rows", [at("merged").y, middle]);
  // the line above row a4 stops at the merged cell
  const above = at("a4").y - 11;
  const rule = (x: number) => [-3, -2, -1, 0, 1, 2].some((d) => px(x, above + d)[0] < 160);
  check(rule(LEFT + 60), "border between rows", above);
  check(!rule(LEFT + 310), "vMerge has no line inside");

  check(at("n2").x0 > LEFT + 90, "table without borders is a table", at("n2").x0);
  const bare = at("n1");
  let dark = 0;
  for (let y = bare.y - 11; y < at("n3").y + 4; y++) {
    dark += px(LEFT + 100.5, y)[0] < 160 || px(LEFT + 0.5, y)[0] < 160 ? 1 : 0;
  }
  check(dark === 0, "no borders unless asked for", dark);

  const red = (r: Line) => {
    const [a, b, c] = px(r.x1 + 4, r.y - 4);
    return a > 200 && b < 80 && c < 80;
  };
  check(/Bold/.test(at("head").font) && red(at("head")), "first row is bold and red", at("head").font);
  const [gr, gg] = px(at("band").x1 + 4, at("band").y - 4);
  check(gr < 80 && gg > 200, "banded row", [gr, gg]);
  check(px(at("plainrow").x1 + 4, at("plainrow").y - 4)[0] > 200, "the other band");
  check(!/Bold/.test(at("nohead").font) && !red(at("nohead")), "tblLook switches the first row off", at("nohead"));

  check(near(at("m1").x0, LEFT + 1 + 20), "table cell margin", at("m1").x0);
  check(near(at("m2").x0, LEFT + 100 + 1 + 40), "cell's own margin", at("m2").x0);

  column("high", (RIGHT - LEFT - 120) / 2);
  check(near(at("low").y - at("high").y, (40 - 14.4) / 2, 3), "vertical centring", at("low").y - at("high").y);
  check(near(at("centred").y + 30, at("nested").y - 26, 12), "row height", at("nested").y - at("centred").y);

  check(at("in1").y === at("outer").y || near(at("in1").y, at("outer").y, 3), "nested table row");
  check(near(at("in2").x0 - at("in1").x0, 50), "nested columns", at("in2").x0 - at("in1").x0);
  column("outer", 200);
  check(lineAt(px, LEFT + 1 + 5.4 + 50.5, at("in1").y - 4, true), "nested border");
  check(at("wide").y - at("in1").y < 28, "no empty line after a nested table", at("wide").y - at("in1").y);

  const third = (RIGHT - LEFT) / 3;
  column("w2", third);
  column("w3", 2 * third);
  check(lineAt(px, RIGHT - 0.5, at("w1").y - 4, true), "wide table ends at the right margin");

  check(
    runs.some((r) => r.text.trim() === "1."),
    "list in a cell",
  );
  const links = await pageLinks(path, 1);
  check(linkAt(links, at("celllink"))?.value === "https://example.com/page", "link in a cell", links);
}

async function checkLongTables(path: string): Promise<void> {
  const runs = await textRuns(path);
  const at = (text: string) => find(runs, text);
  const all = runs.map((r) => r.text.trim());
  const has = (text: string) => all.includes(text);

  // no hole between the rows of a tall merged cell
  const labels = runs.filter((r) => r.text.startsWith("label"));
  const lastLabel = labels[labels.length - 1]!;
  check(at("r2").y - lastLabel.y < 30 && at("r2").y > at("r1").y + 30, "tall merged cell", [at("r2").y, lastLabel.y]);
  check(near(at("under").y - at("r2").y, 15.4, 3), "row after a merged cell", at("under").y - at("r2").y);
  const px = await pixels(path);
  let hole = 0;
  for (let y = at("r1").y; y < at("r2").y; y += 3) hole += lineAt(px, LEFT + 299.5, y, true) ? 0 : 1;
  check(hole === 0, "no hole beside a tall merged cell", hole);

  for (const text of ["bad1", "bad2", "bad3", "bad4", "bad5", "bad6", "stray", "huge1", "huge2", "innermost"]) {
    check(has(text), `'${text}' is kept`, all);
  }
  check(at("bad4").x0 > LEFT + 20 && near(at("bad4").y, at("bad6").y, 1), "gridBefore", at("bad4"));
  for (let i = 1; i <= 12; i++) check(has(`level${i}`), `nested level ${i}`);
  check(at("pb1").page === at("pb3").page, "a page break in a cell doesn't split the table", all);
  check(!has("gone") && has("sdtrow"), "deleted and inserted rows", all);
  for (let i = 0; i < 60; i++) check(has(`row${i}`) && has(`val${i}`), `row ${i}`);
  check(at("row59").page > at("row0").page, "table over two pages", [at("row0").page, at("row59").page]);
}

// entry names with backslashes, as some tools write them
async function checkBackslashNames(): Promise<void> {
  const path = tmpPath("docx-rendering-backslash.docx");
  const entries = {
    "_rels\\.rels": `<Relationships xmlns="${PKG}"><Relationship Id="r1" Type="${R}/officeDocument" Target="word/document.xml"/></Relationships>`,
    "word\\document.xml": `<w:document xmlns:w="${W}"><w:body>${para(run("slashed"))}${SECT}</w:body></w:document>`,
  };
  writeFileSync(path, makeZip(Object.entries(entries).map(([name, xml]) => ({ name, data: Buffer.from(xml) }))));
  find(await textRuns(path), "slashed");
  const size = await appPageSize(path, "");
  check(size[0] === PAGE_W && size[1] === PAGE_H, "backslash names: opened at its paper size", size);
}

// the size of page 1 as the app laid it out
async function appPageSize(path: string, settings: string): Promise<[number, number]> {
  const appdata = writeAppdata("docx-rendering", `UiLanguage = en\nRestoreSession = false\n${settings}`);
  let res: [number, number] = [0, 0];
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      const [code, out] = await client.request(ControlCommand.TestPageBoxes, [1]);
      const m = /engineMedia=[\d.]+,[\d.]+,([\d.]+),([\d.]+)/.exec(String(out));
      check(code === 0 && !!m, "page boxes", out);
      res = [Number(m![1]), Number(m![2])];
    },
    ["-appdata", appdata, path],
  );
  return res;
}

// images, sections and equations
type Rgb = [number, number, number];

const EMU = 12700;
const size = (w: number, h: number) => `cx="${w * EMU}" cy="${h * EMU}"`;
const relationship = (id: string, type: string, target: string, mode = "") =>
  `<Relationship Id="${id}" Type="${R}/${type}" Target="${target}"${mode}/>`;
const imageRel = (id: string, target: string) => relationship(id, "image", target);
const relsXml = (body: string) => `<Relationships xmlns="${PKG}">${body}</Relationships>`;

const picture = (blip: string, w: number, h: number) =>
  `<pic:pic><pic:blipFill>${blip}</pic:blipFill><pic:spPr><a:xfrm><a:ext ${size(w, h)}/></a:xfrm></pic:spPr></pic:pic>`;
const graphic = (content: string) => `<a:graphic><a:graphicData>${content}</a:graphicData></a:graphic>`;
const drawingOf = (content: string, w: number, h: number, kind = "inline", descr = "") =>
  `<w:drawing><wp:${kind}><wp:extent ${size(w, h)}/><wp:docPr id="1" name="p" descr="${descr}"/>${graphic(content)}</wp:${kind}></w:drawing>`;
const drawing = (id: string, w: number, h: number, kind = "inline") =>
  `<w:r>${drawingOf(picture(`<a:blip r:embed="${id}"/>`, w, h), w, h, kind)}</w:r>`;
const vmlPicture = (id: string, style: string) =>
  `<w:pict><v:shape style="${style}"><v:imagedata r:id="${id}"/></v:shape></w:pict>`;

// a 24-bit BMP of one color
function makeBmp(w: number, h: number, [r, g, b]: Rgb): Buffer {
  const row = Math.ceil((w * 3) / 4) * 4;
  const res = Buffer.alloc(54 + row * h);
  res.write("BM");
  res.writeUInt32LE(res.length, 2);
  res.writeUInt32LE(54, 10);
  res.writeUInt32LE(40, 14);
  res.writeInt32LE(w, 18);
  res.writeInt32LE(h, 22);
  res.writeUInt16LE(1, 26);
  res.writeUInt16LE(24, 28);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) res.set([b, g, r], 54 + y * row + x * 3);
  }
  return res;
}

// where a color is on a page: left, top, width, height
async function colorBox(px: Pixels, [r, g, b]: Rgb): Promise<number[] | undefined> {
  let x0 = PAGE_W,
    y0 = PAGE_H,
    x1 = 0,
    y1 = 0;
  for (let y = 0; y < PAGE_H; y++) {
    for (let x = 0; x < PAGE_W; x++) {
      const p = px(x, y);
      if (Math.abs(p[0] - r) < 8 && Math.abs(p[1] - g) < 8 && Math.abs(p[2] - b) < 8) {
        x0 = Math.min(x0, x);
        y0 = Math.min(y0, y);
        x1 = Math.max(x1, x + 1);
        y1 = Math.max(y1, y + 1);
      }
    }
  }
  return x1 > x0 ? [x0, y0, x1 - x0, y1 - y0] : undefined;
}

async function checkBox(px: Pixels, color: Rgb, what: string, w: number, h: number, x?: number): Promise<number[]> {
  const box = await colorBox(px, color);
  check(!!box && near(box[2]!, w, 2) && near(box[3]!, h, 2), `${what}: ${w} x ${h}`, box);
  if (x !== undefined) check(near(box![0]!, x, 2), `${what}: at ${x}`, box);
  return box!;
}

const RED: Rgb = [255, 0, 0];
const GREEN: Rgb = [0, 160, 0];
const BLUE: Rgb = [0, 0, 255];
const YELLOW: Rgb = [255, 220, 0];
const MAGENTA: Rgb = [255, 0, 255];
const CYAN: Rgb = [0, 200, 220];
const ORANGE: Rgb = [255, 128, 0];
const PURPLE: Rgb = [128, 0, 128];
const TEAL: Rgb = [0, 100, 100];

async function checkImages(): Promise<void> {
  const png = (color: Rgb) => makePng(40, 20, color);
  const images = {
    "word/media/red.png": png(RED),
    "word/media/green.png": png(GREEN),
    "word/media/blue.png": png(BLUE),
    "word/media/yellow.png": png(YELLOW),
    "word/media/magenta.png": png(MAGENTA),
    "word/media/cyan.png": png(CYAN),
    "word/media/a b.bmp": makeBmp(40, 20, ORANGE),
    "word/media/purple.png": png(PURPLE),
    "word/media/teal.png": png(TEAL),
  };
  const rels = [
    imageRel("red", "media/red.png"),
    imageRel("green", "media/green.png"),
    imageRel("blue", "/word/media/blue.png"),
    imageRel("yellow", "media/yellow.png"),
    imageRel("magenta", "media/magenta.png"),
    imageRel("cyan", "media/cyan.png"),
    imageRel("orange", "media/a%20b.bmp"),
    imageRel("teal", "media/teal.png"),
  ].join("");
  // two pictures side by side, in a group twice their coordinates
  const grouped = `<w:r>${drawingOf(
    `<wpg:wgp><wpg:grpSpPr><a:xfrm><a:ext ${size(80, 20)}/><a:chExt ${size(40, 10)}/></a:xfrm></wpg:grpSpPr>
      ${picture('<a:blip r:embed="teal"/>', 15, 10)}${picture('<a:blip r:embed="teal"/>', 15, 10)}</wpg:wgp>`,
    80,
    20,
  )}</w:r>`;
  const footnotes = `<w:footnotes xmlns:w="${W}" xmlns:r="${R}"><w:footnote w:id="7">${para(drawing("own", 50, 25))}</w:footnote></w:footnotes>`;
  const body = [
    para(drawing("red", 200, 100)),
    para(run("under")),
    para(drawing("green", 100, 50), '<w:jc w:val="center"/>'),
    para(run("before ") + drawing("blue", 30, 30) + run(" after")),
    para(drawing("yellow", 60, 30, "anchor")),
    para(`<w:r>${vmlPicture("magenta", "width:100pt;height:.5in")}</w:r>`),
    tbl(BORDERS, grid(100, 200), tr(cell(para(drawing("cyan", 600, 100))) + tc("beside"))),
    para(drawing("orange", 40, 20)),
    para(grouped),
    para(run("noted") + '<w:r><w:footnoteReference w:id="7"/></w:r>'),
  ].join("");
  const parts = {
    ...images,
    "word/footnotes.xml": footnotes,
    "word/_rels/footnotes.xml.rels": relsXml(imageRel("own", "media/purple.png")),
  };
  const path = tmpPath("docx-rendering-images.docx");
  writeFileSync(path, docx(body, STYLES, parts, rels));

  const runs = await textRuns(path);
  const px = await pixels(path);
  const red = await checkBox(px, RED, "inline picture", 200, 100, LEFT);
  check(near(red[1]!, 36, 2), "picture at the top margin", red);
  check(find(runs, "under").y > red[1]! + 100, "text under a picture", find(runs, "under").y);
  await checkBox(px, GREEN, "centered picture", 100, 50, (LEFT + RIGHT - 100) / 2);
  const blue = await checkBox(px, BLUE, "picture among text", 30, 30, find(runs, "before").x1);
  check(Math.abs(find(runs, "after").y - (blue[1]! + 30)) < 8, "picture stays in the line", [
    blue,
    find(runs, "after"),
  ]);
  await checkBox(px, YELLOW, "anchored picture", 60, 30, LEFT);
  await checkBox(px, MAGENTA, "VML picture", 100, 36, LEFT);
  // the cell's 100 pt less its margins and borders
  const cyan = await colorBox(px, CYAN);
  check(!!cyan && cyan[2]! > 80 && cyan[2]! < 92 && near(cyan[2]! / cyan[3]!, 6, 0.5), "picture fits its cell", cyan);
  await checkBox(px, ORANGE, "BMP with a space in its name", 40, 20, LEFT);
  // 15 x 10 in the group's units, twice that on the page
  await checkBox(px, TEAL, "pictures in a group", 60, 20, LEFT);
  await checkBox(px, PURPLE, "picture in a footnote", 50, 25, LEFT);

  // the app's CSS forces "height: auto" on images. Linked text beside and
  // below one tells where its edges are.
  const link = (text: string) => `<w:hyperlink r:id="web">${run(text)}</w:hyperlink>`;
  const app = tmpPath("docx-rendering-image-app.docx");
  const web = relationship("web", "hyperlink", "https://example.com/img", ' TargetMode="External"');
  const beside = para(drawing("red", 240, 120) + link("beside"));
  writeFileSync(app, docx(beside + para(link("below")), STYLES, images, rels + web));
  const [below, right] = (await pageLinks(app, 1)).sort((a, b) => a.x - b.x);
  check(!!right && near(right.x, LEFT + 240, 3), "width of a picture in the app", right);
  check(!!below && below.y >= 36 + 120 - 2 && below.y < 36 + 120 + 20, "height of a picture in the app", below);

  const wide = tmpPath("docx-rendering-image-wide.docx");
  writeFileSync(wide, docx(para(drawing("red", 1000, 500)), STYLES, images, rels));
  await checkBox(await pixels(wide), RED, "too wide a picture", RIGHT - LEFT, (RIGHT - LEFT) / 2, LEFT);
}

async function checkAlternateContent(): Promise<void> {
  const alternate = (choice: string, fallback: string) =>
    `<w:r><mc:AlternateContent><mc:Choice Requires="wps">${choice}</mc:Choice><mc:Fallback>${fallback}</mc:Fallback></mc:AlternateContent></w:r>`;
  const box = (text: string) => `<w:txbxContent>${para(run(text))}</w:txbxContent>`;
  const textbox = alternate(
    drawingOf(`<wps:wsp><wps:txbx>${box("boxed")}</wps:txbx></wps:wsp>`, 100, 30),
    `<w:pict><v:rect style="width:100pt;height:30pt"><v:textbox>${box("boxed")}</v:textbox></v:rect></w:pict>`,
  );
  const both = alternate(
    drawingOf(picture('<a:blip r:embed="red"/>', 100, 50), 100, 50),
    vmlPicture("red", "width:100pt;height:50pt"),
  );
  const onlyChoice = alternate(drawingOf(picture('<a:blip r:embed="green"/>', 80, 40), 80, 40), "");
  const images = { "word/media/red.png": makePng(40, 20, RED), "word/media/green.png": makePng(40, 20, GREEN) };
  const rels = imageRel("red", "media/red.png") + imageRel("green", "media/green.png");
  const path = tmpPath("docx-rendering-alternate.docx");
  writeFileSync(path, docx(para(textbox) + para(both) + para(onlyChoice), STYLES, images, rels));
  const runs = await textRuns(path);
  check(runs.filter((r) => r.text.trim() === "boxed").length === 1, "text box shown once", runs);
  const px = await pixels(path);
  await checkBox(px, RED, "one picture of two branches", 100, 50);
  await checkBox(px, GREEN, "Choice when Fallback is empty", 80, 40);
}

async function checkBadImages(): Promise<void> {
  // a real file a linked picture names: it must not be read
  const outside = tmpPath("docx-rendering-outside.png");
  writeFileSync(outside, makePng(40, 20, RED));
  const url = "file:///" + outside.replaceAll("\\", "/");
  const rels = [
    relationship("linked", "image", url, ' TargetMode="External"'),
    relationship("local", "image", outside.replaceAll("\\", "/"), ' TargetMode="External"'),
    imageRel("gone", "media/gone.png"),
    imageRel("emf", "media/drawing.emf"),
    imageRel("junk", "media/junk.png"),
    imageRel("cut", "media/cut.png"),
    imageRel("huge", "media/huge.png"),
  ].join("");
  const huge = makePng(1, 1, RED);
  huge.writeUInt32BE(100000, 16);
  huge.writeUInt32BE(100000, 20);
  const parts = {
    "word/media/drawing.emf": Buffer.from([1, 0, 0, 0, 88, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]),
    "word/media/junk.png": Buffer.from("this is not an image at all"),
    "word/media/cut.png": makePng(40, 20, RED).subarray(0, 45),
    "word/media/huge.png": huge,
  };
  const linked = (id: string) => `<w:r>${drawingOf(picture(`<a:blip r:link="${id}"/>`, 50, 50), 50, 50)}</w:r>`;
  const boxed = (id: string, descr: string) =>
    `<w:r>${drawingOf(picture(`<a:blip r:embed="${id}"/>`, 200, 60), 200, 60, "inline", descr)}</w:r>`;
  const body = [
    para(run("first")),
    para(linked("linked") + linked("local") + drawing("linked", 50, 50) + drawing("local", 50, 50) + run("kept")),
    para(boxed("emf", "a chart of things")),
    para(run("second")),
    para(boxed("gone", "")),
    para(boxed("junk", "") + boxed("cut", "") + boxed("huge", "") + boxed("nothing", "")),
    para(run("last")),
  ].join("");
  const path = tmpPath("docx-rendering-bad-images.docx");
  writeFileSync(path, docx(body, STYLES, parts, rels));
  const runs = await textRuns(path);
  for (const text of ["first", "kept", "second", "last"]) find(runs, text);
  const px = await pixels(path);
  check(!(await colorBox(px, RED)), "a linked picture isn't read", await colorBox(px, RED));
  // the EMF keeps its space, with its description
  const between = find(runs, "second").y - find(runs, "kept").y;
  check(between > 60 && between < 100, "space of a picture that can't be shown", between);
  let dark = 0;
  const top = find(runs, "kept").y;
  for (let y = top + 6; y < top + 22; y++) {
    for (let x = LEFT + 3; x < LEFT + 90; x++) dark += px(x, y)[0] < 140 ? 1 : 0;
  }
  check(dark > 40, "its description is in the box", dark);
  check(near(px(LEFT + 100, top + 40)[0], 0xf4, 3), "the box is filled", px(LEFT + 100, top + 40));
}

async function checkSections(): Promise<void> {
  const sect = (type: string) => SECT.replace("<w:pgSz", `${type ? `<w:type w:val="${type}"/>` : ""}<w:pgSz`);
  // a type is read from the section that begins
  const types = ["", "continuous", "nextPage", "evenPage", "oddPage", "", "continuous"];
  const body = types.map((type, i) => para(run(`part${i}`), i < types.length - 1 ? sect(type) : "")).join("");
  const path = tmpPath("docx-rendering-sections.docx");
  const bytes = docx(body, STYLES);
  writeFileSync(path, bytes);
  const pages = (await textRuns(path)).filter((r) => r.text.startsWith("part")).map((r) => r.page);
  // part6 is in the section docx() adds, of no type: it is the sixth's next
  check(pages.join() === "1,1,2,3,4,5,6", "pages the sections start on", pages);
  const last = tmpPath("docx-rendering-continuous.docx");
  writeFileSync(last, docx(para(run("part0"), sect("")) + para(run("part1")) + sect("continuous"), STYLES));
  const both = (await textRuns(last)).filter((r) => r.text.startsWith("part")).map((r) => r.page);
  check(both.join() === "1,1", "a continuous last section", both);
}

async function checkEquations(): Promise<void> {
  const mr = (text: string) => `<m:r><m:t>${text}</m:t></m:r>`;
  const math = (content: string) => `<m:oMathPara><m:oMath>${content}</m:oMath></m:oMathPara>`;
  const body = [
    para(run("A: ") + math(`<m:f><m:num>${mr("a+b")}</m:num><m:den>${mr("c")}</m:den></m:f>`)),
    para(run("B: ") + math(`<m:sSup><m:e>${mr("x")}</m:e><m:sup>${mr("2")}</m:sup></m:sSup>`)),
    para(
      run("C: ") +
        math(
          `<m:d><m:e>${mr("y")}</m:e></m:d><m:rad><m:deg/><m:e>${mr("z")}</m:e></m:rad>
           <m:nary><m:naryPr><m:chr m:val="∑"/></m:naryPr><m:sub>${mr("i")}</m:sub><m:sup>${mr("n")}</m:sup><m:e>${mr("k")}</m:e></m:nary>`,
        ),
    ),
  ].join("");
  const path = tmpPath("docx-rendering-math.docx");
  writeFileSync(path, docx(body, STYLES));
  const runs = await textRuns(path);
  const all = runs.map((r) => r.text).join("|");
  check(all.includes("(a+b)/c"), "fraction", all);
  const two = runs.find((r) => r.text === "2");
  check(!!two && two.size < 10 && all.includes("B: x|2"), "superscript", runs);
  check(all.includes("(y)√z∑|i|n|k"), "delimiters, root and sum", all);
}

// files made to be slow: each is converted well within the limit
async function checkHostile(): Promise<void> {
  const limit = EXE.includes("asan") ? 60_000 : 20_000;
  const convert = async (name: string, data: Buffer) => {
    const path = tmpPath(`docx-rendering-${name}.docx`);
    const out = tmpPath(`docx-rendering-${name}.ppm`);
    writeFileSync(path, data);
    const args = ["draw", "-r", "18", "-W", String(PAGE_W), "-H", String(PAGE_H), "-o", out, path, "1"];
    const proc = Bun.spawn([EXE, ...args], { stdout: "ignore", stderr: "ignore" });
    const timer = setTimeout(() => proc.kill(), limit);
    const code = await proc.exited;
    clearTimeout(timer);
    check(code === 0, `${name}: converted within ${limit / 1000} s`, code);
  };
  const junk = "<w:x/>".repeat(100_000);
  const rows = (n: number) => Array.from({ length: n }, (_, i) => tr(tc(`r${i}`))).join("");
  const tableStyle = (body: string) => `<w:styles xmlns:w="${W}">${style("T", "T", body, 'w:type="table"')}</w:styles>`;
  const styled = (n: number) => tbl('<w:tblStyle w:val="T"/>', grid(100), rows(n));
  const long = "1".repeat(8_000_000);

  // merged cells make rows that have to go, each continuing the column
  const wideRow = (merge: string) => tr(tc("", merge).repeat(64));
  await convert("merged", docx(tbl("", "", wideRow(VSTART) + wideRow(VCONT).repeat(7000)), STYLES));
  await convert("conditions", docx(styled(3000), tableStyle('<w:tblStylePr w:type="other"/>'.repeat(100_000))));
  await convert("style-children", docx(styled(3000), tableStyle(`<w:rPr>${junk}</w:rPr>`)));
  await convert("table-children", docx(tbl(junk.repeat(20), grid(100), rows(3000)), STYLES));
  await convert("long-value", docx(styled(3000), tableStyle(`<w:rPr><w:sz w:val="${long}"/></w:rPr>`)));
  const listed = para(run("x"), numPr(1)).repeat(20_000);
  const numbering = `<w:numbering xmlns:w="${W}">${abstractNum(1, `<w:lvl w:ilvl="0">${junk}</w:lvl>`)}${num(1, 1)}</w:numbering>`;
  const numbered = relationship("r4", "numbering", "numbering.xml");
  await convert("level-children", docx(listed, STYLES, { "word/numbering.xml": numbering }, numbered));
  const links = `<w:p>${`<w:hyperlink r:id="far">${run("x")}</w:hyperlink>`.repeat(80_000)}</w:p>`;
  const far = relationship("far", "hyperlink", "https://example.com/" + long, ' TargetMode="External"');
  await convert("long-link", docx(links, STYLES, {}, far));
}

function writeDocx(name: string, data: Buffer): string {
  const path = tmpPath(`docx-rendering-${name}.docx`);
  writeFileSync(path, data);
  return path;
}

const hyperlinkRel = (id: string, target: string) =>
  `<Relationship Id="${id}" Type="${R}/hyperlink" Target="${target}" TargetMode="External"/>`;
const numberingRel = `<Relationship Id="r4" Type="${R}/numbering" Target="numbering.xml"/>`;
const hyperField = (code: string, text: string) =>
  fld("begin") + instr(` HYPERLINK ${code} `) + fld("separate") + run(text) + fld("end");

// a ...Chars indent of 0 cancels the character indent, not the indent
async function checkCharIndents(): Promise<void> {
  const styles = STYLES.replace(
    "</w:styles>",
    `${style("Chars", "Chars", '<w:pPr><w:ind w:left="720" w:leftChars="200"/></w:pPr>')}</w:styles>`,
  );
  const body = [
    para(run("cancelhang"), `${numPr(1)}<w:ind w:firstLineChars="0"/>`),
    para(run("cancelleft"), `${numPr(1)}<w:ind w:leftChars="0"/>`),
    para(run("keepleft"), '<w:ind w:left="720" w:leftChars="0"/>'),
    para(run("stylecancel"), '<w:pStyle w:val="Chars"/><w:ind w:leftChars="0"/>'),
    para(run("keepfirst"), '<w:ind w:firstLine="360" w:hangingChars="0"/>'),
  ].join("");
  const path = writeDocx("chars", docx(body, styles, { "word/numbering.xml": NUMBERING }, numberingRel));
  const runs = await textRuns(path);
  const at = (text: string) => find(runs, text).x0 - LEFT;
  for (const text of ["cancelhang", "cancelleft"]) {
    check(near(at(text), 36), `'${text}' starts at the level's indent`, at(text));
    const marker = runs.find((r) => /^\d\.$/.test(r.text.trim()) && near(r.y, find(runs, text).y, 0.5));
    check(!!marker && near(marker.x0, LEFT + 18), `marker of '${text}' hangs`, marker);
  }
  check(near(at("keepleft"), 36), "leftChars 0 keeps left", at("keepleft"));
  check(near(at("stylecancel"), 36), "leftChars 0 over a style's", at("stylecancel"));
  check(near(at("keepfirst"), 18), "hangingChars 0 keeps firstLine", at("keepfirst"));
}

// a debug build asserts in fz_strncasecmp on a name that doesn't start with ASCII
async function checkNonAsciiNames(): Promise<void> {
  const styles = STYLES.replace("</w:styles>", `${style("Uml", "\u{dc}berschrift", "")}</w:styles>`);
  const body = [
    para(run("umlstyle"), '<w:pStyle w:val="Uml"/>'),
    para(`<w:hyperlink r:id="rOdd">${run("oddscheme")}</w:hyperlink>`),
    para(hyperField('"\u{e9}:x"', "oddfield")),
    para(fld("begin") + instr(" \u{c9}CHO ") + fld("separate") + run("oddcode") + fld("end")),
  ].join("");
  const path = writeDocx("nonascii", docx(body, styles, {}, hyperlinkRel("rOdd", "\u{fc}nknown:thing")));
  const runs = await textRuns(path);
  for (const text of ["umlstyle", "oddscheme", "oddfield", "oddcode"]) {
    find(runs, text);
  }
}

// a UNC path in a field, and #name targets that are bookmarks
async function checkLinkTargets(): Promise<void> {
  const body = [
    para(`<w:hyperlink r:id="rHash">${run("hashrel")}</w:hyperlink>`),
    para(hyperField('"#spot"', "hashfield")),
    para(`<w:fldSimple w:instr=" HYPERLINK &quot;#spot&quot; ">${run("hashsimple")}</w:fldSimple>`),
    para(hyperField(String.raw`"\\\\server\\share\\a 100% #1.docx"`, "uncfield")),
    para(hyperField(String.raw`"\\\\server\\share\\file.docx"`, "uncplain")),
    '<w:bookmarkStart w:id="1" w:name="spot"/>',
    para(run("thespot"), "<w:pageBreakBefore/>"),
  ].join("");
  const path = writeDocx("targets", docx(body, STYLES, {}, hyperlinkRel("rHash", "#spot")));
  const runs = await textRuns(path);
  const links = await pageLinks(path, 1);
  for (const text of ["hashrel", "hashfield", "hashsimple"]) {
    const l = linkAt(links, find(runs, text));
    check(!!l && l.toPage === 2, `'${text}' goes to the bookmark`, links);
  }
  const value = (text: string) => linkAt(links, find(runs, text))?.value;
  check(value("uncplain") === String.raw`\\server\share\file.docx`, "UNC path", links);
  check(value("uncfield") === String.raw`\\server\share\a 100% #1.docx`, "UNC path with % and #", links);
}

// the user's line spacing overrides inline line heights
async function checkLineSpacing(): Promise<void> {
  const numbering = `<w:numbering xmlns:w="${W}">${abstractNum(
    1,
    '<w:lvl w:ilvl="0"><w:start w:val="1"/><w:numFmt w:val="decimal"/><w:lvlText w:val="%1."/>' +
      '<w:pPr><w:ind w:left="1440" w:hanging="1440"/></w:pPr></w:lvl>',
  )}${num(1, 1)}</w:numbering>`;
  const linked = (name: string, ppr = "") => para(hyperField(`"https://e.org/${name}"`, name), ppr);
  const cell = `<w:tc><w:tcPr><w:gridSpan w:val="2"/></w:tcPr>${linked("incell")}</w:tc>`;
  const body = [
    linked("item1", numPr(1)),
    linked("item2", numPr(1)),
    linked("plain1"),
    linked("plain2"),
    `<w:tbl><w:tblGrid><w:gridCol w:w="2000"/><w:gridCol w:w="2000"/></w:tblGrid><w:tr>${cell}</w:tr></w:tbl>`,
  ].join("");
  const path = writeDocx("spacing", docx(body, STYLES, { "word/numbering.xml": numbering }, numberingRel));
  const links = await pageLinks(path, 1, "EBookUI [\n\tLineSpacing = 1.5\n]\n");
  const y = (name: string) => links.find((l) => l.value.endsWith(name))!.y;
  const pitch = y("plain2") - y("plain1");
  check(near(pitch, 18), "user line spacing", pitch);
  check(near(y("item2") - y("item1"), pitch), "list line height", y("item2") - y("item1"));
  check(near(y("plain1") - y("item2"), pitch), "height of the last list line", y("plain1") - y("item2"));
  check(near(y("incell") - y("plain2"), pitch), "a table's sizing row has no height", y("incell") - y("plain2"));
}

// a note with its own mark doesn't use up a number
async function checkNoteMarks(): Promise<void> {
  const note = (id: number, body: string) => `<w:footnote w:id="${id}">${para(body)}</w:footnote>`;
  const ref = "<w:r><w:footnoteRef/></w:r>";
  const notes = `<w:footnotes xmlns:w="${W}">${note(7, ref + run(" firstbody"))}
    ${note(8, run("* starbody"))}${note(10, ref + run(" lastbody"))}</w:footnotes>`;
  const cite = (id: number, extra = "") => `<w:r><w:footnoteReference w:id="${id}"${extra}/></w:r>`;
  const body = [
    para(run("aaa") + cite(7)),
    para(run("bbb") + cite(8, ' w:customMarkFollows="1"') + run("*")),
    para(run("ccc") + cite(10)),
  ].join("");
  const path = writeDocx("notemarks", docx(body, STYLES, { "word/footnotes.xml": notes }));
  const runs = await textRuns(path);
  const all = runs.map((r) => r.text);
  const lines = all.join("");
  check(lines.includes("ccc2"), "number after a custom mark", all);
  find(runs, "2 lastbody");
  find(runs, "* starbody");
}

// text boxes of hidden runs and of field instructions are hidden too
async function checkHiddenBoxes(): Promise<void> {
  const box = (text: string) =>
    `<w:pict xmlns:v="urn:schemas-microsoft-com:vml"><v:shape style="width:100pt;height:50pt">
      <v:textbox><w:txbxContent>${para(run(text))}</w:txbxContent></v:textbox></v:shape></w:pict>`;
  const body = [
    para(run("seen") + `<w:r><w:rPr><w:vanish/></w:rPr>${box("hiddenbox")}</w:r>`),
    para(
      fld("begin") + instr(" QUOTE ") + `<w:r>${box("codebox")}</w:r>` + fld("separate") + run("result") + fld("end"),
    ),
    para(`<w:r>${box("shownbox")}</w:r>`),
  ].join("");
  const all = (await textRuns(writeDocx("boxes", docx(body, STYLES)))).map((r) => r.text).join("\n");
  check(all.includes("shownbox") && all.includes("result"), "text box", all);
  check(!all.includes("hiddenbox"), "text box of a hidden run", all);
  check(!all.includes("codebox"), "text box in a field instruction", all);
}

// a 2x2 block merged with hMerge and vMerge
async function checkBlockMerge(): Promise<void> {
  const bottom = '<w:vAlign w:val="bottom"/>';
  const rows = [
    tr(
      tc("big", '<w:vMerge w:val="restart"/><w:hMerge w:val="restart"/>' + bottom) +
        tc("", '<w:vMerge w:val="restart"/><w:hMerge/>') +
        tc("top"),
      '<w:trHeight w:val="800"/>',
    ),
    tr(
      tc("", '<w:vMerge/><w:hMerge w:val="restart"/>') + tc("", "<w:vMerge/><w:hMerge/>") + tc("low", bottom),
      '<w:trHeight w:val="800"/>',
    ),
  ];
  const path = writeDocx("block", docx(tbl("", grid(100, 100, 100), rows.join("")) + para(""), STYLES));
  const runs = await textRuns(path);
  const big = find(runs, "big");
  const low = find(runs, "low");
  check(near(big.y, low.y), "a block of merged cells spans both rows", [big.y, low.y]);
}

// bookmarks before a row or a cell, and after the last row
async function checkTableBookmarks(): Promise<void> {
  const mark = (name: string) => `<w:bookmarkStart w:id="1" w:name="${name}"/>`;
  const link = (name: string) => para(`<w:hyperlink w:anchor="${name}">${run(`to ${name}`)}</w:hyperlink>`);
  const names = ["one", "two", "three", "four", "five"];
  const table =
    "<w:tbl>" + mark("one") + mark("two") + tr(mark("three") + mark("four") + tc("cell")) + mark("five") + "</w:tbl>";
  const body = names.map(link).join("") + para(run("p2"), "<w:pageBreakBefore/>") + table + para(run("after"));
  const path = writeDocx("marks", docx(body, STYLES));
  const runs = await textRuns(path);
  const links = await pageLinks(path, 1);
  for (const name of names) {
    const l = linkAt(links, find(runs, `to ${name}`));
    check(!!l && l.toPage === 2, `bookmark '${name}' of a table`, links);
  }
}

// beforeLines and afterLines count lines of the section's document grid
async function checkLineUnits(): Promise<void> {
  const spaced = (text: string, spacing: string) => para(run(text), `<w:spacing ${spacing}/>`);
  const sect = (pitch: number) =>
    SECT.replace("</w:sectPr>", `<w:docGrid w:type="lines" w:linePitch="${pitch}"/></w:sectPr>`);
  const body = [
    para(run("g0")),
    spaced("g1", 'w:beforeLines="100"'),
    spaced("g2", 'w:before="240" w:beforeLines="100"'),
    spaced("g3", 'w:before="480" w:beforeLines="0"'),
    para(run("g4"), sect(400)),
    para(run("h0")),
    spaced("h1", 'w:beforeLines="100"'),
    spaced("h2", 'w:afterLines="50"'),
    para(run("h3")),
  ].join("");
  const xml = `<w:document xmlns:w="${W}"><w:body>${body}${sect(600)}</w:body></w:document>`;
  const runs = await textRuns(writeDocx("lineunits", docx("", STYLES, { "word/document.xml": xml })));
  const gap = (a: string, b: string) => find(runs, b).y - find(runs, a).y - 14.4;
  check(near(gap("g0", "g1"), 20), "beforeLines", gap("g0", "g1"));
  check(near(gap("g1", "g2"), 12), "before wins over beforeLines", gap("g1", "g2"));
  check(near(gap("g2", "g3"), 24), "beforeLines 0 keeps before", gap("g2", "g3"));
  check(near(gap("h0", "h1"), 30), "beforeLines of the second section", gap("h0", "h1"));
  check(near(gap("h2", "h3"), 15), "afterLines", gap("h2", "h3"));
}

// white space between elements changes nothing
async function checkIndentedXml(): Promise<void> {
  const same = `<w:pPr>
    <w:pStyle w:val="Base"/>
    <w:spacing w:before="240" w:after="240"/>
    <w:contextualSpacing/>
  </w:pPr>`;
  const p = (text: string) => `<w:p>
    ${same}
    ${run(text)}
  </w:p>`;
  const table = (content: string) => `<w:tbl>
    <w:tr>
      <w:tc>
        ${content}
      </w:tc>
    </w:tr>
  </w:tbl>`;
  const nested = `${table(para(run("inner")))}
    <w:p/>`;
  const body = [p("c1"), p("c2"), table(nested), para(run("below"))].join("\n  ");
  const ys = async (name: string, xml: string) =>
    (await textRuns(writeDocx(name, docx(xml, STYLES)))).map((r) => [r.text, Math.round(r.y)]);
  const compact = await ys("compact", body.replace(/>\s+</g, "><"));
  const indented = await ys("indented", body);
  check(JSON.stringify(compact) === JSON.stringify(indented), "indented XML", { compact, indented });
}

// MuPDF's own converter fails on some of these too, so look at the error
async function rejected(path: string): Promise<boolean> {
  const out = tmpPath("docx-rendering.txt");
  const proc = Bun.spawn([EXE, "draw", "-F", "txt", "-o", out, path], { stdout: "pipe", stderr: "pipe" });
  const [stdout, stderr] = await Promise.all([new Response(proc.stdout).text(), new Response(proc.stderr).text()]);
  return (await proc.exited) !== 0 && (stdout + stderr).includes("not a Word document");
}

// a Word package is converted wherever its main part is, or rejected
async function checkMainPart(): Promise<void> {
  const rels = (target: string) =>
    `<Relationships xmlns="${PKG}"><Relationship Id="r1" Type="${R}/officeDocument" Target="${target}"/></Relationships>`;
  const document = `<w:document xmlns:w="${W}"><w:body>${para(run("elsewhere"))}${SECT}</w:body></w:document>`;
  const zip = (entries: Record<string, string>) =>
    makeZip(Object.entries(entries).map(([name, data]) => ({ name, data: Buffer.from(data) })));
  const types = (body: string) =>
    `<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">${body}</Types>`;
  const WML = "application/vnd.openxmlformats-officedocument.wordprocessingml";

  const moved = writeDocx("moved", zip({ "_rels/.rels": rels("doc/main.xml"), "doc/main.xml": document }));
  find(await textRuns(moved), "elsewhere");
  const size = await appPageSize(moved, "");
  check(size[0] === PAGE_W && size[1] === PAGE_H, "paper size of a main part elsewhere", size);

  const noMain = writeDocx("nomain", zip({ "_rels/.rels": rels("word/document.xml"), "word/styles.xml": STYLES }));
  check(await rejected(noMain), "a package without its main part is rejected");
  const override = `<Override PartName="/a/main.xml" ContentType="${WML}.document.main+xml"/>`;
  const typed = writeDocx("typed", zip({ "[Content_Types].xml": types(override), "_rels/.rels": rels("a/main.xml") }));
  check(await rejected(typed), "a Word content type without its main part is rejected");

  // a workbook with an embedded document is still a workbook
  const S = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
  const sheetRel = `<Relationship Id="r1" Type="${R}/worksheet" Target="worksheets/sheet1.xml"/>
    <Relationship Id="r2" Type="${R}/sharedStrings" Target="sharedStrings.xml"/>`;
  const xlsx = zip({
    "[Content_Types].xml": types(`<Default Extension="docx" ContentType="${WML}.document"/>`),
    "_rels/.rels": rels("xl/workbook.xml"),
    "xl/workbook.xml": `<workbook xmlns="${S}" xmlns:r="${R}"><sheets><sheet name="s" sheetId="1" r:id="r1"/></sheets></workbook>`,
    "xl/_rels/workbook.xml.rels": `<Relationships xmlns="${PKG}">${sheetRel}</Relationships>`,
    "xl/sharedStrings.xml": `<sst xmlns="${S}"><si><t>sheetcell</t></si></sst>`,
    "xl/worksheets/sheet1.xml": `<worksheet xmlns="${S}"><sheetData><row r="1"><c r="A1" t="s"><v>0</v></c></row></sheetData></worksheet>`,
  });
  const sheet = tmpPath("docx-rendering-sheet.xlsx");
  writeFileSync(sheet, xlsx);
  const text = (await textRuns(sheet)).map((r) => r.text).join(" ");
  check(text.includes("sheetcell"), "XLSX", text);
}

// every kind of nesting beyond its limit, for stack use (run it with ASan too)
async function checkDeepNesting(): Promise<void> {
  const nest = (n: number, open: string, close: string, inner: string) => open.repeat(n) + inner + close.repeat(n);
  const links = para(nest(200, '<w:hyperlink w:anchor="x">', "</w:hyperlink>", run("deeplink")));
  const simple = para(nest(200, '<w:fldSimple w:instr=" HYPERLINK x ">', "</w:fldSimple>", run("deepsimple")));
  const boxes = (inner: string): string => {
    let res = inner;
    for (let i = 0; i < 40; i++) {
      res = para(
        `<w:r><w:pict><v:shape xmlns:v="urn:v"><v:textbox><w:txbxContent>${res}</w:txbxContent></v:textbox></v:shape></w:pict></w:r>`,
      );
    }
    return res;
  };
  let tables = boxes(links + para(run("innermost")));
  for (let i = 0; i < 10; i++) {
    tables = tbl("", grid(400), `<w:tr><w:tc>${tables}${para("")}</w:tc></w:tr>`);
  }
  const frac = nest(
    60,
    "<m:f><m:num>",
    "</m:num><m:den><m:r><m:t>2</m:t></m:r></m:den></m:f>",
    "<m:r><m:t>1</m:t></m:r>",
  );
  const math = para(`<m:oMath xmlns:m="urn:m">${frac}</m:oMath>`);
  const fields = para(nest(20, fld("begin") + instr(" HYPERLINK x "), fld("end"), fld("separate") + run("deepfield")));
  const wrapped = nest(
    100,
    "<w:sdt><w:sdtContent>",
    "</w:sdtContent></w:sdt>",
    links + simple + boxes(para(run("boxed"))),
  );
  const body = [links, simple, boxes(para(run("shallowbox"))), tables, math, fields, wrapped, para(run("theend"))];
  const all = (await textRuns(writeDocx("nesting", docx(body.join(""), STYLES)))).map((r) => r.text).join(" ");
  check(all.includes("theend"), "deeply nested document", all.slice(-500));
}

export async function testit(): Promise<void> {
  const path = tmpPath("docx-rendering.docx");
  writeFileSync(path, docx(BODY, STYLES));
  await checkText(path);

  const paper = await appPageSize(path, "");
  check(paper[0] === PAGE_W && paper[1] === PAGE_H, "laid out at its paper size", paper);
  const user = await appPageSize(path, "EBookUI [\n\tLayoutDx = 300\n]\n");
  check(user[0] === 300 && user[1] === PAGE_H, "EBookUI.LayoutDx wins over the paper width", user);

  const appdata = writeAppdata("docx-rendering", "UiLanguage = en\nRestoreSession = false\n");
  const [code, toc] = await runControlCommand(EXE, ControlCommand.TestGetToc, [path], ["-appdata", appdata]);
  check(code === 0 && String(toc).includes("Chapter One"), "localized heading style is in the outline", toc);

  const lists = tmpPath("docx-rendering-lists.docx");
  writeFileSync(lists, listDocx(NUMBERING));
  await checkLists(lists);

  // a numbering.xml that isn't XML is left out
  const noNumbers = tmpPath("docx-rendering-bad-numbering.docx");
  writeFileSync(noNumbers, listDocx("<w:numbering><w:num></w:wrong>"));
  find(await textRuns(noNumbers), "one");

  const external = `<Relationship Id="rExt" Type="${R}/hyperlink" Target="https://example.com/page" TargetMode="External"/>`;
  const numbering = `<Relationship Id="r4" Type="${R}/numbering" Target="numbering.xml"/>`;
  const tables = tmpPath("docx-rendering-tables.docx");
  writeFileSync(tables, docx(TABLE_BODY, TABLE_STYLES, { "word/numbering.xml": NUMBERING }, external + numbering));
  await checkTables(tables);

  const long = tmpPath("docx-rendering-long.docx");
  writeFileSync(long, docx(LONG_BODY, TABLE_STYLES));
  await checkLongTables(long);
  await checkBackslashNames();
  await checkImages();
  await checkAlternateContent();
  await checkBadImages();
  await checkSections();
  await checkEquations();
  await checkHostile();
  await checkCharIndents();
  await checkNonAsciiNames();
  await checkLinkTargets();
  await checkLineSpacing();
  await checkNoteMarks();
  await checkHiddenBoxes();
  await checkBlockMerge();
  await checkTableBookmarks();
  await checkLineUnits();
  await checkIndentedXml();
  await checkMainPart();
  await checkDeepNesting();

  // a styles.xml that isn't XML is left out
  const bad = tmpPath("docx-rendering-bad.docx");
  writeFileSync(bad, docx(para(run("survives"), '<w:pStyle w:val="Derived"/>'), "<w:styles><w:style></w:wrong>"));
  const runs = await textRuns(bad);
  check(near(find(runs, "survives").size, 10, 0.1), "document with broken styles", find(runs, "survives"));
}

if (import.meta.main) {
  await runStandalone(testit);
}
