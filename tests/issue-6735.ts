// AppTranslator uses project language codes: "my" is Malay, "am" is Armenian
// (not Amharic), "sr-rs" is Serbian in Cyrillic script and "sp-rs" in Latin.
import { strict as assert } from "node:assert";
import { wrongTranslationScript } from "../cmd/trans-dl.ts";
import { runStandalone } from "./util.ts";

export async function testit(): Promise<void> {
  for (const [lang, original, translation, wrong] of [
    ["my", "Read Aloud", "အသံထွက်ဖတ်ရန်", true],
    ["mm", "Read Aloud", "အသံထွက်ဖတ်ရန်", false],
    ["my", "Read Aloud", "Baca dengan kuat", false],
    ["jv", "Chapter:", "ꦧꦧ꧀:", true],
    ["jv", "Chapter:", "Bab:", false],
    ["am", "&Crop", "መቁረጥ", true],
    ["am", "&Crop", "Կտրել (&C)", false],
    ["sp-rs", "&Back", "Назад", true],
    ["sp-rs", "&Back", "&Nazad", false],
    ["sr-rs", "&Back", "Назад", false],
    ["sr-rs", "Encrypt PDF", "Šifruj PDF", true],
    ["sr-rs", "Encrypt PDF", "Шифруј PDF", false],
    ["sr-rs", "Search Favorites", "Претражи омiљене", true],
    ["sr-rs", "Claude C&ode...", "Claude Code...", false],
    ["sr-rs", "%s files\\nOpen?", "%sдатотека\\nОтвори?", false],
    ["ku", "Read Aloud", "Bi Deng Bixwîne", true],
    ["ku", "Rotate Page Left in PDF", "zivirandina پەڕە بۆ چەپ لە PDF", true],
    ["ku", "Sort by Name", "rیزکردن بەپێی ناو", true],
    ["ku", "Rotate Page Left in PDF", "سووڕاندنەوەی لاپەڕە بۆ چەپ لە PDF", false],
    ["ku", "OpenAI Code&x...", "OpenAI Codex...", false],
  ] as const) {
    assert.equal(wrongTranslationScript(lang, original, translation), wrong, `${lang}: ${translation}`);
  }
}

if (import.meta.main) await runStandalone(testit);
