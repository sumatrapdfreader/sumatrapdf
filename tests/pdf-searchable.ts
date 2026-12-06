import { copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { deflateSync } from "node:zlib";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import {
  assemblePdf,
  cmdId,
  EXE,
  loadPng,
  pollUntil,
  runStandalone,
  tmpPath,
  USE_NG,
  writeAppdata,
  writeStoredZip,
} from "./util.ts";
import {
  clickAt,
  findChildByClass,
  ngFind,
  ngKey,
  pressEnter,
  sendCommand,
  waitForContextMenu,
  waitForFocusClass,
  waitForFrame,
  waitFindOpen,
  waitToolWindow,
} from "./win-automation.ts";
import {
  enumChildWindows,
  enumWindows,
  getClassName,
  getClipboardText,
  getControlText,
  getPopupMenuHandle,
  getWindowPid,
  getWindowText,
  isWindowVisible,
  packCoords,
  postMessage,
  readMenuTree,
  sendMessage,
  sendText,
  setClipboardText,
  VK_END,
  VK_ESCAPE,
  VK_RETURN,
  WM_CLOSE,
  WM_KEYDOWN,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
} from "./winapi.ts";

const width = 480;
const height = 240;
const phrase = "SEARCHABLE SCAN";
const pageCount = 28;

function stream(data: string, attrs = "") {
  return `<< ${attrs} /Length ${data.length} >>\nstream\n${data}\nendstream`;
}

function scanImage(printed: string, png: string, tone = (shade: number) => shade) {
  const scan = draw(printed, png, "1");
  const gray = Uint8Array.from({ length: scan.w * scan.h }, (_, i) => tone(scan.data[i * scan.nComp]!));
  return stream(
    deflateSync(gray).toString("latin1"),
    `/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /FlateDecode /Width ${scan.w} /Height ${scan.h}`,
  );
}

function makeToneFixture(printed: string, png: string) {
  const image = `q ${width} 0 0 ${height} 0 0 cm /Scan Do Q`;
  const page = "<< /Type /Page /Parent 2 0 R";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count 2 /Kids [3 0 R 6 0 R] /MediaBox [0 0 ${width} ${height}] >>`,
    `${page} /Resources << /XObject << /Scan 5 0 R >> >> /Contents 4 0 R >>`,
    stream(image),
    scanImage(printed, png, (shade) => 246 + Math.round((shade * 8) / 255)),
    `${page} /Resources << /XObject << /Scan 7 0 R >> >> /Contents 4 0 R >>`,
    scanImage(printed, png, (shade) => 240 - Math.round((shade * 228) / 255)),
  ]);
}

function draw(pdf: string, png: string, pages: string) {
  const p = Bun.spawnSync([EXE, "draw", "-q", "-r", "144", "-c", "gray", "-o", png, pdf, pages]);
  if (p.exitCode !== 0 || !existsSync(png)) {
    throw new Error(`PDF render failed: ${p.stderr.toString()}`);
  }
  return loadPng(png);
}

function drawText(pdf: string, output: string, page: number) {
  const p = Bun.spawnSync([EXE, "draw", "-q", "-F", "txt", "-o", output, pdf, String(page)]);
  if (p.exitCode !== 0 || !existsSync(output)) {
    throw new Error(`PDF text extraction failed: ${p.stderr.toString()}`);
  }
  return readFileSync(output, "utf8").trim();
}

function textPosition(pdf: string, output: string, page: number) {
  const p = Bun.spawnSync([EXE, "draw", "-q", "-F", "stext.json", "-o", output, pdf, String(page)]);
  if (p.exitCode !== 0 || !existsSync(output)) {
    throw new Error(`PDF text geometry extraction failed: ${p.stderr.toString()}`);
  }
  type Line = { text: string; x: number; y: number };
  const data = JSON.parse(readFileSync(output, "utf8")) as { pages: { blocks: { lines?: Line[] }[] }[] };
  const line = data.pages[0]?.blocks
    .flatMap((block) => block.lines ?? [])
    .find((line) => line.text.includes("SEARCHABLE"));
  if (!line) {
    throw new Error(`No position for the OCR text on page ${page}`);
  }
  return line;
}

function makeFixture(
  printed: string,
  png: string,
  count = pageCount,
  body = "The quick brown fox",
  lastPage: "scan" | "blank" = "scan",
) {
  const text = `BT /F 36 Tf 36 145 Td (${phrase}) Tj /F 23 Tf 0 -48 Td (${body}) Tj ET`;
  const media = `/MediaBox [0 0 ${width} ${height}]`;
  const catalog = "<< /Type /Catalog /Pages 2 0 R >>";
  const font = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
  const fonts = "/Resources << /Font << /F 5 0 R >> >>";
  writeFileSync(
    printed,
    assemblePdf([
      catalog,
      "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
      `<< /Type /Page /Parent 2 0 R ${media} ${fonts} /Contents 4 0 R >>`,
      stream(text),
      font,
    ]),
  );
  const image = scanImage(printed, png);
  const extra = Array.from({ length: count - 4 }, (_, i) => `${16 + i} 0 R`).join(" ");
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /Outlines 11 0 R >>",
    `<< /Type /Pages /Count ${count} /Kids [3 0 R 6 0 R 8 0 R 10 0 R ${extra}] ${media} >>`,
    "<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Scan 7 0 R >> >> /Contents 4 0 R /Annots [13 0 R 14 0 R] >>",
    stream(`q ${width} 0 0 ${height} 0 0 cm /Scan Do Q`),
    font,
    `<< /Type /Page /Parent 2 0 R ${fonts} /Contents 15 0 R >>`,
    image,
    `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${height} ${width}] /Rotate 90 /Resources << /XObject << /Scan 7 0 R >> >> /Contents 9 0 R >>`,
    stream(`q 0 ${width} -${height} 0 ${height} 0 cm /Scan Do Q`),
    "<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Scan 7 0 R >> >> /Contents 4 0 R >>",
    "<< /Type /Outlines /First 12 0 R /Last 12 0 R /Count 1 >>",
    "<< /Title (Second page) /Parent 11 0 R /Dest [6 0 R /Fit] >>",
    "<< /Type /Annot /Subtype /Link /Rect [20 20 100 40] /Border [0 0 0] /Dest [6 0 R /Fit] >>",
    "<< /Type /Annot /Subtype /Square /Rect [380 20 430 44] /Contents (Keep this annotation) /C [1 0 0] /F 4 >>",
    stream("BT /F 24 Tf 30 180 Td (Born digital page) Tj ET"),
    ...Array.from({ length: count - 4 }, (_, i) =>
      lastPage === "blank" && i === count - 5
        ? "<< /Type /Page /Parent 2 0 R >>"
        : "<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Scan 7 0 R >> >> /Contents 4 0 R >>",
    ),
  ]);
}

function makeTiltedFixture(printed: string, png: string) {
  const lines = [
    phrase,
    "The county archive received a shipment of maps and notes.",
    "Conservators cleaned each sheet before placing it on the scanner.",
    "A label in the lower margin identified the route and survey date.",
    "The first report listed 72 bridges and 19 railway crossings.",
    "Several pages were folded or marked with a small red pencil.",
    "The original captions include names, dates, and measurements.",
  ];
  const text = lines.map((line, i) => `BT /F ${i ? 12 : 32} Tf 36 ${178 - i * 21} Td (${line}) Tj ET`).join("\n");
  const book = "<< /Type /Catalog /Pages 2 0 R >>";
  writeFileSync(
    printed,
    assemblePdf([
      book,
      "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
      `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${width} ${height}] /Resources << /Font << /F 5 0 R >> >> /Contents 4 0 R >>`,
      stream(text),
      "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    ]),
  );
  const image = scanImage(printed, png);
  const page = "<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Scan 7 0 R >> >>";
  const angle = (7 * Math.PI) / 180;
  return assemblePdf([
    book,
    "<< /Type /Pages /Count 2 /Kids [3 0 R 5 0 R] >>",
    `${page} /MediaBox [0 0 ${height} ${width}] /Contents 4 0 R >>`,
    stream(`q 0 ${width} -${height} 0 ${height} 0 cm /Scan Do Q`),
    `${page} /MediaBox [0 0 530 320] /Contents 6 0 R >>`,
    stream(
      `q ${width * Math.cos(angle)} ${width * Math.sin(angle)} ${-height * Math.sin(angle)} ${height * Math.cos(angle)} 32 10 cm /Scan Do Q`,
    ),
    image,
  ]);
}

function makeMixedFixture(printed: string, png: string, layer: "existing-ocr" | "scan-only") {
  const box = `[0 0 ${width} ${height}]`;
  const page = "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F 5 0 R >> /XObject << /Mixed 9 0 R >> >>";
  const mixed = `${page} /Contents 4 0 R >>`;
  const label = "BT /F 18 Tf 36 42 Td (Original visible label) Tj ET";
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count 4 /Kids [3 0 R 6 0 R 11 0 R 8 0 R] /MediaBox ${box} >>`,
    mixed,
    stream(`q /Mixed Do Q ${label}`),
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    `${page} /Contents 7 0 R >>`,
    stream(label),
    mixed,
    stream(
      `q ${width} 0 0 ${height} 0 0 cm /Scan Do Q${layer === "existing-ocr" ? " BT /F 23 Tf 36 150 Td 3 Tr (Obsolete OCR layer) Tj ET" : ""}`,
      `/Type /XObject /Subtype /Form /BBox ${box} /Resources << /Font << /F 5 0 R >> /XObject << /Scan 10 0 R >> >>`,
    ),
    scanImage(printed, png),
    `${page} /Contents 12 0 R >>`,
    stream("BT /F 23 Tf 36 150 Td 3 Tr (Keep unreadable OCR) Tj ET"),
  ]);
}

