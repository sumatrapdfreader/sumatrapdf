/**
 * Maintain SumatraPDF translations with apptranslator as the source of truth.
 *
 * Local cache (gitignored via .work/):
 *   .work/translations.txt       languages complete enough for the binary
 *   (the build's prebuild, cmd/pack-embedded-prebuild.cmd, packs it with
 *   markdown-it/pele/manual into out/<cfg>/embedded[-static].lzsa = IDR_EMBEDDED_PAK)
 *
 * Flow:
 *   1. Extract Tr() / TrN() strings from src + command names + home page tips
 *   2. POST them to /api/dltransfor (marks active strings; returns sha1 + translations)
 *   3. Fix suspicious translations (trailing whitespace / \n / \r) via /api/edittranslation
 *      as user "ai fix"
 *   4. GET /api/dltranshist (every string the server ever had) and index it by
 *      English text with '&' and a trailing "..." stripped, case-insensitive: a
 *      string that only moved or lost its access key, gained or lost "...", or
 *      changed case ("Foo Bar" -> "Foo bar") reuses the old translations (adding /
 *      removing the ellipsis, matching the case), submitted as user "ai auto"
 *   5. If any language is still missing translations:
 *        - translate with Claude or Grok
 *        - submit each via /api/edittranslation as user "ai claude" / "ai grok"
 *          only when that lang+string has no translation yet (never overwrite)
 *   6. Re-download (should now include submitted translations)
 *   7. Write filtered .work/translations.txt
 *
 * Usage:
 *   bun cmd/trans-dl.ts                 # production apptranslator + Claude if key set
 *   bun cmd/trans-dl.ts --local         # http://127.0.0.1:9311
 *   bun cmd/trans-dl.ts --server URL
 *   bun cmd/trans-dl.ts --ai=claude|grok|none
 *   bun cmd/trans-dl.ts --no-ai         # download + fix suspicious + filter (no AI fill)
 *   bun cmd/trans-dl.ts --lang de       # only fill missing for one language
 *   bun cmd/trans-dl.ts --lang br --retranslate  # refill AI/wrong br (not Breton)
 *   bun cmd/trans-dl.ts --max-submit N  # cap AI submissions (for testing; fixes always run)
 *   bun cmd/trans-dl.ts --download-only # only reads: for release builds in CI
 */

import { readFileSync, writeFileSync, readdirSync, existsSync, mkdirSync } from "node:fs";
import { glossaryPrompt } from "./helper/translation-glossary.ts";
import { gLangs } from "./regenerate-translation-languages.ts";
import { join, extname } from "node:path";
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { commands, commandAltDescs } from "./gen-commands";
import {
  APP_NAME,
  DEFAULT_SERVER,
  LOCAL_SERVER,
  fetchTextWithRetry,
  readSecret,
  submitTranslation,
  tryGetTransSecret,
} from "./helper/apptranslator.ts";

// strings that should not be sent for translation
// (e.g. command names whose display text is set dynamically)
const translationBlacklist: string[] = ["Toggle Windows Previewer", "Toggle Windows Search Filter"];

const workDir = ".work";
const translationsTxtPath = join(workDir, "translations.txt");

const translationPattern = /\b(?:TrN|TrD|Tr)\("(.*?)"\)/g;

type AiProvider = "claude" | "grok" | "none";

interface CliArgs {
  server: string;
  ai: AiProvider;
  langs: Set<string> | null; // null = all
  maxSubmit: number; // 0 = unlimited
  retranslate: boolean; // refill existing AI/wrong translations for --lang
  downloadOnly: boolean; // only read the server
}

function parseArgs(argv: string[]): CliArgs {
  let server = process.env["APPTRANSLATOR_URL"] ?? DEFAULT_SERVER;
  let ai: AiProvider = "claude";
  let langs: Set<string> | null = null;
  let maxSubmit = 0;
  let retranslate = false;
  let downloadOnly = false;

  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--local") {
      server = LOCAL_SERVER;
    } else if (a === "--server" && argv[i + 1]) {
      server = argv[++i];
    } else if (a.startsWith("--server=")) {
      server = a.slice("--server=".length);
    } else if (a === "--no-ai") {
      ai = "none";
    } else if (a === "--ai" && argv[i + 1]) {
      ai = parseAi(argv[++i]);
    } else if (a.startsWith("--ai=")) {
      ai = parseAi(a.slice("--ai=".length));
    } else if (a === "--lang" && argv[i + 1]) {
      if (!langs) langs = new Set();
      langs.add(normalizeLangCode(argv[++i]));
    } else if (a.startsWith("--lang=")) {
      if (!langs) langs = new Set();
      langs.add(normalizeLangCode(a.slice("--lang=".length)));
    } else if (a === "--max-submit" && argv[i + 1]) {
      maxSubmit = parseInt(argv[++i], 10) || 0;
    } else if (a.startsWith("--max-submit=")) {
      maxSubmit = parseInt(a.slice("--max-submit=".length), 10) || 0;
    } else if (a === "--retranslate") {
      retranslate = true;
    } else if (a === "--download-only") {
      downloadOnly = true;
    } else if (a === "--help" || a === "-h") {
      console.log(`Usage: bun cmd/trans-dl.ts [options]
  --local              use ${LOCAL_SERVER}
  --server URL         apptranslator base URL (default ${DEFAULT_SERVER})
  --ai=claude|grok|none  AI for missing translations (default claude)
  --no-ai              same as --ai=none
  --lang CODE          only fill this language (repeatable; br-pt/pt-br → br)
  --retranslate        refill AI-authored (and Breton-looking br) strings; requires --lang
  --max-submit N       stop after N AI submissions (testing)
  --download-only      write .work/translations.txt and change nothing on the
                       server; fails without TRANS_UPLOAD_SECRET (release builds)`);
      process.exit(0);
    } else {
      throw new Error(`Unknown arg: ${a} (try --help)`);
    }
  }
  if (retranslate && (!langs || langs.size === 0)) {
    throw new Error("--retranslate requires --lang");
  }
  return { server: server.replace(/\/$/, ""), ai, langs, maxSubmit, retranslate, downloadOnly };
}

// Project codes are not always ISO 639-1 (br = Brazilian Portuguese, not Breton).
function normalizeLangCode(code: string): string {
  const c = code.trim();
  if (c === "br-pt" || c.toLowerCase() === "pt-br") return "br";
  return c;
}

function parseAi(s: string): AiProvider {
  if (s === "claude" || s === "grok" || s === "none") return s;
  throw new Error(`--ai must be claude|grok|none, got '${s}'`);
}

