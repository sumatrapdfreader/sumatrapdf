// bun cmd/trans-dl.ts --download-only
// bun cmd/check-translation-consistency.ts [--lang cn] [--json]
// Compare labels for the same command, and check glossary terms in longer strings.
// Differences are review candidates, never votes for an automatic replacement.
//
// bun cmd/check-translation-consistency.ts --fixes reviewed.json [--submit]
// reviewed.json is an array of {lang, english, from, to}. Use "" for a missing
// server value. Without --submit the preview is read-only.
import { readFileSync } from "node:fs";
import { parseArgs } from "node:util";
import { commands, commandAltDescs } from "./gen-commands";
import { DEFAULT_SERVER, readSecret, submitTranslation } from "./helper/apptranslator.ts";
import { plainLabel, termIssue } from "./helper/translation-glossary.ts";
import { downloadHistory, extractStringsToTranslate, parseTranslations, wrongTranslationScript } from "./trans-dl.ts";

type Catalog = Map<string, Map<string, string>>;
type Group = { command: string; labels: string[] };
type Finding = { lang: string; command?: string; expected?: string; translations: Record<string, string> };

function normalized(s: string): string {
  return plainLabel(s).toLowerCase();
}

export function commandGroups(): Group[] {
  const groups = new Map<string, Set<string>>();
  function add(cmd: string, label: string) {
    const key = cmd + "/" + normalized(label);
    if (!groups.has(key)) groups.set(key, new Set());
    groups.get(key)!.add(label);
  }
  for (const file of ["src/shared/MenuDefs.cpp", "src/Menu.cpp", "src/ng/Menu.cpp"]) {
    const source = readFileSync(file, "utf8");
    for (const [, label, cmd] of source.matchAll(
      /TrN\("([^"]+)"\),\s*(Cmd\w+|menuDefEditAnnot\b|menuDefContextAnnotations\b)/g,
    )) {
      // Edit and the context menu have different submenus for the same concept.
      add(cmd === "menuDefContextAnnotations" ? "menuDefEditAnnot" : cmd!, label!);
    }
  }
  const toolbar = readFileSync("src/shared/ToolbarCommon.cpp", "utf8");
  for (const [, cmd, label] of toolbar.matchAll(/\b(Cmd\w+),\s*TrN\("([^"]+)"\)/g)) add(cmd!, label!);
  for (let i = 0; i < commands.length; i += 2) add(commands[i]!, commands[i + 1]!);
  for (const [cmd, label] of commandAltDescs) add(cmd, label);
  return [...groups]
    .filter(([, labels]) => labels.size > 1)
    .map(([key, labels]) => ({ command: key.split("/")[0]!, labels: [...labels] }));
}

export function audit(catalog: Catalog, groups: Group[]): Finding[] {
  const issues: Finding[] = [];
  for (const [lang, entries] of catalog) {
    for (const { command, labels } of groups) {
      const pairs = labels.filter((s) => entries.get(s)).map((s) => [s, entries.get(s)!] as const);
      if (new Set(pairs.map(([, t]) => normalized(t))).size > 1) {
        issues.push({ lang, command, translations: Object.fromEntries(pairs) });
      }
    }
    for (const [english, translation] of entries) {
      const expected = termIssue(lang, english, translation);
      if (expected) issues.push({ lang, expected, translations: { [english]: translation } });
    }
  }
  return issues;
}

type Fix = { lang: string; english: string; from: string; to: string };

function tokens(s: string): string {
  // Formatting arguments, palette prefixes and destinations of links in tips.
  return (s.match(/%[0-9.]*[a-zA-Z%]|%\d+|\$\{[^}]+\}|\]\([^)]+\)|^[>@#$%&*] |\*\*|\\[nr]/g) ?? []).join("\n");
}

function mnemonics(s: string): string {
  return [...s.matchAll(/&&|&(.?)/gu)].map((m) => m[0].toLowerCase()).join();
}

export function validateFixes(fixes: Fix[], current: Catalog, keys: Set<string>): Fix[] {
  const pending: Fix[] = [];
  const seen = new Set<string>();
  for (const f of fixes) {
    const { lang, english, from, to } = f;
    const id = lang + " " + english;
    if (!current.has(lang) || !keys.has(english) || seen.has(id)) throw new Error("Unknown or duplicate entry " + id);
    seen.add(id);
    const actual = current.get(lang)!.get(english) ?? "";
    if (actual === to) continue;
    if (actual !== from) throw new Error("Translation changed since review for " + id);
    if (
      !to.trim() ||
      /[\r\n]/.test(to) ||
      wrongTranslationScript(lang, english, to) ||
      tokens(english) !== tokens(to)
    ) {
      throw new Error("Invalid translation or changed placeholders for " + id);
    }
    if (from && mnemonics(from) !== mnemonics(to)) throw new Error("Changed mnemonic for " + id);
    pending.push(f);
  }
  return pending;
}

async function main() {
  const { values } = parseArgs({
    options: {
      lang: { type: "string" },
      json: { type: "boolean" },
      fixes: { type: "string" },
      submit: { type: "boolean" },
    },
  });
  if (values.fixes) {
    if (values.lang || values.json) throw new Error("--lang and --json apply only to the audit");
    const fixes: Fix[] = JSON.parse(readFileSync(values.fixes, "utf8"));
    const secret = readSecret("TRANS_UPLOAD_SECRET", true);
    const current = await downloadHistory(DEFAULT_SERVER, secret);
    const pending = validateFixes(fixes, current, new Set(extractStringsToTranslate()));
    for (const { lang, english, from, to } of pending) {
      console.log(lang, english, JSON.stringify(from), "->", JSON.stringify(to));
      if (values.submit) await submitTranslation(DEFAULT_SERVER, secret, "ai fix", lang, english, to);
    }
    console.log(pending.length, values.submit ? "submitted" : "reviewed changes (dry run)");
    return;
  }
  if (values.submit) throw new Error("--submit requires --fixes reviewed.json");
  const { perLang } = parseTranslations(readFileSync(".work/translations.txt", "utf8"));
  if (!perLang.size) throw new Error("Empty catalog. Run bun cmd/trans-dl.ts --download-only");
  if (values.lang) {
    if (!perLang.has(values.lang)) throw new Error("Unknown language " + values.lang);
    for (const lang of perLang.keys()) if (lang !== values.lang) perLang.delete(lang);
  }
  const groups = commandGroups();
  const issues = audit(perLang, groups);
  const summary = {
    languages: perLang.size,
    groups: groups.length,
    differences: issues.filter((i) => i.command).length,
    terms: issues.filter((i) => i.expected).length,
  };
  if (values.json) console.log(JSON.stringify({ summary, issues }, null, 2));
  else {
    for (const i of issues) console.log(i.lang, i.command ?? "expected " + i.expected, JSON.stringify(i.translations));
    console.log(summary);
  }
}

if (import.meta.main) await main();