async function request(client: ControlClient, cmd: ControlCommand, args: (string | number)[]) {
  const [code, output] = await client.request(cmd, args);
  if (code !== 0) {
    throw new Error(`${ControlCommand[cmd]} failed: ${output}`);
  }
  return String(output ?? "");
}

async function clickToolLabel(client: ControlClient, window: string, label: string) {
  const tool = ControlCommand.TestToolWindow;
  const layout = await request(client, tool, ["layout", window]);
  const row = layout.split("\n").find((node) => node.includes(`label='${label}'`));
  const coords = /rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(row ?? "");
  if (!coords) {
    throw new Error(`OCR dialog control '${label}' was not found:\n${layout}`);
  }
  const [, x, y, w, h] = coords.map(Number);
  await request(client, tool, ["input", window, "click", x! + Math.floor(w! / 2), y! + Math.floor(h! / 2)]);
}

async function checkTextExport(client: ControlClient, pid: number, output: string, mode: "selectable" | "ocr") {
  await request(client, ControlCommand.TestInvokeCommand, ["CmdDocumentExtractText"]);
  const tool = "pdfextracttext";
  const dialog = await waitToolWindow(client, pid, tool, { title: "Extract Text From Document" });
  if (!dialog) {
    throw new Error("Extract Text From Document did not open");
  }
  const label = "Recognize scanned text (OCR)";
  if (USE_NG) {
    if (mode === "ocr") {
      await clickToolLabel(client, tool, label);
    }
    await clickToolLabel(client, tool, "Extract Text");
  } else {
    let pages = 0;
    let checkbox = 0;
    enumChildWindows(dialog, (child) => {
      if (getClassName(child) === "Edit" && getControlText(child) === "1-4") pages = child;
      if (getClassName(child) === "Button" && getControlText(child) === label) checkbox = child;
      return true;
    });
    if (mode === "ocr") {
      if (!checkbox) throw new Error(`Missing ${label} checkbox`);
      const BM_CLICK = 0x00f5;
      sendMessage(checkbox, BM_CLICK, 0, 0);
    }
    if (!pages) throw new Error("Missing page range field");
    await pressEnter(pages);
  }
  await pollUntil(() => existsSync(output), Boolean, { timeoutMs: 30_000 });
  const text = readFileSync(output, "utf8");
  if (!text.includes("Original visible label") || text.includes(phrase) !== (mode === "ocr")) {
    throw new Error(`Unexpected plain text export (${mode}): ${text}`);
  }
}

async function checkRegionOcr(client: ControlClient, language = "eng") {
  const marker = "unchanged before OCR";
  await pollUntil(() => setClipboardText(marker), Boolean);
  await request(client, ControlCommand.TestDrawRectSelection, ["rect 18 51 441 69"]);
  await request(client, ControlCommand.TestInvokeCommand, [
    language ? `CmdCopyTextFromScannedRegion language: ${language}` : "CmdCopyTextFromScannedRegion",
  ]);
  const copied = await pollUntil(
    () => getClipboardText(),
    (text) => text !== marker && text.includes(phrase),
    { error: (text) => `Region OCR did not copy the selected text: ${text}` },
  );
  if (/quick brown fox|Born digital/i.test(copied)) {
    throw new Error(`Region OCR copied text outside the selection: ${copied}`);
  }
  // #6668: the notification's View link shows the text in the text window
  await request(client, ControlCommand.TestInvokeCommand, ["CmdShowScannedRegionText"]);
  await pollUntil(
    async () => String((await client.request(ControlCommand.TestSelectedText, []))[1] ?? "").replace(/^OK ?/, ""),
    (text) => text.includes(phrase),
    { error: (text) => `View Recognized Region Text did not show the text: ${text}` },
  );
}

