// #6731: the AI chat page laid out Arabic replies left to right, so their
// bullets were on the left and English terms and punctuation landed on the
// wrong side. The page now gives each paragraph, list and message a direction
// from textDir(): rtl when right-to-left words outnumber the others (not the
// first strong letter: Arabic bullets often start with an English term).
// This checks textDir(), taken from the page's source in AIChatCommon.cpp.
//
// Run:  bun tests/aichat-text-dir.ts   (or via tests/run-almost-all.ts)

import { readFileSync } from "node:fs";
import { join } from "node:path";
import { ROOT, runStandalone } from "./util";

const CASES: [string, "rtl" | "ltr"][] = [
  ["ما هو virusalization", "rtl"],
  ["Resource Sharing (مشاركة الموارد): تشغيل أكثر من جهاز افتراضي على جهاز حقيقي واحد", "rtl"],
  ["Virtualization هي إنشاء نسخ افتراضية (Virtual versions) من موارد تكنولوجيا المعلومات", "rtl"],
  // a long path doesn't outweigh the Arabic words around it
  [
    "بحسب المحاضرة Lec 7.pdf (file:///C:/Users/Alaa%20Zaitoon/Desktop/Cloud%20Computing/Lectures/Lec%207.pdf) صفحة 2",
    "rtl",
  ],
  ["שלום עולם, hello", "rtl"],
  // as many words each way: the first decides
  ["שלום עולם, hello world", "rtl"],
  ["hello world, שלום עולם", "ltr"],
  ["Page 1 opens The Northern Reaches.", "ltr"],
  ["The Arabic word مرحبا means hello", "ltr"],
  ["Ein Grüß aus Köln", "ltr"],
  ["Привет, мир", "ltr"],
  ["12345 (!)", "ltr"],
  ["", "ltr"],
];

function loadTextDir(): (text: string) => string {
  const src = readFileSync(join(ROOT, "src", "shared", "AIChatCommon.cpp"), "utf8");
  const m = /^var rtlScript = [\s\S]*?^function textDir\(text\) \{[\s\S]*?^\}/m.exec(src);
  if (!m) {
    throw new Error("aichat-text-dir: no textDir() in src/shared/AIChatCommon.cpp");
  }
  return new Function(`${m[0]}\nreturn textDir;`)() as (text: string) => string;
}

export async function testit(): Promise<void> {
  const textDir = loadTextDir();
  const bad: string[] = [];
  for (const [text, want] of CASES) {
    const got = textDir(text);
    if (got !== want) {
      bad.push(`  '${text}': got ${got}, want ${want}`);
    }
  }
  if (bad.length > 0) {
    throw new Error(`aichat-text-dir: wrong direction for:\n${bad.join("\n")}`);
  }
  console.log("aichat-text-dir: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
