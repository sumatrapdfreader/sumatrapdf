import { join } from "path";

// List of languages we support, their AppTranslator codes and id as understood
// by Windows SDK (LANG_* and SUBLANG_*_*).
// See https://msdn.microsoft.com/en-us/library/dd318693.aspx for the full list.
// [code, name, msLangID, optional "RTL"]
export const gLangs: string[][] = [
  ["af", "Afrikaans (Afrikaans)", "_LANGID(LANG_AFRIKAANS)"],
  ["am", "Armenian (Հայերեն)", "_LANGID(LANG_ARMENIAN)"],
  ["ar", "Arabic (الْعَرَبيّة)", "_LANGID(LANG_ARABIC)", "RTL"],
  ["az", "Azerbaijani (Azərbaycanca)", "_LANGID(LANG_AZERI)"],
  ["bg", "Bulgarian (Български)", "_LANGID(LANG_BULGARIAN)"],
  ["bn", "Bengali (বাংলা)", "_LANGID(LANG_BENGALI)"],
  ["co", "Corsican (Corsu)", "_LANGID(LANG_CORSICAN)"],
  ["br", "Portuguese - Brazil (Português - Brasil)", "MAKELANGID(LANG_PORTUGUESE, SUBLANG_PORTUGUESE_BRAZILIAN)"],
  ["bs", "Bosnian (Bosanski)", "MAKELANGID(LANG_BOSNIAN, SUBLANG_BOSNIAN_BOSNIA_HERZEGOVINA_LATIN)"],
  ["by", "Belarusian (Беларуская)", "_LANGID(LANG_BELARUSIAN)"],
  ["ca", "Catalan (Català)", "_LANGID(LANG_CATALAN)"],
  ["ca-xv", "Catalan-Valencian (Català-Valencià)", "(LANGID)-1"],
  ["cn", "Chinese Simplified (简体中文)", "MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED)"],
  ["cy", "Welsh (Cymraeg)", "_LANGID(LANG_WELSH)"],
  ["cz", "Czech (Čeština)", "_LANGID(LANG_CZECH)"],
  ["de", "German (Deutsch)", "_LANGID(LANG_GERMAN)"],
  ["dk", "Danish (Dansk)", "_LANGID(LANG_DANISH)"],
  ["el", "Greek (Ελληνικά)", "_LANGID(LANG_GREEK)"],
  ["en", "English", "_LANGID(LANG_ENGLISH)"],
  ["es", "Spanish (Español)", "_LANGID(LANG_SPANISH)"],
  ["et", "Estonian (Eesti)", "_LANGID(LANG_ESTONIAN)"],
  ["eu", "Basque (Euskara)", "_LANGID(LANG_BASQUE)"],
  ["fa", "Persian (فارسی)", "_LANGID(LANG_FARSI)", "RTL"],
  ["fi", "Finnish (Suomi)", "_LANGID(LANG_FINNISH)"],
  ["fr", "French (Français)", "_LANGID(LANG_FRENCH)"],
  ["fo", "Faroese (Føroyskt)", "_LANGID(LANG_FAEROESE)"],
  ["fy-nl", "Frisian (Frysk)", "_LANGID(LANG_FRISIAN)"],
  ["ga", "Irish (Gaeilge)", "_LANGID(LANG_IRISH)"],
  ["gl", "Galician (Galego)", "_LANGID(LANG_GALICIAN)"],
  ["he", "Hebrew (עברית)", "_LANGID(LANG_HEBREW)", "RTL"],
  ["hi", "Hindi (हिंदी)", "_LANGID(LANG_HINDI)"],
  ["hr", "Croatian (Hrvatski)", "_LANGID(LANG_CROATIAN)"],
  ["hu", "Hungarian (Magyar)", "_LANGID(LANG_HUNGARIAN)"],
  ["id", "Indonesian (Bahasa Indonesia)", "_LANGID(LANG_INDONESIAN)"],
  ["it", "Italian (Italiano)", "_LANGID(LANG_ITALIAN)"],
  ["ja", "Japanese (日本語)", "_LANGID(LANG_JAPANESE)"],
  ["jv", "Javanese (Basa Jawa)", "(LANGID)-1"],
  ["ka", "Georgian (ქართული)", "_LANGID(LANG_GEORGIAN)"],
  ["kr", "Korean (한국어)", "_LANGID(LANG_KOREAN)"],
  [
    "ku",
    "Kurdish - Sorani (کوردیی سۆرانی)",
    "MAKELANGID(LANG_CENTRAL_KURDISH, SUBLANG_CENTRAL_KURDISH_CENTRAL_KURDISH_IRAQ)",
    "RTL",
  ],
  ["kw", "Cornish (Kernewek)", "(LANGID)-1"],
  ["lt", "Lithuanian (Lietuvių)", "_LANGID(LANG_LITHUANIAN)"],
  ["lv", "Latvian (latviešu valoda)", "_LANGID(LANG_LATVIAN)"],
  ["mk", "Macedonian (македонски)", "_LANGID(LANG_MACEDONIAN)"],
  ["ml", "Malayalam (മലയാളം)", "_LANGID(LANG_MALAYALAM)"],
  ["mm", "Burmese (ဗမာ စာ)", "(LANGID)-1"],
  ["my", "Malay (Bahasa Melayu)", "_LANGID(LANG_MALAY)"],
  ["ne", "Nepali (नेपाली)", "_LANGID(LANG_NEPALI)"],
  ["nl", "Dutch (Nederlands)", "_LANGID(LANG_DUTCH)"],
  ["nn", "Norwegian Nynorsk (Norsk nynorsk)", "MAKELANGID(LANG_NORWEGIAN, SUBLANG_NORWEGIAN_NYNORSK)"],
  ["no", "Norwegian Bokmål (Norsk bokmål)", "MAKELANGID(LANG_NORWEGIAN, SUBLANG_NORWEGIAN_BOKMAL)"],
  ["pa", "Punjabi (ਪੰਜਾਬੀ)", "_LANGID(LANG_PUNJABI)"],
  ["pl", "Polish (Polski)", "_LANGID(LANG_POLISH)"],
  ["pt", "Portuguese - Portugal (Português - Portugal)", "_LANGID(LANG_PORTUGUESE)"],
  ["ro", "Romanian (Română)", "_LANGID(LANG_ROMANIAN)"],
  ["ru", "Russian (Русский)", "_LANGID(LANG_RUSSIAN)"],
  ["sat", "Santali (ᱥᱟᱱᱛᱟᱲᱤ)", "(LANGID)-1"],
  ["si", "Sinhala (සිංහල)", "_LANGID(LANG_SINHALESE)"],
  ["sk", "Slovak (Slovenčina)", "_LANGID(LANG_SLOVAK)"],
  ["sl", "Slovenian (Slovenščina)", "_LANGID(LANG_SLOVENIAN)"],
  ["sn", "Shona (Shona)", "(LANGID)-1"],
  ["sp-rs", "Serbian - Latin (Srpski - Latinica)", "MAKELANGID(LANG_SERBIAN, SUBLANG_SERBIAN_LATIN)"],
  ["sq", "Albanian (Shqip)", "_LANGID(LANG_ALBANIAN)"],
  ["sr-rs", "Serbian - Cyrillic (Српски - Ћирилица)", "MAKELANGID(LANG_SERBIAN, SUBLANG_SERBIAN_CYRILLIC)"],
  ["sv", "Swedish (Svenska)", "_LANGID(LANG_SWEDISH)"],
  ["ta", "Tamil (தமிழ்)", "_LANGID(LANG_TAMIL)"],
  ["th", "Thai (ภาษาไทย)", "_LANGID(LANG_THAI)"],
  ["tl", "Tagalog (Tagalog)", "_LANGID(LANG_FILIPINO)"],
  ["tr", "Turkish (Türkçe)", "_LANGID(LANG_TURKISH)"],
  ["tw", "Chinese Traditional (繁體中文)", "MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL)"],
  ["uk", "Ukrainian (Українська)", "_LANGID(LANG_UKRAINIAN)"],
  ["uz", "Uzbek (O'zbek)", "_LANGID(LANG_UZBEK)"],
  ["vn", "Vietnamese (Tiếng Việt)", "_LANGID(LANG_VIETNAMESE)"],
];