async function checkPageOcr(client: ControlClient, label: string, scale = 1, language = "eng") {
  const word = "SEARCHABLE";
  const [before] = await client.request(ControlCommand.TestSelectWordEdges, [word]);
  if (before === 0) {
    throw new Error("The scan already had selectable text");
  }
  await request(client, ControlCommand.TestInvokeCommand, [
    language ? `CmdRecognizeTextOnPage language: ${language}` : "CmdRecognizeTextOnPage",
  ]);
  const [, selection] = await pollUntil(
    () => client.request(ControlCommand.TestSelectWordEdges, [word]),
    ([code, output]) => code === 0 && String(output).split(/\r?\n/).includes(`text=${word}`),
    { error: ([, output]) => `Page OCR did not make the word selectable (${label}): ${output}` },
  );
  const start = /p0=([\d.]+),([\d.]+)/.exec(String(selection));
  if (!start || Math.abs(Number(start[1]) / scale - 36) > 12 || Math.abs(Number(start[2]) / scale - 82) > 17) {
    throw new Error(`The recognized word was misaligned with the scan: ${selection}`);
  }
  const find = await request(client, ControlCommand.TestGoToFindMatch, [word, word.toLowerCase()]);
  if (!find.includes("OK match=")) {
    throw new Error(`Page OCR did not provide a highlightable find match: ${find}`);
  }
}

async function checkOcrLanguage(client: ControlClient, pid: number, language: string) {
  sendCommand(await waitForFrame(pid), cmdId("CmdChooseOcrLanguage"));
  const name = "ocrlanguage";
  const dialog = await waitToolWindow(client, pid, name, { title: "Choose OCR Language" });
  if (!dialog) {
    throw new Error("Choose OCR Language did not open");
  }
  if (USE_NG) {
    await clickToolLabel(client, name, language);
    await clickToolLabel(client, name, "OK");
  } else {
    let search = 0;
    enumChildWindows(dialog, (child) => {
      if (getClassName(child) === "Edit") {
        search = child;
      }
      return !search;
    });
    if (!search) {
      throw new Error("Choose OCR Language is missing its search field");
    }
    sendText(search, language);
    await pressEnter(search);
  }
}

async function checkOcrSetup(client: ControlClient, pid: number, profile: string, searchDir: string, model: string) {
  const setupWindow = () => {
    let found = 0;
    enumWindows((hwnd) => {
      if (getWindowPid(hwnd) === pid && isWindowVisible(hwnd) && getWindowText(hwnd) === "OCR Language Setup") {
        found = hwnd;
      }
      return !found;
    });
    return found;
  };
  const check = async (requested: string, status: string, models: string[] = []) => {
    const dialog = await pollUntil(setupWindow, Boolean, { error: "OCR Language Setup did not open" });
    if (!USE_NG) {
      let text = "";
      enumChildWindows(dialog, (child) => {
        if (getClassName(child) === "Edit") text = getControlText(child);
        return !text;
      });
      for (const expected of [
        "Selected OCR engine: Tesseract",
        `Requested OCR language: ${requested}`,
        status,
        `  ${searchDir}\r\n  ${join(profile, "tessdata")}`,
        "https://github.com/tesseract-ocr/tessdata_fast",
        ...models,
      ]) {
        if (!text.includes(expected)) throw new Error(`OCR setup is missing ${expected}:\n${text}`);
      }
    }
    postMessage(dialog, WM_CLOSE, 0, 0);
    await pollUntil(setupWindow, (hwnd) => !hwnd, { error: "OCR Language Setup did not close" });
  };
  const missing = "Tesseract could not find all requested model files in one folder.";
  sendCommand(await waitForFrame(pid), cmdId("CmdChooseOcrLanguage"));
  await check("eng", missing, ["eng.traineddata"]);
  if (USE_NG) {
    await client.waitForRenderIdle();
    await request(client, ControlCommand.TestInvokeCommand, ["CmdRecognizeTextOnPage language: eng+deu"]);
    await pollUntil(
      () => request(client, ControlCommand.TestUiState, []),
      (state) => state.includes("[OCR language setup](CmdOcrLanguageSetup language: eng+deu)"),
      { error: (state) => `Missing-language notification did not link to setup: ${state}` },
    );
  }
  await request(client, ControlCommand.TestInvokeCommand, ["CmdOcrLanguageSetup language: eng+deu"]);
  await check("eng+deu", missing, ["eng.traineddata", "deu.traineddata"]);
  mkdirSync(searchDir);
  copyFileSync(model, join(searchDir, "eng.traineddata"));
  if (USE_NG) {
    sendCommand(await waitForFrame(pid), cmdId("CmdChooseOcrLanguage"));
    const picker = await waitToolWindow(client, pid, "ocrlanguage", { title: "Choose OCR Language" });
    if (!picker) throw new Error("The OCR language picker did not find the installed model");
    await clickToolLabel(client, "ocrlanguage", "Language setup...");
  } else {
    await request(client, ControlCommand.TestInvokeCommand, ["CmdOcrLanguageSetup"]);
  }
  await check("eng", `Tesseract model files found in ${searchDir}`);
}

