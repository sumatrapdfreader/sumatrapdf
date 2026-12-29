// #6558: ShowDocumentErrors = false keeps the "Errors in document" notification
// from showing on every open (Show Errors stays in the context menu). And the
// closepath-without-current-point warning that iText-modified journal PDFs give
// on every page is harmless, so it isn't counted as a document error.
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { parseTranslations } from "../cmd/trans-dl.ts";
import type { ControlClient } from "./control.ts";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import {
  EXE,
  assemblePdf,
  cmdId,
  pollUntil,
  ROOT,
  runStandalone,
  SLOW_BUILD_FACTOR,
  tmpPath,
  writeAppdata,
} from "./util.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";
import { enumWindows, getWindowPid, getWindowText, isWindowVisible, sleep } from "./winapi.ts";

function pdfWithContent(stream: string): string {
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    "<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R >>",
    `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`,
  ]);
}

// a broken startxref: MuPDF repairs the file and warns
function brokenPdf(): string {
  return pdfWithContent("0 0 m 100 100 l S").replace(/startxref\s+\d+/, "startxref 999999");
}

type Errors = { errors: boolean; shown: boolean; raw: string };

async function docErrors(client: ControlClient): Promise<Errors> {
  const [code, raw] = await client.request(ControlCommand.TestDocErrors, []);
  const m = /^OK errors=(\d) shown=(\d)/.exec(String(raw ?? ""));
  if (code !== 0 || !m) throw new Error(`issue-6558: TestDocErrors: ${raw}`);
  return { errors: m[1] === "1", shown: m[2] === "1", raw: String(raw) };
}

// the notification comes up once the page is loaded: wait for it, or for long
// enough that it would have
async function settled(client: ControlClient, wantShown: boolean): Promise<Errors> {
  const deadline = Date.now() + 2_000 * SLOW_BUILD_FACTOR;
  let e: Errors;
  do {
    await client.waitForRenderIdle();
    e = await docErrors(client);
    if (wantShown === e.shown && (e.shown || Date.now() > deadline - 1_000)) return e;
    await sleep(100);
  } while (Date.now() < deadline);
  return e;
}

async function check(
  dir: string,
  pdf: string,
  settings: string,
  what: string,
  wantErrors: boolean,
  wantShown: boolean,
) {
  const appdata = join(dir, `appdata-${what}`);
  mkdirSync(appdata, { recursive: true });
  writeFileSync(join(appdata, "SumatraPDF-settings.txt"), settings);
  await withControlledSumatra(
    EXE,
    async (client) => {
      const e = await settled(client, wantShown);
      if (e.errors !== wantErrors || e.shown !== wantShown) {
        throw new Error(`issue-6558: ${what}: want errors=${wantErrors} shown=${wantShown}, got ${e.raw}`);
      }
    },
    ["-appdata", appdata, pdf],
  );
}

// #6811: the Errors and Help menu windows used hardcoded English titles.
async function checkWindowTitles(pdf: string, lang: string, translations: Map<string, string>) {
  const dir = writeAppdata(`issue-6811-${lang}`, `UiLanguage = ${lang}`);
  const { client, proc, frame } = await launchControlled(["-appdata", dir, pdf]);
  async function check(cmd: string, title: string, visible = true) {
    const expected = translations.get(title) || title;
    sendCommand(frame, cmdId(cmd));
    await pollUntil(
      () => {
        const titles: string[] = [];
        enumWindows((h) => {
          if (h !== frame && getWindowPid(h) === proc.pid && isWindowVisible(h)) titles.push(getWindowText(h));
          return true;
        });
        return titles;
      },
      (titles) => (visible ? titles.includes(expected) : !titles.includes(expected) && !titles.includes(title)),
      { error: (titles) => `issue-6811: "${expected}" visible=${visible}, got ${JSON.stringify(titles)}` },
    );
  }
  try {
    await settled(client, true);
    await check("CmdDebugToggleRenderInfo", "Render Queue Info");
    await check("CmdDebugToggleRenderInfo", "Render Queue Info", false);
    await check("CmdDebugToggleCacheInfo", "Cache Info");
    // The active window must still close after its translated title changes.
    if (lang === "cn") await client.request(ControlCommand.TestFindUiState, ["language-en"]);
    await check("CmdDebugToggleCacheInfo", "Cache Info", false);
    if (lang === "cn") await client.request(ControlCommand.TestFindUiState, ["language-cn"]);
    await check("CmdShowErrors", "Errors");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath("issue-6558");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const broken = join(dir, "broken.pdf");
  writeFileSync(broken, brokenPdf(), "latin1");
  const closepath = join(dir, "closepath.pdf");
  // `h` first: a closepath with no current point, as iText 7 writes
  writeFileSync(closepath, pdfWithContent("h 0 0 m 100 100 l S"), "latin1");

  await check(dir, broken, "", "default", true, true);
  await check(dir, broken, "ShowDocumentErrors = false\n", "setting-off", true, false);
  await check(dir, closepath, "", "closepath", false, false);
  if (IS_WIN) {
    const catalog = Bun.file(join(ROOT, ".work", "translations.txt"));
    if (!catalog.size) {
      console.log("SKIP issue-6811: no translations in this build");
      return;
    }
    const { perLang } = parseTranslations(await catalog.text());
    for (const lang of ["cn", "fr"]) {
      const translations = perLang.get(lang);
      const title = translations?.get("Errors");
      if (!translations || !title || title === "Errors")
        throw new Error(`issue-6811: missing Errors translation for ${lang}`);
      await checkWindowTitles(broken, lang, translations);
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