interface Lang {
  desc: string[];
  code: string;
  name: string;
  msLangID: string;
  isRtl: boolean;
}

// escape as octal number for C, as \nnn
function cOct(c: number): string {
  console.assert(c >= 0x80);
  let s = c.toString(8); // base 8 for octal
  while (s.length < 3) {
    s = "0" + s;
  }
  return `\\${s}`;
}

function cEscape(txt: string): string {
  // escape all quotes
  txt = txt.replaceAll(`"`, `\\"`);
  // and all non-7-bit characters of the UTF-8 encoded string
  const encoder = new TextEncoder();
  const bytes = encoder.encode(txt);
  let res = "";
  for (const c of bytes) {
    if (c < 0x80) {
      res += String.fromCharCode(c);
    } else {
      res += cOct(c);
    }
  }
  return `"${res}"`;
}

function newLang(desc: string[]): Lang {
  console.assert(desc.length <= 4);
  const lang: Lang = {
    desc,
    code: desc[0],
    name: desc[1],
    msLangID: desc[2],
    isRtl: false,
  };
  if (desc.length > 3) {
    console.assert(desc[3] === "RTL");
    lang.isRtl = true;
  }
  return lang;
}

const compactCTmpl = `// Generated by bun cmd/regenerate-translation-languages.ts.

#include "base/Base.h"
#include "Translations.h"

namespace trans {

struct LangInfo {
    Str code;
    Str name;
    bool isRtl;
    u16 winId;
};

#if OS_WIN
#ifndef LANG_CENTRAL_KURDISH
#define LANG_CENTRAL_KURDISH 0x92
#endif

#ifndef SUBLANG_CENTRAL_KURDISH_CENTRAL_KURDISH_IRAQ
#define SUBLANG_CENTRAL_KURDISH_CENTRAL_KURDISH_IRAQ 0x01
#endif

#define _LANGID(lang) MAKELANGID(lang, SUBLANG_NEUTRAL)
#define WIN_LANG_ID(id) id
#else
#define WIN_LANG_ID(id) 0
#endif

// clang-format off
static const LangInfo langs[] = {
{{langs}}
};
// clang-format on
#undef WIN_LANG_ID
#if OS_WIN
#undef _LANGID
#endif

int GetLangsCount() {
    return dimofi(langs);
}

int FindLangIdx(Str code) {
    for (int i = 0; i < GetLangsCount(); i++) {
        if (len(langs[i].code) == len(code) && MemEq(langs[i].code.s, code.s, len(code))) {
            return i;
        }
    }
    return -1;
}

static const LangInfo* GetLang(int idx) {
    ReportIf(idx < 0);
    idx = std::max(idx, 0);
    return idx < GetLangsCount() ? &langs[idx] : nullptr;
}

Str GetLangCodeByIdx(int idx) {
    const LangInfo* lang = GetLang(idx);
    return lang ? lang->code : Str{};
}

Str GetLangNameByIdx(int idx) {
    const LangInfo* lang = GetLang(idx);
    return lang ? lang->name : Str{};
}

bool IsLangRtl(int idx) {
    return idx >= 0 && idx < GetLangsCount() && langs[idx].isRtl;
}

#if OS_WIN
LANGID GetLangIdByIdx(int idx) {
    return langs[idx].winId;
}
#endif

} // namespace trans
`;

function genTranslationInfoCpp() {
  // sort: "en" first, then alphabetically by name
  gLangs.sort((x, y) => {
    if (x[0] === "en") return -1;
    if (y[0] === "en") return 1;
    return x[1] < y[1] ? -1 : x[1] > y[1] ? 1 : 0;
  });

  const langs = gLangs.map((desc) => newLang(desc));
  console.assert(langs[0].code === "en");

  const rows = langs.map(
    (lang) =>
      `    {StrL(${cEscape(lang.code)}), StrL(${cEscape(lang.name)}), ${lang.isRtl}, WIN_LANG_ID(${lang.msLangID})},`,
  );
  const fileContent = compactCTmpl.replace("{{langs}}", rows.join("\n"));

  const path = join("src", "shared", "TranslationLangs.cpp");
  console.log(`fileContent: path: ${path}, file size: ${fileContent.length}`);
  Bun.write(path, fileContent);
}

if (import.meta.main) {
  genTranslationInfoCpp();
}