async function checkAutoOcrToolbar(client: ControlClient, pid: number) {
  const word = "SEARCHABLE";
  const selectWord = (page: number) => client.request(ControlCommand.TestSelectWordEdges, [word, page]);
  const recognized = async (page: number) => {
    await pollUntil(
      () => selectWord(page),
      ([code, output]) => code === 0 && String(output).includes(`text=${word}`),
      { error: ([, output]) => `Auto OCR did not recognize page ${page}: ${output}` },
    );
  };
  await client.waitForRenderIdle();
  const frame = await waitForFrame(pid);
  const toolbar = USE_NG ? frame : findChildByClass(frame, "SUMATRA_VIRT_TOOLBAR");
  if (!toolbar) throw new Error("Auto OCR toolbar not found");
  const dump = await request(client, ControlCommand.TestToolbarButtons, []);
  const id = cmdId("CmdToggleAutoOcr");
  const row = dump.split("\n").find((line) => line.includes(`cmd=${id} hidden=0 rect=`)) ?? "";
  const rect = /rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/.exec(row);
  if (!rect) throw new Error(`Auto OCR button not found in the default toolbar:\n${dump}`);
  const [left, top, right, bottom] = rect.slice(1).map(Number) as [number, number, number, number];
  const y = Math.floor((top + bottom) / 2);
  if (USE_NG) {
    await clickAt(toolbar, right - 4, y);
    await pollUntil(
      () => request(client, ControlCommand.TestUiState, []),
      (state) => /\bpopup=1\b/.test(state),
      { error: "The Auto OCR arrow did not open a popup" },
    );
    await ngKey(client, VK_ESCAPE);
  } else {
    const point = packCoords(right - 4, y);
    postMessage(toolbar, WM_LBUTTONDOWN, 1, point);
    postMessage(toolbar, WM_LBUTTONUP, 0, point);
    const popup = await waitForContextMenu(5000, pid);
    if (
      !popup ||
      !readMenuTree(getPopupMenuHandle(popup)).some((item) => item.text.includes("Recognize Text on This Page"))
    ) {
      throw new Error("The Auto OCR arrow did not open the OCR commands");
    }
    postMessage(popup, WM_KEYDOWN, VK_ESCAPE, 0);
    await Bun.sleep(250);
  }
  if ((await selectWord(1))[0] === 0) throw new Error("Opening the OCR menu turned Auto OCR on");
  await clickAt(toolbar, left + 10, y);
  await recognized(1);
  await client.goToLocation(0, 4);
  await recognized(4);
  await clickAt(toolbar, left + 10, y);
  await client.goToLocation(0, 5);
  await client.waitForRenderIdle();
  await Bun.sleep(750);
  const [code, output] = await selectWord(5);
  if (code !== 1 || !String(output).includes("ERROR word-not-found")) {
    throw new Error(`Auto OCR recognized a new page after being turned off: ${output}`);
  }
}

async function checkImageCollectionOcr(image: string, appdata: string, text: string) {
  const dir = tmpPath("ocr-image-collections");
  rmSync(dir, { recursive: true, force: true });
  const images = join(dir, "pages");
  mkdirSync(images, { recursive: true });
  const comic = join(dir, "comic.cbz");
  const pdf = join(dir, "comic.pdf");
  const txt = join(dir, "comic.txt");
  const scan = readFileSync(image);
  for (const page of [1, 2]) {
    writeFileSync(join(images, `${page}.png`), scan);
  }
  writeStoredZip(
    comic,
    Array.from({ length: 5 }, (_, i) => ({ name: `${i + 1}.png`, data: scan })),
  );
  const original = readFileSync(comic);
  const args = ["-appdata", appdata, "-view", "single page", "-zoom", "fit page"];
  try {
    await withControlledSumatra(EXE, (client, proc) => checkAutoOcrToolbar(client, proc.pid), [...args, comic]);
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await client.waitForRenderIdle();
        await request(client, ControlCommand.TestInvokeCommand, ["CmdSearchScannedPages"]);
        if (USE_NG) {
          await waitFindOpen(client);
          await ngFind(client, "set", phrase);
          await ngFind(client, "enter");
        } else {
          const edit = await waitForFocusClass(await waitForFrame(proc.pid), "Edit");
          sendText(edit, phrase);
          await pressEnter(edit);
        }
        await pollUntil(
          () => client.request(ControlCommand.TestFindWindowContents),
          ([, output]) => /\bn=2\b/.test(String(output)),
          { timeoutMs: 30_000, error: ([, output]) => `Find did not OCR both images in the folder: ${output}` },
        );
        await request(client, ControlCommand.TestSelectWordEdges, ["SEARCHABLE", 2]);
      },
      [...args, images],
    );
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await runOcrDialog(client, proc.pid, "2-3", "memory", 5);
        await pollUntil(
          () => client.request(ControlCommand.TestSelectWordEdges, ["SEARCHABLE", 3]),
          ([code, output]) => code === 0 && String(output).includes("text=SEARCHABLE"),
        );
        await runOcrDialog(client, proc.pid, "3", "pdf", 5);
        await pollUntil(() => existsSync(pdf), Boolean, { timeoutMs: 30_000 });
      },
      [...args, comic],
    );
    if (!drawText(pdf, text, 3).includes(phrase) || drawText(pdf, text, 1) || drawText(pdf, text, 5)) {
      throw new Error("The searchable comic PDF did not apply OCR to the requested page only");
    }
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await request(client, ControlCommand.TestInvokeCommand, ["CmdDocumentExtractText"]);
        const tool = "pdfextracttext";
        const dialog = await waitToolWindow(client, proc.pid, tool, { title: "Extract Text From Document" });
        if (!dialog) throw new Error("Comic text export did not open");
        if (USE_NG) {
          await clickToolLabel(client, tool, "Extract Text");
        } else {
          let pages = 0;
          enumChildWindows(dialog, (child) => {
            if (getClassName(child) === "Edit" && getControlText(child) === "1-5") pages = child;
            return !pages;
          });
          if (!pages) throw new Error("Comic text export is missing its page range");
          await pressEnter(pages);
        }
        await pollUntil(() => existsSync(txt), Boolean, { timeoutMs: 30_000 });
      },
      [...args, comic],
    );
    if (readFileSync(txt, "utf8").split(phrase).length !== 6 || !original.equals(readFileSync(comic))) {
      throw new Error("Text export should recognize all five comic pages and preserve the original file");
    }
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

async function checkRedoOcr(client: ControlClient, log: string) {
  const completed = () => readFileSync(log, "utf8").match(/PageOcr: recognized=\d+ cancelled=\d+ failed=\d+/g) ?? [];
  for (const [command, count] of [
    ["CmdRedoPageOcr language: ocr_test_missing", 0],
    ["CmdRedoPageOcr pages: 1-2 language: eng", 1],
  ] as const) {
    const previous = completed().length;
    await request(client, ControlCommand.TestInvokeCommand, [command]);
    const newer = await pollUntil(completed, (entries) => entries.length > previous);
    if (newer.at(-1) !== `PageOcr: recognized=${count} cancelled=0 failed=0`) {
      throw new Error(`Unexpected redo OCR result: ${newer.at(-1)}`);
    }
    await request(client, ControlCommand.TestSelectWordEdges, ["SEARCHABLE"]);
  }
}