function extractTranslations(s: string): string[] {
  const res: string[] = [];
  for (const match of s.matchAll(translationPattern)) {
    res.push(match[1]);
  }
  for (const match of s.matchAll(/\bHostTr\((?:StrL\()?"(.*?)"\)/g)) {
    res.push(match[1]);
  }
  return res;
}

function getFilesToProcess(): string[] {
  const res: string[] = [];
  const walk = (dir: string) => {
    for (const entry of readdirSync(dir, { withFileTypes: true })) {
      const path = join(dir, entry.name);
      if (entry.isDirectory()) {
        walk(path);
      } else if (entry.isFile() && extname(entry.name).toLowerCase() === ".cpp") {
        res.push(path);
      }
    }
  };
  walk("src");
  return res;
}

function extractStringsFromCFilesNoPaths(): string[] {
  const files = getFilesToProcess();
  console.log(`Files to process: ${files.length}`);
  const allStrs: string[] = [];
  for (const path of files) {
    const content = readFileSync(path, "utf-8");
    allStrs.push(...extractTranslations(content));
  }
  const unique = [...new Set(allStrs)];
  console.log(`${unique.length} strings to translate`);
  return unique;
}

// home page tips: one per line of the sumatraTips raw string, translated at
// runtime with Tr(line). Their markup ([text](link), (Kbd/...)) must survive
const tipsPattern = /^(?:static )?Str sumatraTips = StrL\(R"tips\(([\s\S]*?)\)tips"\);/m;

function extractTips(): string[] {
  const tips: string[] = [];
  // orig and ng share the tips
  {
    const path = join("src", "shared", "HomePageCommon.cpp");
    const m = tipsPattern.exec(readFileSync(path, "utf-8"));
    if (!m) throw new Error(`sumatraTips not found in ${path}`);
    tips.push(
      ...m[1]
        .split("\n")
        .map((s) => s.trim())
        .filter((s) => s.length > 0),
    );
  }
  console.log(`${tips.length} tips`);
  return tips;
}

export function extractStringsToTranslate(): string[] {
  const strs = extractStringsFromCFilesNoPaths();
  strs.push(...extractTips());
  for (let i = 1; i < commands.length; i += 2) {
    strs.push(commands[i]);
  }
  strs.push(...commandAltDescs.map(([, desc]) => desc));
  const unique = [...new Set(strs)];
  for (const bl of translationBlacklist) {
    if (!unique.includes(bl)) {
      throw new Error(`Blacklisted string "${bl}" not found in strings to translate`);
    }
  }
  const blacklistSet = new Set(translationBlacklist);
  const filtered = unique.filter((s) => !blacklistSet.has(s));
  console.log(
    `${filtered.length} unique strings to translate (including command descriptions, ${translationBlacklist.length} blacklisted)`,
  );
  return filtered;
}

/** Minimal empty cache when we cannot talk to apptranslator (no secret). */
function writeEmptyTranslations(): void {
  mkdirSync(workDir, { recursive: true });
  writeFileSync(translationsTxtPath, "", "utf-8");
  console.log(`Wrote empty ${translationsTxtPath} (translations skipped)`);
}

interface DownloadResult {
  full: string; // complete response text
  sha1: string; // sha1 of translation body (line 2 of response)
  body: string; // translation body after the two header lines
}

function parseDownloadResponse(text: string): DownloadResult {
  // Format:
  //   AppTranslator: SumatraPDF\n
  //   <sha1>\n
  //   <body...\n>
  const nl1 = text.indexOf("\n");
  if (nl1 < 0) throw new Error("invalid download: no first newline");
  const header = text.slice(0, nl1);
  if (!header.startsWith("AppTranslator:")) {
    throw new Error(`invalid download header: ${header.slice(0, 80)}`);
  }
  const nl2 = text.indexOf("\n", nl1 + 1);
  if (nl2 < 0) throw new Error("invalid download: no sha1 line");
  const sha1 = text.slice(nl1 + 1, nl2).trim();
  if (!/^[0-9a-f]{40}$/i.test(sha1)) {
    throw new Error(`invalid download sha1: '${sha1}'`);
  }
  // body is everything after second newline; response usually ends with extra \n
  let body = text.slice(nl2 + 1);
  if (body.endsWith("\n")) {
    body = body.slice(0, -1);
  }
  return { full: text, sha1, body };
}

function readLocalSha1(): string | null {
  if (!existsSync(translationsTxtPath)) {
    return null;
  }
  try {
    const text = readFileSync(translationsTxtPath, "utf-8");
    return parseDownloadResponse(text).sha1;
  } catch {
    return null;
  }
}

async function downloadTranslations(server: string, strs: string[], secret: string): Promise<DownloadResult> {
  const timeStart = performance.now();
  const uri = `${server}/api/dltransfor?app=${encodeURIComponent(APP_NAME)}&secret=${encodeURIComponent(secret)}`;
  const body = strs.join("\n");
  console.log(`POST ${uri} (${strs.length} strings, ${body.length} bytes)`);
  const resp = await fetch(uri, { method: "POST", body });
  if (!resp.ok) {
    const errBody = await resp.text();
    throw new Error(`download HTTP ${resp.status}: ${resp.statusText}\n${errBody.slice(0, 500)}`);
  }
  const text = await resp.text();
  const parsed = parseDownloadResponse(text);
  // verify body sha1 matches header
  const computed = createHash("sha1").update(parsed.body, "utf8").digest("hex");
  // server sha1 is of the joined lines before final trailing newline handling;
  // trust server sha1 for cache comparison; only warn if wildly off
  if (computed !== parsed.sha1) {
    // body may differ by trailing newline conventions; still use server sha1
    console.log(`note: local body sha1 ${computed} != header ${parsed.sha1} (using header)`);
  }
  const elapsed = ((performance.now() - timeStart) / 1000).toFixed(1);
  console.log(`download finished in ${elapsed}s, sha1=${parsed.sha1}`);
  return parsed;
}

interface BadTranslation {
  currString: string;
  orig: string;
  fixed: string;
}

function fixTranslation(s: string): string {
  s = s.trim();
  if (s.endsWith("\\n")) s = s.slice(0, -2);
  if (s.endsWith("\\r")) s = s.slice(0, -2);
  if (s.endsWith("\\n")) s = s.slice(0, -2);
  s = s.trim();
  return s;
}

// command palette switches ("& Thumbnails"): the character and space are the
// mode prefix and must start every translation. Translators took "&" for an
// access key and dropped it ("Duimnaels", "サムネイル(&T)").
const kPalettePrefixRe = /^([>@#$%&*=]) \S/;

function fixPalettePrefix(english: string, line: string): string {
  const m = kPalettePrefixRe.exec(english);
  const colonIdx = line.indexOf(":");
  if (!m || colonIdx < 0) return line;
  const prefix = m[1] + " ";
  let t = line.slice(colonIdx + 1);
  if (t.startsWith(prefix)) return line;
  // "&Vignette" => "Vignette", "サムネイル(&T)" => "サムネイル"
  if (t.startsWith(m[1])) t = t.slice(1);
  t = t.replace(/\s*\(&.\)$/, "").trim();
  if (t.length === 0) return line;
  return `${line.slice(0, colonIdx)}:${prefix}${t}`;
}

function fixTranslations(d: string): { fixed: string; badTranslations: BadTranslation[] } {
  const badTranslations: BadTranslation[] = [];
  const lines = d.split("\n");
  const result: string[] = [];
  let currString = "";

  for (const line of lines) {
    if (line.startsWith(":")) {
      currString = line.substring(1);
      result.push(line);
      continue;
    }
    const fixed = fixPalettePrefix(currString, fixTranslation(line));
    if (line !== fixed) {
      badTranslations.push({ currString, orig: line, fixed });
    }
    result.push(fixed);
  }
  return { fixed: result.join("\n"), badTranslations };
}

function printBadTranslations(server: string, badTranslations: BadTranslation[]): void {
  if (badTranslations.length === 0) return;
  badTranslations.sort((a, b) => a.orig.localeCompare(b.orig));
  let currLang = "";
  for (const bt of badTranslations) {
    const lang = bt.orig.split(":")[0];
    if (lang !== currLang) {
      currLang = lang;
      console.log(`\n${server}/app/${APP_NAME}/${lang}`);
    }
    console.log(`${bt.currString}\n  '${bt.orig}' => '${bt.fixed}'`);
  }
}

/**
 * Sometimes translators press Enter at the end of a string, or leave trailing
 * whitespace. The download escapes real newlines as \n/\r; fixTranslation strips
 * those and surrounding whitespace. Push the cleaned value back so apptranslator
 * stays the source of truth (local-only fix would reappear every download).
 */
async function submitFixedSuspicious(
  server: string,
  secret: string,
  badTranslations: BadTranslation[],
): Promise<number> {
  if (badTranslations.length === 0) return 0;

  console.log(`\n${badTranslations.length} suspicious translation(s) to fix via API:`);
  printBadTranslations(server, badTranslations);

  let n = 0;
  let nSkip = 0;
  for (const bt of badTranslations) {
    const colonIdx = bt.fixed.indexOf(":");
    if (colonIdx < 0) {
      console.log(`  skip (no lang:): '${bt.fixed}'`);
      nSkip++;
      continue;
    }
    const lang = bt.fixed.slice(0, colonIdx);
    const translation = bt.fixed.slice(colonIdx + 1);
    // empty after cleanup would wipe the translation on the server
    if (translation.length === 0) {
      console.log(`  skip empty fix for ${lang}: ${bt.currString}`);
      nSkip++;
      continue;
    }
    await submitTranslation(server, secret, "ai fix", lang, bt.currString, translation);
    n++;
  }
  console.log(`submitted ${n} fixed suspicious translation(s)${nSkip > 0 ? ` (${nSkip} skipped)` : ""}`);
  return n;
}

interface ParsedTranslations {
  perLang: Map<string, Map<string, string>>;
  allStrings: string[];
  // snapshot of perLang from the download, before in-memory auto-fill.
  // /api/edittranslation always appends (latest wins), so AI/auto submit
  // must consult this — not perLang, which autoAdd mutates.
  fromServer: Map<string, Map<string, string>>;
}

function clonePerLang(src: Map<string, Map<string, string>>): Map<string, Map<string, string>> {
  const out = new Map<string, Map<string, string>>();
  for (const [lang, m] of src) {
    out.set(lang, new Map(m));
  }
  return out;
}

export function parseTranslations(d: string): ParsedTranslations {
  // d is full download (with header) or body-only; skip AppTranslator / sha1 lines
  const lines = d.split("\n");
  let start = 0;
  if (lines[0]?.startsWith("AppTranslator:")) {
    start = 2;
  }
  const a = lines.slice(start);
  const perLang = new Map<string, Map<string, string>>();
  const allStrings: string[] = [];
  let currString = "";

  for (const s of a) {
    if (s.length === 0) continue;
    if (s.startsWith(":")) {
      currString = s.substring(1);
      allStrings.push(currString);
      continue;
    }
    const colonIdx = s.indexOf(":");
    if (colonIdx === -1) continue;
    const lang = s.substring(0, colonIdx);
    if (lang.length > 5) throw new Error(`lang too long: '${lang}'`);
    const trans = s.substring(colonIdx + 1);
    let m = perLang.get(lang);
    if (!m) {
      m = new Map();
      perLang.set(lang, m);
    }
    m.set(currString, trans);
  }
  return { perLang, allStrings, fromServer: clonePerLang(perLang) };
}

function existingTranslation(
  perLang: Map<string, Map<string, string>>,
  lang: string,
  english: string,
): string | undefined {
  const t = perLang.get(lang)?.get(english);
  return t !== undefined && t.length > 0 ? t : undefined;
}

function stripAmpersand(s: string): string {
  return s.replaceAll("&", "");
}

// RFC 4180: fields separated by ',', quoted with '"', '""' inside quotes is
// a literal quote, newlines allowed inside quotes
function parseCsv(text: string): string[][] {
  const rows: string[][] = [];
  let row: string[] = [];
  let field = "";
  let inQuotes = false;
  const n = text.length;
  for (let i = 0; i < n; i++) {
    const c = text[i];
    if (inQuotes) {
      if (c !== '"') {
        field += c;
      } else if (text[i + 1] === '"') {
        field += '"';
        i++;
      } else {
        inQuotes = false;
      }
      continue;
    }
    if (c === '"') {
      inQuotes = true;
    } else if (c === ",") {
      row.push(field);
      field = "";
    } else if (c === "\n" || c === "\r") {
      if (c === "\r" && text[i + 1] === "\n") i++;
      row.push(field);
      rows.push(row);
      row = [];
      field = "";
    } else {
      field += c;
    }
  }
  if (field.length > 0 || row.length > 0) {
    row.push(field);
    rows.push(row);
  }
  return rows;
}

// latest translation of every string the server ever had, active or not:
// lang -> english -> translation. Empty translation means removed.
type ServerHistory = Map<string, Map<string, string>>;

const kHistoryRecordTrans = "t";
const kHistoryRecordFields = 6; // t, time, user, lang, english, translation

// GET /api/dltranshist returns the whole edits log, oldest first, so the
// last edit of a (lang, english) pair wins
export async function downloadHistory(server: string, secret: string): Promise<ServerHistory> {
  const timeStart = performance.now();
  const app = encodeURIComponent(APP_NAME);
  const uri = `${server}/api/dltranshist?app=${app}&size=0&secret=${encodeURIComponent(secret)}`;
  const text = await fetchTextWithRetry(uri, "dltranshist");
  const hist: ServerHistory = new Map();
  let nEdits = 0;
  for (const rec of parseCsv(text)) {
    if (rec[0] !== kHistoryRecordTrans || rec.length !== kHistoryRecordFields) continue;
    const [, , , lang, english, translation] = rec;
    let m = hist.get(lang);
    if (!m) {
      m = new Map();
      hist.set(lang, m);
    }
    m.set(english, translation);
    nEdits++;
  }
  const elapsed = ((performance.now() - timeStart) / 1000).toFixed(1);
  console.log(`history: ${nEdits} edits, ${hist.size} langs, ${text.length} bytes in ${elapsed}s`);
  return hist;
}

// translations found under the same English text with '&' and a trailing "..." removed, ignoring case
interface StrippedMatch {
  english: string;
  translation: string;
}

// lang -> lower-cased english without '&' and "..." -> translated strings that share it
type StrippedIndex = Map<string, Map<string, StrippedMatch[]>>;

// "Save As..." / "Loading %s ..."
const kEnglishDotsRe = /\s*\.\.\.$/;
// translations end with "..." or "…", sometimes before a CJK access key suffix: "另存為...(&A)"
const kTransDotsRe = /\s*(?:\.\.\.|…)(&?)(\s*\(&?[^\s()]\))?$/u;
// Hebrew translators sometimes typed the dots first ("...שמור"), as an LTR editor shows them
const kTransLeadingDotsRe = /^(?:\.\.\.|…)\s*/u;

function hasEnglishDots(s: string): boolean {
  return kEnglishDotsRe.test(s);
}

function stripCaseKey(english: string): string {
  return stripAmpersand(english).replace(kEnglishDotsRe, "");
}

function stripKey(english: string): string {
  return stripCaseKey(english).toLowerCase();
}

// languages that capitalize nouns: a word's case there isn't English title case
const kNounCapsLangs = new Set(["de"]);

function isCased(ch: string): boolean {
  return ch.toUpperCase() !== ch.toLowerCase();
}

function isUpper(ch: string): boolean {
  return isCased(ch) && ch === ch.toUpperCase();
}

function setCharCase(s: string, i: number, upper: boolean): string {
  const ch = s[i]!;
  return s.slice(0, i) + (upper ? ch.toUpperCase() : ch.toLowerCase()) + s.slice(i + 1);
}

// words with their offsets; '&' may sit inside a word ("&Datei", "Spei&chern")
function findWords(s: string): { word: string; start: number }[] {
  return [...s.matchAll(/[\p{L}\p{M}&]+/gu)].map((m) => ({ word: m[0], start: m.index! }));
}

// index of the word's first letter, -1 if none
function firstLetterIdx(word: string): number {
  return word.search(/\p{L}/u);
}

// Re-case a translation of srcEnglish for dstEnglish, which differs only in
// case. The first letter follows the English one. When English lowered later
// words ("Foo Bar" -> "Foo bar"), title-cased translation words are lowered
// too, except names English kept ("Open in Windows") and all-caps or mixed-case
// words ("PDF", "SumatraPDF"). Uncased scripts (CJK, Arabic) are unchanged.
export function matchTransCase(srcEnglish: string, dstEnglish: string, t: string, lang = ""): string {
  const srcWords = findWords(stripAmpersand(srcEnglish));
  const dstWords = findWords(stripAmpersand(dstEnglish));
  if (srcWords.length === 0 || srcWords.length !== dstWords.length) return t;
  const nounCaps = kNounCapsLangs.has(lang);

  // first letter of the whole string
  const srcFirst = srcWords[0]!.word[0]!;
  const dstFirst = dstWords[0]!.word[0]!;
  const transWords = findWords(t);
  if (transWords.length === 0) return t;
  const tw0 = transWords[0]!;
  const i0 = tw0.start + firstLetterIdx(tw0.word);
  const wantUpper = isUpper(dstFirst);
  const firstChanged = isUpper(srcFirst) !== wantUpper;
  if (firstChanged && isCased(t[i0]!) && (wantUpper || !nounCaps)) {
    t = setCharCase(t, i0, wantUpper);
  }

  // later words English lowered, and capitalized words it kept (names)
  let lowered = false;
  const keptCaps = new Set<string>();
  for (let i = 1; i < srcWords.length; i++) {
    const src = srcWords[i]!.word;
    const dst = dstWords[i]!.word;
    if (isUpper(src[0]!) && !isUpper(dst[0]!)) lowered = true;
    if (isUpper(dst[0]!)) keptCaps.add(dst.toLowerCase());
  }
  if (!lowered || nounCaps) return t;

  for (let i = 1; i < transWords.length; i++) {
    const { word, start } = transWords[i]!;
    const letters = stripAmpersand(word);
    if (letters.length < 2 || !isUpper(letters[0]!)) continue;
    if ([...letters.slice(1)].some(isUpper)) continue;
    if (keptCaps.has(letters.toLowerCase())) continue;
    t = setCharCase(t, start + firstLetterIdx(word), false);
  }
  return t;
}

function hasTransDots(t: string): boolean {
  return kTransDotsRe.test(t) || kTransLeadingDotsRe.test(t);
}

// "&Open..." -> "&Open"; "另存為...(&A)" -> "另存為(&A)"; "...שמור" -> "שמור"
export function removeTransDots(t: string): string {
  if (kTransDotsRe.test(t)) {
    return t.replace(kTransDotsRe, (_m, amp: string, suffix: string | undefined) => amp + (suffix ?? ""));
  }
  return t.replace(kTransLeadingDotsRe, "");
}

// "&Open" -> "&Open..."; "另存為(&A)" -> "另存為(&A)...", as most CJK translations and Windows do.
// In RTL text the dots go at the logical end too: bidi shows them on the left, where reading ends.
// A trailing '&' ("حول&") stays last, or the dots would become the access key.
export function addTransDots(t: string, dots: string): string {
  if (hasTransDots(t)) return t;
  if (t.endsWith("&")) return t.slice(0, -1) + dots + "&";
  return t + dots;
}

// the language's own ellipsis: "...", "…" or " …" (Slovenian), whichever its translations use most
function langDots(pt: ParsedTranslations, lang: string): string {
  const counts = new Map<string, number>();
  for (const [english, t] of pt.fromServer.get(lang) ?? []) {
    if (!hasEnglishDots(english)) continue;
    const m = /(\s*(?:\.\.\.|…))&?(?:\s*\(&?[^\s()]\))?$/u.exec(t);
    if (!m) continue;
    counts.set(m[1]!, (counts.get(m[1]!) ?? 0) + 1);
  }
  let best = "...";
  let bestN = 0;
  for (const [dots, n] of counts) {
    if (n > bestN) {
      best = dots;
      bestN = n;
    }
  }
  return best;
}

function addToIndex(index: StrippedIndex, lang: string, english: string, translation: string): void {
  if (translation.length === 0) return;
  // the server history keeps bad translations: don't reuse them for new strings
  if (wrongTranslationScript(lang, english, translation)) return;
  let byStripped = index.get(lang);
  if (!byStripped) {
    byStripped = new Map();
    index.set(lang, byStripped);
  }
  const key = stripKey(english);
  let matches = byStripped.get(key);
  if (!matches) {
    matches = [];
    byStripped.set(key, matches);
  }
  const existing = matches.find((m) => m.english === english);
  if (existing) {
    existing.translation = translation;
  } else {
    matches.push({ english, translation });
  }
}

// server history first, then the current download on top (it is newer)
function buildStrippedIndex(hist: ServerHistory | null, pt: ParsedTranslations): StrippedIndex {
  const index: StrippedIndex = new Map();
  for (const [lang, m] of hist ?? []) {
    for (const [english, translation] of m) addToIndex(index, lang, english, translation);
  }
  for (const [lang, m] of pt.fromServer) {
    for (const [english, translation] of m) addToIndex(index, lang, english, translation);
  }
  return index;
}

// "Show &Toolbar" -> "Sh&ow Toolbar" keeps the translation as is (its own
// '&' stays where the translator put it); "Show Toolbar" from "Show &Toolbar"
// drops the '&'. A match with our case is preferred, then one whose '&' status
// equals ours, the newest among equals; a match in another case is re-cased
// (matchTransCase). The result ends with the language's ellipsis exactly when
// the English does, also when the translator dropped or added it: "P&roperties..."
// from "プロパティ(&R)" is "プロパティ(&R)...".
export function pickStrippedMatch(
  english: string,
  matches: StrippedMatch[],
  dots = "...",
  lang = "",
): string | undefined {
  const wantAmp = english.includes("&");
  const caseKey = stripCaseKey(english);
  const score = (c: StrippedMatch) =>
    (stripCaseKey(c.english) === caseKey ? 2 : 0) + (c.english.includes("&") === wantAmp ? 1 : 0);
  let m: StrippedMatch | undefined;
  for (const c of matches) {
    if (c.english === english) continue;
    if (!m || score(c) >= score(m)) m = c;
  }
  if (!m) return undefined;

  let t = wantAmp ? m.translation : stripAmpersand(m.translation);
  if (stripCaseKey(m.english) !== caseKey) {
    t = matchTransCase(m.english, english, t, lang);
  }
  return hasEnglishDots(english) ? addTransDots(t, dots) : removeTransDots(t);
}

/** Fill untranslated strings from translations of the same text modulo '&', "..." and case (local only until submitted). */
function autoAddStrippedMatches(pt: ParsedTranslations, index: StrippedIndex): Map<string, Map<string, string>> {
  const { perLang, allStrings } = pt;
  const added = new Map<string, Map<string, string>>();
  let nAdded = 0;
  for (const [lang, translations] of perLang) {
    if (lang === "en") continue;
    const byStripped = index.get(lang);
    if (!byStripped) continue;
    const dots = langDots(pt, lang);
    for (const s of allStrings) {
      if (existingTranslation(perLang, lang, s) !== undefined) continue;
      const matches = byStripped.get(stripKey(s));
      if (!matches) continue;
      const trans = pickStrippedMatch(s, matches, dots, lang);
      if (!trans) continue;
      translations.set(s, trans);
      let m = added.get(lang);
      if (!m) {
        m = new Map();
        added.set(lang, m);
      }
      m.set(s, trans);
      nAdded++;
    }
  }
  if (nAdded > 0) {
    console.log(`autoAddStrippedMatches: ${nAdded} candidates to submit`);
  }
  return added;
}

const kLangNameByCode = new Map(gLangs.filter(([code]) => code !== "en").map(([code, name]) => [code, name]));

function langDisplayName(code: string): string {
  return kLangNameByCode.get(code) ?? code;
}

// AI translation order: most widely spoken first (rough L1+L2 speaker ranks).
// Polish is forced first (project preference), then global popularity.
// Codes not listed fall to the end (stable by code).
const kAiLangPopularityOrder: string[] = [
  "pl", // Polish — first by request
  "cn", // Chinese Simplified (~1.1B)
  "es", // Spanish (~550M)
  "hi", // Hindi (~600M)
  "ar", // Arabic (~400M)
  "fr", // French (~300M)
  "bn", // Bengali (~270M)
  "br", // Portuguese Brazil (~230M)
  "ru", // Russian (~250M)
  "pt", // Portuguese Portugal
  "id", // Indonesian (~200M)
  "de", // German (~130M)
  "ja", // Japanese (~125M)
  "pa", // Punjabi (~125M)
  "fa", // Persian (~110M)
  "jv", // Javanese (~80M)
  "tr", // Turkish (~85M)
  "kr", // Korean (~80M)
  "vn", // Vietnamese (~85M)
  "ta", // Tamil (~75M)
  "it", // Italian (~65M)
  "th", // Thai (~60M)
  "tw", // Chinese Traditional (~30M+)
  "uk", // Ukrainian (~40M)
  "my", // Malay
  "ml", // Malayalam
  "ro", // Romanian
  "nl", // Dutch
  "tl", // Tagalog
  "hu", // Hungarian
  "el", // Greek
  "cz", // Czech
  "sv", // Swedish
  "he", // Hebrew
  "az", // Azerbaijani
  "ne", // Nepali
  "bg", // Bulgarian
  "sr-rs", // Serbian Cyrillic
  "sp-rs", // Serbian Latin
  "sk", // Slovak
  "hr", // Croatian
  "dk", // Danish
  "fi", // Finnish
  "no", // Norwegian Bokmål
  "nn", // Norwegian Nynorsk
  "si", // Sinhala
  "mm", // Burmese
  "ku", // Sorani Kurdish
  "uz", // Uzbek
  "lt", // Lithuanian
  "sl", // Slovenian
  "lv", // Latvian
  "et", // Estonian
  "ka", // Georgian
  "sq", // Albanian
  "bs", // Bosnian
  "by", // Belarusian
  "mk", // Macedonian
  "am", // Armenian
  "ca", // Catalan
  "ca-xv", // Catalan-Valencian
  "gl", // Galician
  "eu", // Basque
  "af", // Afrikaans
  "cy", // Welsh
  "ga", // Irish
  "fo", // Faroese
  "fy-nl", // Frisian
  "co", // Corsican
  "sn", // Shona
  "sat", // Santali
  "kw", // Cornish
];

// rank index once (first occurrence wins)
const kAiLangRank = new Map(kAiLangPopularityOrder.map((code, i) => [code, i]));

function aiLangRank(lang: string): number {
  return kAiLangRank.get(lang) ?? 10_000 + lang.charCodeAt(0);
}

/** Sort language codes by static popularity (Polish first). */
function sortLangsByPopularity(langs: Iterable<string>): string[] {
  return [...new Set(langs)]
    .filter((l) => l !== "en")
    .sort((a, b) => {
      const ra = aiLangRank(a);
      const rb = aiLangRank(b);
      if (ra !== rb) return ra - rb;
      return a.localeCompare(b);
    });
}

function isAiFillAuthor(user: string): boolean {
  const u = user.trim().toLowerCase();
  return u === "ai" || u === "ai claude" || u === "ai grok" || u === "ai auto";
}

// Distinctive Breton (ISO 639-1 "br") — used when AI treated project code "br" as Breton.
function looksLikeBreton(s: string): boolean {
  return /c'h|n'eo|pennroll|skeudenn|diouzh|a-raok|war-lerc|teñval|golver|ivinell|drekleur|hêrezh|flapañ|teuliadur|nullañ|poazhañ|staliadur|sinedoù|bihanaat|astenn betek|n'haller|kreizañ|glaou|dibab mammenn|gwaskañ|dizielfennañ|disifriñ|dilemel|restroù|stagañ|pellgargañ|embann|gant an |ar restr |ar stali|endalc|kemmañ|kenderc'hel|n'eus ket|amdreiñ|krouiñ|troc'hañ|livioù|gwintañ|liester|klask er|diskouez|mont d'ar/i.test(
    s,
  );
}

async function latestAuthors(server: string, lang: string): Promise<Map<string, string>> {
  const uri = `${server}/api/transhist?app=${encodeURIComponent(APP_NAME)}&lang=${encodeURIComponent(lang)}`;
  const raw: unknown = JSON.parse(await fetchTextWithRetry(uri, "transhist"));
  const out = new Map<string, string>();
  if (!Array.isArray(raw)) return out;
  for (const entry of raw) {
    if (!Array.isArray(entry) || entry.length < 2 || typeof entry[0] !== "string") continue;
    const last = entry[entry.length - 1];
    if (Array.isArray(last) && typeof last[1] === "string") {
      out.set(entry[0], last[1]);
    }
  }
  return out;
}

// Drop selected existing translations so findMissing/submitMany will refill them.
async function markRetranslateAsMissing(
  server: string,
  langs: Iterable<string>,
  pt: ParsedTranslations,
): Promise<number> {
  let n = 0;
  for (const lang of langs) {
    const want = new Set<string>();
    try {
      const authors = await latestAuthors(server, lang);
      for (const [en, user] of authors) {
        if (isAiFillAuthor(user)) want.add(en);
      }
      console.log(`retranslate ${lang}: ${want.size} AI-authored current translation(s)`);
    } catch (e) {
      console.log(`retranslate ${lang}: transhist failed (${e}); heuristic only`);
    }
    const m = pt.perLang.get(lang);
    if (m && (lang === "br" || lang === "br-pt")) {
      let nBret = 0;
      for (const [en, tr] of m) {
        if (looksLikeBreton(tr)) {
          want.add(en);
          nBret++;
        }
      }
      if (nBret > 0) {
        console.log(`retranslate ${lang}: ${nBret} Breton-looking string(s)`);
      }
    }
    for (const en of want) {
      pt.fromServer.get(lang)?.delete(en);
      pt.perLang.get(lang)?.delete(en);
      n++;
    }
    console.log(`retranslate ${lang}: ${want.size} string(s) marked for refill`);
  }
  return n;
}

function findMissing(
  pt: ParsedTranslations,
  langFilter: Set<string> | null,
  // if set, also check these langs even when the download has no rows for them yet
  ensureLangs: string[] | null = null,
): Map<string, string[]> {
  // lang -> list of english strings missing a translation
  const { perLang, allStrings } = pt;
  const missing = new Map<string, string[]>();
  const langs = new Set<string>([...perLang.keys()]);
  if (ensureLangs) {
    for (const lang of ensureLangs) langs.add(lang);
  }
  for (const lang of langs) {
    if (langFilter && !langFilter.has(lang)) continue;
    if (lang === "en") continue;
    const translations = perLang.get(lang) ?? new Map<string, string>();
    const list: string[] = [];
    for (const s of allStrings) {
      if (!translations.has(s)) {
        list.push(s);
      }
    }
    if (list.length > 0) {
      missing.set(lang, list);
    }
  }
  return missing;
}

function previewEnglish(s: string): string {
  return s.length > 70 ? s.slice(0, 70) + "…" : s;
}

function setTranslation(
  perLang: Map<string, Map<string, string>>,
  lang: string,
  english: string,
  translation: string,
): void {
  let m = perLang.get(lang);
  if (!m) {
    m = new Map();
    perLang.set(lang, m);
  }
  m.set(english, translation);
}

function rememberTranslation(pt: ParsedTranslations, lang: string, english: string, translation: string): void {
  setTranslation(pt.perLang, lang, english, translation);
  setTranslation(pt.fromServer, lang, english, translation);
}

// Latin words that aren't in the English: names like PDF are the same in both
function hasForeignLatinWord(english: string, translation: string): boolean {
  const source = english.replaceAll("&", "").toLowerCase();
  const words = translation.replaceAll("&", "").match(/\p{Script=Latin}{2,}/gu) ?? [];
  return words.some((word) => !source.includes(word.toLowerCase()));
}

// Check the target script while allowing names like PDF in Sorani and Cyrillic Serbian.
export function wrongTranslationScript(lang: string, english: string, translation: string): boolean {
  if (lang === "my") return /\p{Script=Myanmar}/u.test(translation);
  if (lang === "jv") return /\p{Script=Javanese}/u.test(translation);
  if (lang === "am") return /\p{Script=Ethiopic}/u.test(translation);
  if (lang === "sp-rs") return /\p{Script=Cyrillic}/u.test(translation);
  if (lang === "sr-rs") {
    // a literal \n and "%s" can touch a Cyrillic word
    const text = translation.replaceAll("&", "").replace(/\\[nr]|%[a-z]/g, " ");
    if (/\p{Script=Latin}\p{Script=Cyrillic}|\p{Script=Cyrillic}\p{Script=Latin}/u.test(text)) return true;
    return hasForeignLatinWord(english, text);
  }
  if (lang === "ku") {
    if (/(?:^|\s)[a-z]\p{Script=Arabic}/iu.test(translation.replaceAll("&", ""))) return true;
    return hasForeignLatinWord(english, translation);
  }
  return false;
}

// AI / auto-derived uploads must not replace a translation that already exists.
// /api/edittranslation always appends an edit (latest wins), so the guard is here.
async function submitMany(
  server: string,
  secret: string,
  user: string,
  lang: string,
  pairs: Map<string, string>,
  maxSubmit: number,
  submittedSoFar: { n: number },
  pt: ParsedTranslations,
): Promise<number> {
  let n = 0;
  let nSkip = 0;
  for (const [english, translation] of pairs) {
    if (maxSubmit > 0 && submittedSoFar.n >= maxSubmit) {
      console.log(`--max-submit ${maxSubmit} reached, stopping submissions`);
      break;
    }
    if (existingTranslation(pt.fromServer, lang, english) !== undefined) {
      console.log(`  skip existing ${lang}: ${previewEnglish(english)}`);
      nSkip++;
      continue;
    }
    if (translation.length === 0) {
      console.log(`  skip empty ${lang}: ${previewEnglish(english)}`);
      nSkip++;
      continue;
    }
    if (wrongTranslationScript(lang, english, translation)) {
      console.warn(`Skipping unexpected script for ${lang}: ${previewEnglish(english)}`);
      continue;
    }
    await submitTranslation(server, secret, user, lang, english, translation);
    rememberTranslation(pt, lang, english, translation);
    n++;
    submittedSoFar.n++;
  }
  if (nSkip > 0) {
    console.log(`  skipped ${nSkip} ${lang} string(s) (already translated or empty)`);
  }
  return n;
}

// Prefer small batches: long UI strings + non-Latin output often truncate at max_tokens.
const kAiBatchSize = 12;

// Marker format avoids JSON breakage when translations contain unescaped " or newlines
// (e.g. Chinese 按"取消" …). Models routinely emit invalid JSON for those.
const kTransMarker = (i: number) => `<<<${i}>>>`;

export function buildTranslatePrompt(
  stringsToTranslate: string[],
  langCode: string,
  translations: Map<string, string>,
): string {
  const n = stringsToTranslate.length;
  const targets: Record<string, string> = {
    my: "Malay (Bahasa Melayu, Latin script, not Burmese)",
    mm: "Burmese (Myanmar script)",
    ku: "Central Kurdish (Sorani, Arabic script, not Kurmanji)",
    jv: "Javanese (Basa Jawa, Latin script)",
    am: "Armenian (Hayeren, Armenian script, not Amharic)",
    "sr-rs": "Serbian in Cyrillic script (Српски, ћирилица, never Latin)",
    "sp-rs": "Serbian in Latin script (Srpski, latinica, never Cyrillic)",
  };
  const langName = targets[langCode] ?? langDisplayName(langCode);
  const inputBlocks = stringsToTranslate.map((s, i) => `${kTransMarker(i)}\n${s}`).join("\n");
  return `Translate each UI string from English (source language) into ${langName}.

The project's locale code is "${langCode}". Use the language name above — do not interpret the code as ISO 639-1 when they differ (in particular, "br" is Brazilian Portuguese / pt-BR, not Breton).

There are exactly ${n} strings, numbered 0..${n - 1}.
For each index i, output the marker <<<i>>> on its own line, then the translation on the following line(s).
Do not put the marker inside the translation. Do not renumber. Do not skip indices.
You may use quotes, newlines, and HTML freely inside translations — only the <<<i>>> lines are special.
Keep placeholders like %s, %d, %1 unchanged.
Some strings have markup: in [text](target) translate only the text and keep (target) as is; keep (Kbd/...) and (Key/...) unchanged.
Keep access-key ampersands if present (e.g. "&File" → localized with & before the hotkey letter).
A string that starts with one of > @ # $ % & * = and a space (e.g. "& Thumbnails") is a command palette mode: keep that character and space at the start and translate the rest ("& Miniaturen").
${glossaryPrompt(langCode, stringsToTranslate, translations)}No markdown fences. No explanation before or after.

Input:
${inputBlocks}

Output (example for 2 strings):
<<<0>>>
first translation
<<<1>>>
second translation`;
}

/** Parse <<<i>>>…<<<i+1>>> marker blocks into translations[i]. */
function parseMarkerTranslations(text: string, n: number): string[] | null {
  // strip optional markdown fences
  let s = text.trim();
  const fence = s.match(/```(?:\w*)?\s*([\s\S]*?)```/);
  if (fence) {
    s = fence[1].trim();
  }

  const re = /<<<(\d+)>>>/g;
  const matches: { idx: number; start: number; end: number }[] = [];
  let m: RegExpExecArray | null;
  while ((m = re.exec(s)) !== null) {
    matches.push({ idx: parseInt(m[1], 10), start: m.index, end: m.index + m[0].length });
  }
  if (matches.length === 0) {
    return null;
  }

  const out: (string | null)[] = new Array(n).fill(null);
  for (let i = 0; i < matches.length; i++) {
    const { idx, end } = matches[i];
    if (idx < 0 || idx >= n) continue;
    const nextStart = i + 1 < matches.length ? matches[i + 1].start : s.length;
    let body = s.slice(end, nextStart);
    // drop leading newline after marker
    if (body.startsWith("\r\n")) body = body.slice(2);
    else if (body.startsWith("\n")) body = body.slice(1);
    // trim trailing whitespace/newlines between blocks
    body = body.replace(/\s+$/, "");
    if (body.length > 0) {
      out[idx] = body;
    }
  }

  const filled = out.filter((x) => x !== null).length;
  if (filled === 0) return null;
  return out.map((x) => x ?? "");
}

/** Legacy JSON array/object parse (may fail on unescaped quotes inside values). */
function parseJsonTranslations(
  text: string,
  strings: string[],
  stringsToTranslate: string[],
): Map<string, string> | null {
  let s = text.trim();
  const fence = s.match(/```(?:json)?\s*([\s\S]*?)```/);
  if (fence) {
    s = fence[1].trim();
  } else if (s.startsWith("```")) {
    s = s
      .replace(/^```(?:json)?\s*/i, "")
      .replace(/```\s*$/, "")
      .trim();
  }
  s = s.replace(/\\x([0-9a-fA-F]{2})/g, (_m, hex: string) => `\\u00${hex}`);

  const arrStart = s.indexOf("[");
  const objStart = s.indexOf("{");
  let jsonStr = s;
  if (arrStart >= 0 && (objStart < 0 || arrStart < objStart)) {
    const end = s.lastIndexOf("]");
    if (end > arrStart) jsonStr = s.slice(arrStart, end + 1);
  } else if (objStart >= 0) {
    const end = s.lastIndexOf("}");
    if (end > objStart) jsonStr = s.slice(objStart, end + 1);
  }

  let parsed: unknown;
  try {
    parsed = JSON.parse(jsonStr);
  } catch {
    return null;
  }

  const result = new Map<string, string>();
  if (Array.isArray(parsed)) {
    if (parsed.length !== strings.length) return null;
    for (let i = 0; i < strings.length; i++) {
      const v = parsed[i];
      if (typeof v === "string" && v.length > 0) {
        result.set(strings[i], v);
      }
    }
    return result.size > 0 ? result : null;
  }
  if (parsed && typeof parsed === "object") {
    for (const [key, value] of Object.entries(parsed as Record<string, unknown>)) {
      if (typeof value !== "string") continue;
      let idx = stringsToTranslate.indexOf(key);
      if (idx < 0) idx = strings.indexOf(key);
      if (idx < 0) {
        const keyNorm = key.replaceAll("&", "");
        idx = stringsToTranslate.findIndex((t) => t === keyNorm || t.replaceAll("&", "") === keyNorm);
      }
      if (idx >= 0) result.set(strings[idx], value);
    }
    return result.size > 0 ? result : null;
  }
  return null;
}

function parseAiTranslations(
  text: string,
  strings: string[],
  stringsToTranslate: string[],
  langCode: string,
): Map<string, string> {
  // 1) preferred: marker blocks (safe with " and newlines in values)
  const marked = parseMarkerTranslations(text, strings.length);
  if (marked) {
    const result = new Map<string, string>();
    let nOk = 0;
    for (let i = 0; i < strings.length; i++) {
      if (marked[i] && marked[i].length > 0) {
        result.set(strings[i], marked[i]);
        nOk++;
      }
    }
    if (nOk > 0) {
      if (nOk < strings.length) {
        console.log(`  marker parse: ${nOk}/${strings.length} translations for ${langCode}`);
      }
      return result;
    }
  }

  // 2) fallback: JSON array/object
  const fromJson = parseJsonTranslations(text, strings, stringsToTranslate);
  if (fromJson && fromJson.size > 0) {
    return fromJson;
  }

  console.log(`AI response (unparseable, first 500 chars): ${text.slice(0, 500)}`);
  throw new Error(`Could not parse AI translations for lang ${langCode}`);
}

function translationInput(s: string): string {
  // The leading "& " in "& Thumbnails" is a palette mode, not a mnemonic.
  return s.startsWith("& ") ? s : s.replaceAll("&", "");
}

async function translateWithClaude(
  apiKey: string,
  strings: string[],
  langCode: string,
  translations: Map<string, string>,
): Promise<Map<string, string>> {
  const stringsToTranslate = strings.map(translationInput);
  const prompt = buildTranslatePrompt(stringsToTranslate, langCode, translations);

  const resp = await fetch("https://api.anthropic.com/v1/messages", {
    method: "POST",
    headers: {
      "Content-Type": "application/json",
      "x-api-key": apiKey,
      "anthropic-version": "2023-06-01",
    },
    body: JSON.stringify({
      model: "claude-sonnet-5-5",
      max_tokens: 16384,
      messages: [{ role: "user", content: prompt }],
    }),
  });

  if (!resp.ok) {
    const body = await resp.text();
    throw new Error(`Claude API error: ${resp.status} ${resp.statusText}: ${body}`);
  }

  const data = (await resp.json()) as {
    content: { type: string; text?: string }[];
    stop_reason?: string;
  };
  if (data.stop_reason === "max_tokens") {
    throw new Error(`Claude truncated response (max_tokens) for lang ${langCode}, batch ${strings.length}`);
  }
  const text = data.content?.find((c) => c.type === "text")?.text ?? data.content?.[0]?.text ?? "";
  return parseAiTranslations(text, strings, stringsToTranslate, langCode);
}

async function translateWithGrok(
  apiKey: string,
  strings: string[],
  langCode: string,
  translations: Map<string, string>,
): Promise<Map<string, string>> {
  const stringsToTranslate = strings.map(translationInput);
  const prompt = buildTranslatePrompt(stringsToTranslate, langCode, translations);

  const resp = await fetch("https://api.x.ai/v1/chat/completions", {
    method: "POST",
    headers: {
      "Content-Type": "application/json",
      Authorization: `Bearer ${apiKey}`,
    },
    body: JSON.stringify({
      model: "grok-3-latest",
      messages: [{ role: "user", content: prompt }],
      temperature: 0.2,
      max_tokens: 16384,
    }),
  });

  if (!resp.ok) {
    const body = await resp.text();
    throw new Error(`Grok API error: ${resp.status} ${resp.statusText}: ${body}`);
  }

  const data = (await resp.json()) as {
    choices: { message: { content: string }; finish_reason?: string }[];
  };
  if (data.choices?.[0]?.finish_reason === "length") {
    throw new Error(`Grok truncated response (length) for lang ${langCode}, batch ${strings.length}`);
  }
  const text = data.choices?.[0]?.message?.content ?? "";
  return parseAiTranslations(text, strings, stringsToTranslate, langCode);
}

/** Translate a batch; on truncation/parse failure, split and retry. */
async function translateBatchWithRetry(
  ai: AiProvider,
  apiKey: string,
  strings: string[],
  langCode: string,
  translations: Map<string, string>,
): Promise<Map<string, string>> {
  if (strings.length === 0) return new Map();
  const run =
    ai === "grok"
      ? () => translateWithGrok(apiKey, strings, langCode, translations)
      : () => translateWithClaude(apiKey, strings, langCode, translations);
  try {
    return await run();
  } catch (e) {
    if (strings.length <= 1) throw e;
    const mid = Math.ceil(strings.length / 2);
    console.log(`  retry ${langCode}: split batch of ${strings.length} → ${mid}+${strings.length - mid} (${e})`);
    const left = await translateBatchWithRetry(ai, apiKey, strings.slice(0, mid), langCode, translations);
    const right = await translateBatchWithRetry(ai, apiKey, strings.slice(mid), langCode, translations);
    for (const [k, v] of right) left.set(k, v);
    return left;
  }
}

async function fillMissingWithAiAndSubmit(
  args: CliArgs,
  secret: string,
  pt: ParsedTranslations,
  autoAdded: Map<string, Map<string, string>>,
  ensureLangs: string[] | null,
): Promise<number> {
  const user = args.ai === "grok" ? "ai grok" : "ai claude";
  const submitted = { n: 0 };

  // submit translations reused across '&' variants, in popularity order
  for (const lang of sortLangsByPopularity(autoAdded.keys())) {
    if (args.langs && !args.langs.has(lang)) continue;
    if (args.maxSubmit > 0 && submitted.n >= args.maxSubmit) break;
    const pairs = autoAdded.get(lang)!;
    const n = await submitMany(args.server, secret, "ai auto", lang, pairs, args.maxSubmit, submitted, pt);
    if (n > 0) {
      console.log(`submitted ${n} reused translations for ${lang}`);
    }
  }

  if (args.ai === "none") {
    return submitted.n;
  }

  let apiKey = "";
  if (args.ai === "claude") {
    apiKey = readSecret("CLAUDE_API_KEY", false);
    if (!apiKey) {
      console.log("CLAUDE_API_KEY not set, skipping AI translations");
      return submitted.n;
    }
  } else if (args.ai === "grok") {
    apiKey = readSecret("XAI_API_KEY", false) || readSecret("GROK_API_KEY", false);
    if (!apiKey) {
      console.log("XAI_API_KEY / GROK_API_KEY not set, skipping AI translations");
      return submitted.n;
    }
  }

  // autoAdd already mutated pt; find what is still missing on our in-memory map
  const missing = findMissing(pt, args.langs, ensureLangs);
  let totalMissing = 0;
  for (const list of missing.values()) totalMissing += list.length;
  const langsInOrder = sortLangsByPopularity(missing.keys());
  console.log(`missing translations after auto-fill: ${totalMissing} across ${missing.size} languages`);
  console.log(`AI order (most popular first, pl first): ${langsInOrder.join(", ")}`);

  // fully translate one language before moving to the next
  for (const lang of langsInOrder) {
    if (args.maxSubmit > 0 && submitted.n >= args.maxSubmit) break;
    const currentMissing = (missing.get(lang) ?? []).filter(
      (s) => existingTranslation(pt.fromServer, lang, s) === undefined,
    );
    if (currentMissing.length === 0) continue;

    console.log(`Lang ${lang}: ${currentMissing.length} missing — finishing this language first`);

    for (let i = 0; i < currentMissing.length; i += kAiBatchSize) {
      if (args.maxSubmit > 0 && submitted.n >= args.maxSubmit) {
        console.log(`  --max-submit reached mid-language ${lang}; remaining stay for next run`);
        break;
      }
      const batch = currentMissing.slice(i, i + kAiBatchSize);
      console.log(
        `  translating ${batch.length} strings to ${lang} (${i + 1}-${Math.min(i + batch.length, currentMissing.length)} of ${currentMissing.length}) with ${args.ai}...`,
      );
      try {
        const translated = await translateBatchWithRetry(
          args.ai,
          apiKey,
          batch,
          lang,
          pt.perLang.get(lang) ?? new Map(),
        );
        if (translated.size === 0) {
          console.log(`  no translations returned for batch`);
          continue;
        }
        // only submit strings from this missing batch that the server does not already have
        const toSubmit = new Map<string, string>();
        for (const en of batch) {
          if (existingTranslation(pt.fromServer, lang, en) !== undefined) {
            continue;
          }
          const tr = translated.get(en);
          if (tr) toSubmit.set(en, tr);
        }
        const n = await submitMany(args.server, secret, user, lang, toSubmit, args.maxSubmit, submitted, pt);
        console.log(`  submitted ${n} translations for ${lang}`);
      } catch (e) {
        console.error(`  error translating to ${lang}: ${e}`);
      }
    }
  }

  console.log(`total submissions this run: ${submitted.n}`);
  return submitted.n;
}

// Write languages complete enough for the binary to .work/translations.txt
function writeTranslationsForBinary(pt: ParsedTranslations, downloadSha1: string): void {
  const { perLang, allStrings } = pt;
  const nStrings = allStrings.length;
  const langsToSkip = new Set<string>();
  const goodLangs: string[] = [];
  const fullyTranslated: string[] = [];
  const notTranslated: string[] = [];

  // skip languages that are mostly untranslated. Threshold scales with string count
  // (historically 180 when there were ~500 strings ≈ 35%).
  const skipIfMissingMoreThan = Math.max(180, Math.floor(nStrings * 0.35));
  for (const [lang, m] of perLang) {
    const nMissing = nStrings - m.size;
    let skipStr = "";
    if (nMissing > skipIfMissingMoreThan) {
      skipStr = "  SKIP";
      langsToSkip.add(lang);
      notTranslated.push(lang);
    } else if (nMissing === 0) {
      fullyTranslated.push(lang);
    } else {
      goodLangs.push(lang);
    }
    if (nMissing > 0) {
      console.log(`Lang ${lang}, missing: ${nMissing}${skipStr}`);
    }
  }
  console.log(`skip languages with more than ${skipIfMissingMoreThan} missing of ${nStrings}`);

  allStrings.sort();
  // header: AppTranslator + sha1 of the full download (for cache comparison);
  // ParseTranslationsTxt() skips the first 2 lines
  const out: string[] = [`AppTranslator: ${APP_NAME}`, downloadSha1];

  const sortedLangs = [...perLang.keys()].filter((lang) => !langsToSkip.has(lang)).sort();

  for (const s of allStrings) {
    out.push(":" + s);
    for (const lang of sortedLangs) {
      const m = perLang.get(lang)!;
      const trans = m.get(s);
      if (!trans) continue;
      if (trans.includes("\n")) throw new Error(`translation contains newline`);
      out.push(lang + ":" + trans);
    }
  }

  mkdirSync(workDir, { recursive: true });
  const content = out.join("\n") + "\n";
  writeFileSync(translationsTxtPath, content, "utf-8");
  console.log(`Wrote ${translationsTxtPath} of size ${content.length}`);
  console.log(`not translated langs: ${notTranslated}`);
  console.log(`good langs: ${goodLangs}`);
  console.log(`fully translated langs: ${fullyTranslated}`);
}

// The current translations of strs from the edits log, as the body of a
// /api/dltransfor download. That request also marks which strings are in use,
// which a build of another commit mustn't change, and the log only reads.
function translationsFromHistory(hist: ServerHistory, strs: string[]): string {
  const langs = [...hist.keys()].sort();
  const out: string[] = [];
  for (const s of strs) {
    out.push(":" + s);
    for (const lang of langs) {
      const t = hist.get(lang)!.get(s);
      if (t) {
        out.push(lang + ":" + t.replace(/\r/g, "\\r").replace(/\n/g, "\\n"));
      }
    }
  }
  return out.join("\n");
}

// For release builds: the translations in the binary come from the server, but
// nothing there changes and no AI runs. An empty result is an error, since it
// would ship an English-only build (#6717).
async function downloadOnly(server: string): Promise<void> {
  const secret = tryGetTransSecret();
  if (!secret) {
    throw new Error("--download-only: TRANS_UPLOAD_SECRET is not set");
  }
  const strs = extractStringsToTranslate();
  strs.sort();
  const hist = await downloadHistory(server, secret);
  const body = fixTranslations(translationsFromHistory(hist, strs)).fixed;
  const sha1 = createHash("sha1").update(body, "utf8").digest("hex");
  const pt = parseTranslations(`AppTranslator: ${APP_NAME}\n${sha1}\n${body}\n`);
  autoAddStrippedMatches(pt, buildStrippedIndex(hist, pt));
  if (pt.perLang.size === 0) {
    throw new Error("--download-only: the server has no translations");
  }
  writeTranslationsForBinary(pt, sha1);
}

async function main() {
  const args = parseArgs(process.argv.slice(2));
  if (args.downloadOnly) {
    await downloadOnly(args.server);
    return;
  }
  console.log(`apptranslator server: ${args.server}`);
  console.log(`ai: ${args.ai}`);

  mkdirSync(workDir, { recursive: true });

  const secret = tryGetTransSecret();
  if (!secret) {
    console.log("TRANS_UPLOAD_SECRET not set; skipping download/AI");
    writeEmptyTranslations();
    return;
  }

  const strs = extractStringsToTranslate();
  strs.sort();

  const localSha1 = readLocalSha1();
  if (localSha1) {
    console.log(`local cache sha1: ${localSha1} (${translationsTxtPath})`);
  } else {
    console.log(`no local cache at ${translationsTxtPath}`);
  }

  // 1) download
  let dl = await downloadTranslations(args.server, strs, secret);
  if (localSha1 && dl.sha1 === localSha1) {
    console.log("sha1 matches local cache (translations body unchanged for these strings)");
  }

  // fix trailing junk on translation lines (local view + detect for API fix)
  let { fixed: fixedBody, badTranslations } = fixTranslations(dl.body);
  // rebuild full text with same header + (possibly fixed) body
  let fullText = `AppTranslator: ${APP_NAME}\n${dl.sha1}\n${fixedBody}\n`;

  // 2) push cleaned suspicious translations back to apptranslator (always, even --no-ai)
  let nFixed = await submitFixedSuspicious(args.server, secret, badTranslations);

  // parse + reuse translations of the same text modulo '&' (a renamed
  // access key is a new string to the server, but the history has the old one)
  let pt = parseTranslations(fullText);
  let hist: ServerHistory | null = null;
  try {
    hist = await downloadHistory(args.server, secret);
  } catch (e) {
    console.log(`history download failed (${e}); reusing only from the current download`);
  }
  const index = buildStrippedIndex(hist, pt);
  const autoAdded = autoAddStrippedMatches(pt, index);

  if (args.retranslate && args.langs) {
    await markRetranslateAsMissing(args.server, args.langs, pt);
  }

  // langs we care about filling: those already present on the server, plus
  // any --lang filter. When the store is empty (local), require --lang.
  const supportedLangs = [...kLangNameByCode.keys()];
  const ensureLangs =
    args.langs && args.langs.size > 0 ? [...args.langs] : pt.perLang.size > 0 ? [...pt.perLang.keys()] : null;

  // missing after in-memory reuse (reused ones still need server submit)
  const missingAfterAuto = findMissing(pt, args.langs, ensureLangs);
  let nMissing = 0;
  for (const list of missingAfterAuto.values()) nMissing += list.length;
  let nAuto = 0;
  for (const m of autoAdded.values()) nAuto += m.size;

  console.log(
    `missing after reuse: ${nMissing} across ${missingAfterAuto.size} langs (auto-derived to submit: ${nAuto}); supported=${supportedLangs.length}`,
  );

  let nAiSubmitted = 0;
  if (args.ai === "none") {
    if (nMissing > 0 || nAuto > 0) {
      console.log(
        `skipping AI fill (--no-ai / --ai=none); re-run with --ai=claude|grok to fill ${nMissing + nAuto} missing`,
      );
    }
  } else if (nMissing > 0 || nAuto > 0) {
    // 3) submit reused, then AI translate + submit
    nAiSubmitted = await fillMissingWithAiAndSubmit(args, secret, pt, autoAdded, ensureLangs);
  }

  // 4) re-download so cache is pure server truth whenever we wrote anything
  if (nFixed > 0 || nAiSubmitted > 0) {
    console.log("re-downloading after submissions...");
    dl = await downloadTranslations(args.server, strs, secret);
    const fixed2 = fixTranslations(dl.body);
    if (fixed2.badTranslations.length > 0) {
      console.log(`warning: ${fixed2.badTranslations.length} suspicious translation(s) still present after fix submit`);
      printBadTranslations(args.server, fixed2.badTranslations);
    }
    fullText = `AppTranslator: ${APP_NAME}\n${dl.sha1}\n${fixed2.fixed}\n`;
    pt = parseTranslations(fullText);
    // local-only reuse for what --max-submit left out (the rest is on the server now)
    autoAddStrippedMatches(pt, buildStrippedIndex(hist, pt));
  }

  // 5) write filtered translations for the binary; the exe's prebuild packs
  //    them into IDR_EMBEDDED_PAK on the next build
  //    (sha1 line is the full download sha1 for cache comparison on next run)
  writeTranslationsForBinary(pt, dl.sha1);
}

if (import.meta.main) await main();