async function checkDiskOcrCache(src: string, printed: string, png: string, log: string) {
  const appdata = writeAppdata("pdf-searchable-cache", "OcrEngine = tesseract");
  const cacheDir = join(appdata, "ocr-cache");
  const run = async (label: string, expectHit: boolean, method: "page" | "find" = "page") => {
    rmSync(log, { force: true });
    const search = method === "find" ? ["-search", phrase] : [];
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        if (method === "page") {
          await checkPageOcr(client, label);
          return;
        }
        await request(client, ControlCommand.TestInvokeCommand, ["CmdSearchScannedPages"]);
        await pollUntil(
          () => client.request(ControlCommand.TestFindWindowContents),
          ([, output]) => /\bn=3\b/.test(String(output)),
          { timeoutMs: 30_000, error: ([, output]) => `Find did not restore cached text: ${output}` },
        );
        await request(client, ControlCommand.TestSelectWordEdges, ["SEARCHABLE"]);
      },
      ["-appdata", appdata, "-log-to-file", log, "-view", "single page", "-zoom", "fit page", ...search, src],
      { env: { ...process.env, SUMATRA_TEST_OCR_CACHE: "1" } },
    );
    const hit = readFileSync(log, "utf8").includes("PageOcr: disk cache hit for page 1");
    if (hit !== expectHit) {
      throw new Error(`Unexpected OCR disk cache result for ${label}: hit=${hit}`);
    }
  };
  try {
    writeFileSync(src, makeFixture(printed, png, 4), "latin1");
    await run("first OCR", false);
    const entries = existsSync(cacheDir) ? readdirSync(cacheDir).filter((name) => name.endsWith(".ocr")) : [];
    if (entries.length !== 1) {
      throw new Error(`Expected one OCR cache file, found ${entries.length}`);
    }
    await run("reopened PDF in Find", true, "find");
    writeFileSync(join(cacheDir, entries[0]!), "corrupt OCR cache entry");
    await run("corrupt cache", false);
    await run("repaired cache", true);
    writeFileSync(src, makeFixture(printed, png, 4, "A different line in the scan"), "latin1");
    await run("changed scan content", false);
  } finally {
    rmSync(appdata, { recursive: true, force: true });
  }
}

async function checkBatchOcr(client: ControlClient, pid: number) {
  const contents = async () => String((await client.request(ControlCommand.TestFindWindowContents))[1] ?? "");
  const matches = (n: number) =>
    pollUntil(contents, (text) => new RegExp(`\\bn=${n}\\b`).test(text), {
      timeoutMs: 30000,
      error: (text) => `Expected ${n} OCR search matches: ${text}`,
    });
  await pollUntil(contents, (text) => text.includes("no-matches"));
  await runOcrDialog(client, pid, "1,3", "memory", 5);
  await matches(2);
  await request(client, ControlCommand.TestInvokeCommand, ["CmdSearchScannedPages"]);
  await matches(4);
}

async function checkBatchReport(client: ControlClient, pid: number, logPath: string) {
  const tool = "pdfocrreport";
  const statusLog = () => readFileSync(logPath, "utf8");
  await request(client, ControlCommand.TestInvokeCommand, ["CmdRecognizeTextRange pages: 1-5"]);
  await pollUntil(statusLog, (log) => log.includes("PageOcr: recognized=3 cancelled=0 failed=0"));
  await request(client, ControlCommand.TestInvokeCommand, ["CmdRedoPageOcr pages: 1 language: ocr_test_missing"]);
  await pollUntil(statusLog, (log) => log.includes("PageOcr: recognized=0 cancelled=0 failed=0"));
  const suggested = "1,5";
  const expected = [
    ["Recognized", "3-4"],
    ["Already selectable", "2"],
    ["No text found", "5"],
    ["Failed", "1"],
    ["Not processed", "None"],
  ];
  await request(client, ControlCommand.TestInvokeCommand, ["CmdShowOcrResults"]);
  const dialog = await waitToolWindow(client, pid, tool, { title: "OCR Results" });
  if (!dialog) throw new Error("OCR Results did not open");
  if (USE_NG) {
    const control = ControlCommand.TestToolWindow;
    const layout = await request(client, control, ["layout", tool]);
    for (const [label, value] of expected) {
      if (!layout.includes(`label='${label}' value='${value}'`)) {
        throw new Error(`OCR report is missing ${label} = ${value}:\n${layout}`);
      }
    }
    const row = layout.split("\n").find((node) => node.includes(`label='' value='${suggested}'`));
    const coords = /rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(row ?? "");
    if (!coords) throw new Error(`OCR report did not suggest retrying failed and blank pages:\n${layout}`);
    const [, x, y, w, h] = coords.map(Number);
    await request(client, control, ["input", tool, "click", x! + Math.floor(w! / 2), y! + Math.floor(h! / 2)]);
    await request(client, control, ["input", tool, "key", VK_END]);
    for (let i = 0; i < suggested.length; ++i) {
      await request(client, control, ["input", tool, "key", 0x08]);
    }
    await request(client, control, ["input", tool, "char", "1".charCodeAt(0)]);
    await clickToolLabel(client, tool, "Retry OCR");
  } else {
    const edits: number[] = [];
    enumChildWindows(dialog, (child) => {
      if (getClassName(child) === "Edit") edits.push(child);
      return true;
    });
    const values = edits.map((edit) => getControlText(edit));
    if (values.slice(0, 6).join("|") !== [...expected.map((entry) => entry[1]), suggested].join("|")) {
      throw new Error(`Wrong OCR report and retry ranges: ${values.join("|")}`);
    }
    const retry = edits[5]!;
    sendText(retry, "1");
    await pressEnter(retry);
  }
  await pollUntil(statusLog, (log) => log.includes("PageOcr: recognized=1 cancelled=0 failed=0"));
  await request(client, ControlCommand.TestSelectWordEdges, ["SEARCHABLE"]);
}

async function runOcrDialog(
  client: ControlClient,
  pid: number,
  range: string,
  destination: "pdf" | "memory" = "pdf",
  count = pageCount,
  mode: "keep" | "replace" = "keep",
) {
  const all = `1-${count}`;
  const inMemory = destination === "memory";
  await request(client, ControlCommand.TestInvokeCommand, [
    inMemory ? "CmdRecognizeTextRange" : "CmdSaveSearchablePdf",
  ]);
  if (USE_NG) {
    const tool = ControlCommand.TestToolWindow;
    const window = inMemory ? "pdfrecognizepages" : "pdfsearchable";
    const row = await pollUntil(async () => {
      const [, layout] = await client.request(tool, ["layout", window]);
      return String(layout ?? "")
        .split("\n")
        .find((node) => node.includes(`value='${all}'`));
    }, Boolean);
    const coords = /rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(row ?? "");
    if (!coords) {
      throw new Error(`The OCR dialog did not show a page range: ${row}`);
    }
    const [, x, y, w, h] = coords.map(Number);
    await request(client, tool, ["input", window, "click", x! + Math.floor(w! / 2), y! + Math.floor(h! / 2)]);
    if (range !== all) {
      await request(client, tool, ["input", window, "key", VK_END]);
      const backspace = 0x08;
      for (let i = 0; i < all.length; i++) {
        await request(client, tool, ["input", window, "key", backspace]);
      }
      for (const char of range) {
        await request(client, tool, ["input", window, "char", char.charCodeAt(0)]);
      }
      const state = await request(client, tool, ["state", window]);
      if (!state.includes(`editText='${range}'`)) {
        throw new Error(`The OCR page range could not be set to ${range}: ${state}`);
      }
    }
    if (mode === "replace") {
      await clickToolLabel(client, window, "Replace existing OCR text");
      await clickToolLabel(client, window, "Save PDF");
    } else {
      await request(client, tool, ["input", window, "key", VK_RETURN]);
    }
    return () => request(client, tool, ["close", window]);
  }
  const dialog = await waitToolWindow(client, pid, "pdftool", {
    title: inMemory ? "Recognize Text on Pages" : "Save as Searchable PDF",
  });
  let pages = 0;
  enumChildWindows(dialog, (child) => {
    if (getClassName(child) === "Edit" && getControlText(child) === all) {
      pages = child;
    }
    return !pages;
  });
  if (!pages) {
    throw new Error("The OCR dialog did not show a page range");
  }
  if (range !== all) {
    sendText(pages, range);
  }
  if (mode === "replace") {
    let checkbox = 0;
    enumChildWindows(dialog, (child) => {
      if (getClassName(child) === "Button" && getControlText(child) === "Replace existing OCR text") {
        checkbox = child;
      }
      return !checkbox;
    });
    if (!checkbox) {
      throw new Error("OCR layer replacement checkbox was not found");
    }
    const BM_CLICK = 0x00f5;
    sendMessage(checkbox, BM_CLICK, 0, 0);
  }
  await pressEnter(pages);
  return () => postMessage(dialog, WM_CLOSE, 0, 0);
}

export async function testit(): Promise<void> {
  const tessdata = process.env.TESSDATA_PREFIX;
  if (!tessdata || !existsSync(join(tessdata, "eng.traineddata"))) {
    console.log(
      "Set TESSDATA_PREFIX to a directory containing eng.traineddata from tesseract-ocr/tessdata_fast to test OCR.",
    );
    return;
  }
  const src = tmpPath("pdf-searchable.pdf");
  const dst = tmpPath("pdf-searchable.1.pdf");
  const printed = tmpPath("pdf-searchable-print.pdf");
  const png = tmpPath("pdf-searchable-render.png");
  const image = tmpPath("ocr-page-image.png");
  const batchSrc = tmpPath("ocr-batch.pdf");
  const text = tmpPath("pdf-searchable-text.txt");
  const geometry = tmpPath("pdf-searchable-geometry.json");
  const log = tmpPath("pdf-searchable.log");
  const cancelSrc = tmpPath("pdf-searchable-cancel.pdf");
  const cancelledOut = tmpPath("pdf-searchable-cancel.1.pdf");
  const cancelLog = tmpPath("pdf-searchable-cancel.log");
  const tiltedSrc = tmpPath("pdf-searchable-tilted.pdf");
  const tiltedDst = tmpPath("pdf-searchable-tilted.1.pdf");
  const replaceSrc = tmpPath("pdf-searchable-replace.pdf");
  const replaceDst = tmpPath("pdf-searchable-replace.1.pdf");
  const mixedSrc = tmpPath("pdf-searchable-mixed.pdf");
  const mixedDst = tmpPath("pdf-searchable-mixed.1.pdf");
  const mixedTxt = tmpPath("pdf-searchable-mixed.txt");
  const mixedOcrTxt = tmpPath("pdf-searchable-mixed.1.txt");
  const toneSrc = tmpPath("pdf-searchable-tone.pdf");
  const toneDst = tmpPath("pdf-searchable-tone.1.pdf");
  const toneLog = tmpPath("pdf-searchable-tone.log");
  const reportSrc = tmpPath("pdf-searchable-report.pdf");
  const reportLog = tmpPath("pdf-searchable-report.log");
  const cacheSrc = tmpPath("pdf-searchable-cache.pdf");
  const cacheLog = tmpPath("pdf-searchable-cache.log");
  const tessAppdata = writeAppdata("pdf-searchable-tesseract", "OcrEngine = tesseract");
  const languageAppdata = writeAppdata("pdf-searchable-language", "OcrEngine = tesseract");
  const setupAppdata = writeAppdata("pdf-searchable-setup", "OcrEngine = tesseract");
  try {
    writeFileSync(src, makeFixture(printed, png), "latin1");
    draw(printed, image, "1");
    await checkImageCollectionOcr(image, tessAppdata, text);
    const before = readFileSync(src);
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await client.waitForRenderIdle();
        await checkRegionOcr(client);
        await checkPageOcr(client, "automatic PDF OCR");
        await checkRedoOcr(client, log);
        await runOcrDialog(client, proc.pid, "1-3");
        await pollUntil(() => existsSync(dst), Boolean, {
          timeoutMs: 30_000,
          error: () =>
            `OCR did not save its PDF copy\n${existsSync(log) ? readFileSync(log, "utf8").slice(-5000) : ""}`,
        });
        const backend = /OCR engine: (windows|mac|tesseract)/.exec(readFileSync(log, "utf8"))?.[1];
        if (!backend) {
          throw new Error("Auto OCR did not log its backend");
        }
        console.log(`OCR auto selected ${backend}`);
        const toc = await request(client, ControlCommand.TestGetToc, [dst]);
        const links = await request(client, ControlCommand.TestPageLinks, [dst, 1]);
        const comments = await request(client, ControlCommand.TestPageComments, [dst, 1]);
        if (
          !toc.includes("Second page|page=2") ||
          !links.includes("page=2") ||
          !comments.includes("Keep this annotation")
        ) {
          throw new Error(`OCR dropped a bookmark, link, or annotation:\n${toc}\n${links}\n${comments}`);
        }
      },
      ["-log-to-file", log, "-view", "single page", "-zoom", "fit page", src],
    );
    const printedPosition = textPosition(printed, geometry, 1);
    for (const page of [1, 3]) {
      const actual = drawText(dst, text, page);
      if (!actual.includes(phrase)) {
        throw new Error(`Missing recognized text on page ${page}: ${actual}`);
      }
      const position = textPosition(dst, geometry, page);
      if (Math.abs(position.x - printedPosition.x) > 12 || Math.abs(position.y - printedPosition.y) > 12) {
        throw new Error(`OCR text on page ${page} is misaligned: ${JSON.stringify({ position, printedPosition })}`);
      }
      const prior = draw(src, png, String(page));
      const after = draw(dst, png, String(page));
      if (prior.w !== after.w || prior.h !== after.h || !Buffer.from(prior.data).equals(Buffer.from(after.data))) {
        throw new Error(`OCR changed the rendered page ${page}`);
      }
    }
    if (drawText(dst, text, 2) !== "Born digital page" || drawText(dst, text, 4)) {
      throw new Error("OCR changed the existing text or a page outside the selected range");
    }
    if (!before.equals(readFileSync(src))) {
      throw new Error("OCR modified the input file");
    }
    writeFileSync(toneSrc, makeToneFixture(printed, png), "latin1");
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await client.waitForRenderIdle();
        await checkPageOcr(client, "faint scan");
        await runOcrDialog(client, proc.pid, "1-2", "pdf", 2);
        await pollUntil(() => existsSync(toneDst), Boolean, { timeoutMs: 30_000 });
      },
      ["-log-to-file", toneLog, "-view", "single page", "-zoom", "fit page", toneSrc],
    );
    const toneOutput = readFileSync(toneLog, "utf8");
    if (
      !toneOutput.includes("OCR image: normalized contrast") ||
      !toneOutput.includes("OCR image: inverted light text")
    ) {
      throw new Error("OCR skipped a required scan tone correction");
    }
    for (const page of [1, 2]) {
      if (!drawText(toneDst, text, page).includes(phrase)) {
        throw new Error(`OCR failed to recognize difficult scan page ${page}`);
      }
      const beforeRender = draw(toneSrc, png, String(page));
      const afterRender = draw(toneDst, png, String(page));
      if (!Buffer.from(beforeRender.data).equals(Buffer.from(afterRender.data))) {
        throw new Error(`OCR changed the rendered difficult scan page ${page}`);
      }
    }
    writeFileSync(mixedSrc, makeMixedFixture(printed, png, "scan-only"), "latin1");
    await withControlledSumatra(EXE, (client, proc) => checkTextExport(client, proc.pid, mixedTxt, "selectable"), [
      mixedSrc,
    ]);
    await withControlledSumatra(EXE, (client, proc) => checkTextExport(client, proc.pid, mixedOcrTxt, "ocr"), [
      mixedSrc,
    ]);
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await client.waitForRenderIdle();
        await request(client, ControlCommand.TestSelectWordEdges, ["Original"]);
        await checkPageOcr(client, "scan with a selectable footer");
        await request(client, ControlCommand.TestSelectWordEdges, ["Original"]);
        await request(client, ControlCommand.TestInvokeCommand, ["CmdSearchScannedPages"]);
        await pollUntil(
          () => client.request(ControlCommand.TestFindWindowContents),
          ([, output]) => /\bn=2\b/.test(String(output)),
          { timeoutMs: 30_000, error: ([, output]) => `Find skipped the mixed pages: ${output}` },
        );
        await runOcrDialog(client, proc.pid, "1", "pdf", 4);
        await pollUntil(() => existsSync(mixedDst), Boolean, { timeoutMs: 30_000 });
      },
      ["-search", phrase, "-view", "single page", "-zoom", "fit page", mixedSrc],
    );
    const mixed = drawText(mixedDst, text, 1);
    if (!mixed.includes(phrase) || mixed.match(/Original visible label/g)?.length !== 1) {
      throw new Error(`OCR did not preserve the scanned and selectable text: ${mixed}`);
    }
    writeFileSync(replaceSrc, makeMixedFixture(printed, png, "existing-ocr"), "latin1");
    const replaceBefore = readFileSync(replaceSrc);
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await runOcrDialog(client, proc.pid, "1-3", "pdf", 4, "replace");
        await pollUntil(() => existsSync(replaceDst), Boolean, { timeoutMs: 30_000 });
      },
      [replaceSrc],
    );
    const replaced = drawText(replaceDst, text, 1);
    if (
      !replaced.includes(phrase) ||
      replaced.includes("Obsolete OCR layer") ||
      replaced.match(/Original visible label/g)?.length !== 1
    ) {
      throw new Error(`OCR replacement lost, retained, or duplicated the wrong text: ${replaced}`);
    }
    for (const page of [2, 3, 4]) {
      if (drawText(replaceSrc, text, page) !== drawText(replaceDst, text, page)) {
        throw new Error(`OCR replacement changed the existing text on page ${page}`);
      }
    }
    const prior = draw(replaceSrc, png, "1");
    const after = draw(replaceDst, png, "1");
    if (!Buffer.from(prior.data).equals(Buffer.from(after.data)) || !replaceBefore.equals(readFileSync(replaceSrc))) {
      throw new Error("OCR replacement changed the appearance or the source PDF");
    }
    writeFileSync(tiltedSrc, makeTiltedFixture(printed, png), "latin1");
    const tiltedReference = textPosition(printed, geometry, 1);
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await runOcrDialog(client, proc.pid, "1-2", "pdf", 2);
        await pollUntil(() => existsSync(tiltedDst), Boolean, { timeoutMs: 30_000 });
      },
      [tiltedSrc],
    );
    for (const page of [1, 2]) {
      const actual = drawText(tiltedDst, text, page);
      if (!actual.includes(phrase)) {
        throw new Error(`Missing recognized text on tilted page ${page}: ${actual}`);
      }
      const position = textPosition(tiltedDst, geometry, page);
      const angle = (7 * Math.PI) / 180;
      const { x, y } = tiltedReference;
      const expected =
        page === 1
          ? { x: y, y: width - x }
          : {
              x: 32 + x * Math.cos(angle) - (height - y) * Math.sin(angle),
              y: 310 - x * Math.sin(angle) - (height - y) * Math.cos(angle),
            };
      if (Math.abs(position.x - expected.x) > 15 || Math.abs(position.y - expected.y) > 15) {
        throw new Error(`OCR text on tilted page ${page} is misaligned: ${JSON.stringify({ position, expected })}`);
      }
      const beforeRender = draw(tiltedSrc, png, String(page));
      const afterRender = draw(tiltedDst, png, String(page));
      if (!Buffer.from(beforeRender.data).equals(Buffer.from(afterRender.data))) {
        throw new Error(`OCR changed the rendered tilted page ${page}`);
      }
    }
    const batch = Buffer.from(makeFixture(printed, png, 5), "latin1");
    writeFileSync(batchSrc, batch);
    await withControlledSumatra(EXE, (client, proc) => checkAutoOcrToolbar(client, proc.pid), [
      "-appdata",
      tessAppdata,
      "-view",
      "single page",
      "-zoom",
      "fit page",
      batchSrc,
    ]);
    await withControlledSumatra(EXE, (client, proc) => checkBatchOcr(client, proc.pid), [
      "-search",
      phrase,
      "-view",
      "single page",
      "-zoom",
      "fit page",
      batchSrc,
    ]);
    if (!batch.equals(readFileSync(batchSrc))) {
      throw new Error("In-place batch OCR or Find modified the input file");
    }
    writeFileSync(reportSrc, makeFixture(printed, png, 5, "The quick brown fox", "blank"), "latin1");
    await withControlledSumatra(EXE, (client, proc) => checkBatchReport(client, proc.pid, reportLog), [
      "-log-to-file",
      reportLog,
      "-view",
      "single page",
      "-zoom",
      "fit page",
      reportSrc,
    ]);
    const alias = "test_english";
    const emptyModels = join(setupAppdata, "missing-models");
    await withControlledSumatra(
      EXE,
      (client, proc) => checkOcrSetup(client, proc.pid, setupAppdata, emptyModels, join(tessdata, "eng.traineddata")),
      ["-appdata", setupAppdata, batchSrc],
      { env: { ...process.env, TESSDATA_PREFIX: emptyModels } },
    );
    const aliasDir = join(languageAppdata, "tessdata");
    mkdirSync(aliasDir);
    copyFileSync(join(tessdata, "eng.traineddata"), join(aliasDir, `${alias}.traineddata`));
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await client.waitForRenderIdle();
        await checkOcrLanguage(client, proc.pid, alias);
        await checkRegionOcr(client, "");
        await checkPageOcr(client, "chosen language", 1, "");
        await request(client, ControlCommand.TestInvokeCommand, ["CmdSearchScannedPages"]);
        await pollUntil(
          () => client.request(ControlCommand.TestFindWindowContents),
          ([, output]) => /\bn=4\b/.test(String(output)),
          { timeoutMs: 30_000, error: ([, output]) => `Find did not use the chosen OCR language: ${output}` },
        );
      },
      ["-appdata", languageAppdata, "-search", phrase, "-view", "single page", "-zoom", "fit page", batchSrc],
      { env: { TESSDATA_PREFIX: aliasDir } },
    );
    draw(printed, image, "1");
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        try {
          await checkPageOcr(client, "automatic PNG OCR", 2);
        } catch (error) {
          console.log(
            readFileSync(log, "utf8")
              .split(/\r?\n/)
              .filter((line) => /OCR|PageOcr|RecognizeBitmapText/.test(line))
              .join("\n"),
          );
          throw error;
        }
        const marker = "unchanged before copying OCR text";
        await pollUntil(() => setClipboardText(marker), Boolean);
        await request(client, ControlCommand.TestInvokeCommand, ["CmdSelectCurrentPage"]);
        await request(client, ControlCommand.TestInvokeCommand, ["CmdCopySelection"]);
        await pollUntil(
          () => getClipboardText(),
          (text) => text.includes(phrase),
          {
            error: (text) => `Couldn't copy recognized text from the image: ${text}`,
          },
        );
      },
      ["-log-to-file", log, "-view", "single page", "-zoom", "fit page", image],
    );
    writeFileSync(cancelSrc, before);
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await client.waitForRenderIdle();
        await checkRegionOcr(client);
        const appLog = () => (existsSync(cancelLog) ? readFileSync(cancelLog, "utf8") : "");
        try {
          await checkPageOcr(client, "Tesseract PDF OCR");
        } catch (error) {
          console.log(appLog().slice(-5000));
          throw error;
        }
        await pollUntil(appLog, (text) => text.includes("OCR engine: tesseract"), {
          error: "OcrEngine = tesseract did not select Tesseract",
        });
        await request(client, ControlCommand.TestInvokeCommand, ["CmdRecognizeTextRange pages: 3-28 language: eng"]);
        await pollUntil(appLog, (text) => text.includes("PageOcr: first page recognized in batch of 26"));
        await request(client, ControlCommand.TestInvokeCommand, ["CmdCancelPageOcr"]);
        const stopped = await pollUntil(appLog, (text) => /PageOcr: recognized=\d+ cancelled=1/.test(text));
        const completed = Number(/PageOcr: recognized=(\d+) cancelled=1/.exec(stopped)?.[1]);
        if (!(completed > 0 && completed < 26)) {
          throw new Error(`Cancelled page OCR should retain only completed pages. Recognized ${completed}`);
        }
        const cancel = await runOcrDialog(client, proc.pid, `1-${pageCount}`);
        await pollUntil(appLog, (text) => text.includes("PdfToolJobProgress"), { error: "OCR never started" });
        await cancel();
        await pollUntil(appLog, (text) => text.includes("SaveSearchablePdf: cancelled"), {
          error: "The OCR job did not stop after cancellation",
        });
        if (existsSync(cancelledOut)) {
          throw new Error("Cancelled OCR wrote its destination file");
        }
      },
      ["-appdata", tessAppdata, "-log-to-file", cancelLog, "-view", "single page", "-zoom", "fit page", cancelSrc],
    );
    await checkDiskOcrCache(cacheSrc, printed, png, cacheLog);
  } finally {
    rmSync(tessAppdata, { recursive: true, force: true });
    rmSync(languageAppdata, { recursive: true, force: true });
    rmSync(setupAppdata, { recursive: true, force: true });
    for (const file of [
      src,
      dst,
      printed,
      png,
      image,
      batchSrc,
      text,
      geometry,
      log,
      cancelSrc,
      cancelledOut,
      cancelLog,
      tiltedSrc,
      tiltedDst,
      replaceSrc,
      replaceDst,
      mixedSrc,
      mixedDst,
      mixedTxt,
      mixedOcrTxt,
      toneSrc,
      toneDst,
      toneLog,
      reportSrc,
      reportLog,
      cacheSrc,
      cacheLog,
    ]) {
      rmSync(file, { force: true });
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
