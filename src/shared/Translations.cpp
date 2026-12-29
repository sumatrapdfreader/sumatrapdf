/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/Dict.h"
#include "base/LzmaSimpleArchive.h"
#include "EmbeddedResources.h"

#include "SumatraConfig.h"

#include "Translations.h"

namespace trans {

extern int FindLangIdx(Str code);
#if OS_WIN
extern LANGID GetLangIdByIdx(int idx);
#endif
extern bool IsLangRtl(int langIdx);

// Tr() returns borrowed strings that can outlive a language switch. Build a
// catalog once per requested language and keep it immutable until shutdown.
// Readers take one snapshot, including the language used for RTL and lookup.
struct Catalog {
    int langIdx;
    dict::StrToInt index;
    StrVec values;

    Catalog(int idx, int count) : langIdx(idx), index(count * 2) {}
};

static Mutex gCatalogMutex;
static Vec<Catalog*> gCatalogs;
static AtomicPtr gCurrentCatalog = nullptr;

static const Catalog* CurrentCatalog() {
    return (const Catalog*)AtomicPtrGet(&gCurrentCatalog);
}

static TempStr UnescapeTemp(Str sOrig) {
    TempStr s = str::DupTemp(sOrig);
    char* unescaped = s.s;
    char* dst = s.s;
    char* src = s.s;
    char c, c2;
    while (*src) {
        c = *src++;
        if (c != '\\') {
            *dst++ = c;
            continue;
        }
        c2 = *src;
        if (!c2) {
            *dst++ = c;
            break;
        }
        src++;
        switch (c2) {
            case '\\':
            case '"':
            case '\'':
                *dst++ = c2;
                break;
            case 't':
                *dst++ = '\t';
                break;
            case 'n':
                *dst++ = '\n';
                break;
            case 'r':
                *dst++ = '\r';
                break;
            case 'x': {
                // "\xC2\xB7" is the UTF-8 of U+00B7, as in the Tr() literal
                int hi = str::HexDigitVal(src[0]);
                int lo = hi < 0 ? -1 : str::HexDigitVal(src[1]);
                if (lo < 0) {
                    *dst++ = c;
                    *dst++ = c2;
                    break;
                }
                *dst++ = (char)(hi * 16 + lo);
                src += 2;
                break;
            }
            default:
                *dst++ = c;
                *dst++ = c2;
                break;
        }
    }
    *dst = 0;
    s.len = (int)(dst - s.s);
    return s;
}

static Catalog* ParseTranslationsTxt(Str d, int langIdx) {
    TempStr langCodePref = str::JoinTemp(GetLangCodeByIdx(langIdx), StrL(":"));

    StrVec lines;
    Split(&lines, d, StrL("\n"), true);
    int nStrings = 0;
    for (Str l : lines) {
        if (l && l.s[0] == ':') {
            nStrings++;
        }
    }
    int nLines = len(lines);
    logf("ParseTranslationsTxt: %d lines, nStrings: %d\n", nLines, nStrings);

    auto* catalog = new Catalog(langIdx, nStrings);
    int nUntranslated = 0;

    Str orig;
    Str trans;
    int i = 2; // skip first 2 header lines
    while (i < nLines) {
        Str origLine = lines[i];
        ReportDebugIf(len(origLine) == 0 || origLine.s[0] != ':');
        orig = Str(origLine.s + 1, origLine.len - 1);
        i++;
        trans = {};
        while (i < nLines && lines[i] && lines[i].s[0] != ':') {
            if (len(trans) == 0) {
                Str line = lines[i];
                if (str::TrimPrefix(line, langCodePref)) {
                    trans = line;
                }
            }
            i++;
        }
        // Keep the first of duplicate keys, including untranslated ones.
        Str key = UnescapeTemp(orig);
        catalog->index.Insert(key, len(catalog->values));
        if (len(trans) == 0) {
            nUntranslated++;
            catalog->values.Append({});
            continue;
        }
        Str value = UnescapeTemp(trans);
        // Keep Change Language recognizable if the user picks a language
        // accidentally. Build the suffix here so lookup never mutates storage.
        if (str::ContainsI(key, StrL("Change Language")) && !str::ContainsI(value, StrL("Change Language"))) {
            bool dots = str::EndsWith(value, StrL("..."));
            if (dots) {
                value.len -= 3;
            }
            value = str::JoinTemp(value, StrL(" (Change Language)"), dots ? StrL("...") : Str{});
        }
        catalog->values.Append(value);
    }
    if (nUntranslated > 0 && !str::Eq(langCodePref, StrL("en:"))) {
        logf("Untranslated strings: %d for lang '%s'\n", nUntranslated, langCodePref);
    }
    return catalog;
}

Str GetTranslation(Str s) {
    auto* catalog = CurrentCatalog();
    int idx = -1;
    if (!catalog || !catalog->langIdx || !catalog->index.Get(s, &idx)) {
        return s;
    }
    Str tr = catalog->values.At(idx);
    return len(tr) > 0 ? tr : s;
}

Str GetCurrentLangCode() {
    auto* catalog = CurrentCatalog();
    return GetLangCodeByIdx(catalog ? catalog->langIdx : 0);
}

void SetCurrentLangByCode(Str langCode) {
    ScopedMutex lock(&gCatalogMutex);
    int idx = FindLangIdx(langCode);
    if (idx < 0) {
        logf("SetCurrentLangByCode: unknown lang code: '%s'\n", langCode);
        // set to English
        idx = 0;
    }
    for (auto* catalog : gCatalogs) {
        if (catalog->langIdx == idx) {
            AtomicPtrSet(&gCurrentCatalog, catalog);
            return;
        }
    }
    if (idx == 0 && !gIsDebugBuild) {
        AtomicPtrSet(&gCurrentCatalog, nullptr);
        return;
    }
    int dataSize = 0;
    u8* data = GetEmbeddedFileData(StrL("translations.txt"), &dataSize);
    if (!data) {
        logf("SetCurrentLangByCode: translations.txt not found in IDR_EMBEDDED_PAK\n");
        AtomicPtrSet(&gCurrentCatalog, nullptr);
        return;
    }
    logf("SetCurrentLangByCode: translations.txt uncompressed=%d\n", dataSize);
    // empty file is expected when TRANS_UPLOAD_SECRET was missing at build time
    if (dataSize <= 0) {
        logf("SetCurrentLangByCode: translations.txt is empty (no translations available)\n");
        free(data);
        AtomicPtrSet(&gCurrentCatalog, nullptr);
        return;
    }
    Str d = Str((char*)data, dataSize);
    // whitespace-only / header-only with no strings: treat as empty
    bool hasString = false;
    for (int i = 0; i < d.len; i++) {
        if (d.s[i] == ':' && (i == 0 || d.s[i - 1] == '\n')) {
            hasString = true;
            break;
        }
    }
    if (!hasString) {
        logf("SetCurrentLangByCode: translations.txt has no strings (no translations available)\n");
        free(data);
        AtomicPtrSet(&gCurrentCatalog, nullptr);
        return;
    }
    auto* catalog = ParseTranslationsTxt(d, idx);
    free(data);
    VecAppend(gCatalogs, catalog);
    AtomicPtrSet(&gCurrentCatalog, catalog);
}

Str ValidateLangCode(Str langCode) {
    if (len(langCode) == 0) return {};
    int idx = FindLangIdx(langCode);
    if (idx < 0) {
        return {};
    }
    return GetLangCodeByIdx(idx);
}

bool IsCurrLangRtl() {
    auto* catalog = CurrentCatalog();
    return catalog && IsLangRtl(catalog->langIdx);
}

// BCP 47 / ISO 639 tags whose apptranslator code differs; most codes match
// the tag already ("de", "fr"). Longest tags first within a language.
static const char* gLocaleAliases =
    "zh-hans\0cn\0zh-cn\0cn\0zh-sg\0cn\0zh\0cn\0"
    "zh-hant\0tw\0zh-tw\0tw\0zh-hk\0tw\0zh-mo\0tw\0"
    "ko\0kr\0cs\0cz\0da\0dk\0pt-br\0br\0be\0by\0vi\0vn\0ms\0my\0hy\0am\0nb\0no\0"
    "sr-cyrl\0sr-rs\0sr-latn\0sp-rs\0sr\0sr-rs\0ca-valencia\0ca-xv\0fy\0fy-nl\0";

static int FindLangIdxByTag(Str tag) {
    int i = SeqStrIndex(gLocaleAliases, tag);
    if (i >= 0 && i % 2 == 0) {
        return FindLangIdx(SeqStrByIndex(gLocaleAliases, i + 1));
    }
    return FindLangIdx(tag);
}

// "zh-Hans-CN", "de_DE.UTF-8" or "pt_BR" to our language code, empty if we
// have no translation: the tag loses its last part until something matches
Str LangCodeFromLocale(Str locale) {
    int n = 0;
    while (n < len(locale) && locale.s[n] != '.' && locale.s[n] != '@') {
        n++;
    }
    TempStr tag = str::DupTemp(Str(locale.s, n));
    str::ToLowerInPlace(tag);
    str::TransCharsInPlace(tag, StrL("_"), StrL("-"));
    while (len(tag) > 0) {
        int idx = FindLangIdxByTag(tag);
        if (idx >= 0) {
            return GetLangCodeByIdx(idx);
        }
        int dash = str::LastIndexOfChar(tag, '-');
        if (dash <= 0) {
            break;
        }
        tag = Str(tag.s, dash);
    }
    return {};
}

#if !OS_WIN
// ng: the win32 half below maps a LANGID to our language code. Here the OS
// (macOS: the preferred languages list; a GUI app launched from Finder has no
// $LANG) or $LC_ALL / $LC_MESSAGES / $LANG name the language.
Str DetectUserLang() {
    StrVec locales;
    ::GetSystemPreferredLocales(locales);
    const char* envNames[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (const char* name : envNames) {
        const char* v = getenv(name);
        if (v && *v) {
            locales.Append(Str((char*)v));
        }
    }
    for (Str locale : locales) {
        Str code = LangCodeFromLocale(locale);
        if (len(code) > 0) {
            return code;
        }
    }
    return StrL("en");
}
#else
Str DetectUserLang() {
    LANGID langId = GetUserDefaultUILanguage();
    // try the exact match
    for (int i = 0; i < GetLangsCount(); i++) {
        if (langId == GetLangIdByIdx(i)) {
            return GetLangCodeByIdx(i);
        }
    }

    // see if we have a translation in a language that has the same
    // primary id as user's language and neutral sublang
    LANGID userLangIdNeutral = MAKELANGID(PRIMARYLANGID(langId), SUBLANG_NEUTRAL);
    for (int i = 0; i < GetLangsCount(); i++) {
        if (userLangIdNeutral == GetLangIdByIdx(i)) {
            return GetLangCodeByIdx(i);
        }
    }

    return StrL("en");
}
#endif

void Destroy() {
    ScopedMutex lock(&gCatalogMutex);
    AtomicPtrSet(&gCurrentCatalog, nullptr);
    DeleteVecMembers(gCatalogs);
}

} // namespace trans

static bool IsPercentDigit(int c) {
    return (c >= '0' && c <= '9') || (c >= 0x660 && c <= 0x669) || (c >= 0x6f0 && c <= 0x6f9);
}

// After Arabic text the bidi algorithm can put the percent sign before
// the digits (#6785). Embed just the number and its suffix left-to-right.
// As in PageRangeHintTemp, Windows text renderers can ignore LRI/PDI.
TempStr RtlPercentagesTemp(Str text) {
    if (!trans::IsCurrLangRtl() || (!str::Contains(text, StrL("%")) && !str::Contains(text, StrL("\u066A")))) {
        return text;
    }
    str::Builder out;
    int start = 0;
    int number = -1;
    for (int i = 0; i < len(text);) {
        int pos = i;
        int c = Utf8CodepointNext(text, i);
        if (IsPercentDigit(c)) {
            if (number < 0) {
                number = pos;
            }
            continue;
        }
        if (number < 0) {
            continue;
        }
        if ((c == '.' || c == ',' || c == 0x66b) && IsPercentDigit(Utf8CodepointAtByte(text, i))) {
            continue;
        }
        if (c == '%' || c == 0x66a) {
            out.Append(Str(text.s + start, number - start));
            out.Append(StrL("\u202A"));
            out.Append(Str(text.s + number, i - number));
            out.Append(StrL("\u202C"));
            start = i;
        }
        number = -1;
    }
    if (start == 0) {
        return text;
    }
    out.Append(Str(text.s + start, len(text) - start));
    return ToStrTemp(out);
}

#if IS_DEBUG
// translations.txt keeps C escapes; unescaped they must equal the compiled Tr() literal
bool Translations_UnitTestLocale() {
    struct {
        Str locale;
        Str want;
    } tests[] = {
        {StrL("zh_CN.UTF-8"), StrL("cn")},
        {StrL("zh-Hans-CN"), StrL("cn")},
        {StrL("zh-Hant-TW"), StrL("tw")},
        {StrL("zh"), StrL("cn")},
        {StrL("ko_KR"), StrL("kr")},
        {StrL("pt_BR"), StrL("br")},
        {StrL("pt_PT"), StrL("pt")},
        {StrL("de_DE.UTF-8@euro"), StrL("de")},
        {StrL("en-US"), StrL("en")},
        {StrL("sr-Latn-RS"), StrL("sp-rs")},
        {StrL("ca-ES-valencia"), StrL("ca")},
        {StrL("C"), {}},
        {StrL("xx-YY"), {}},
        {StrL(""), {}},
    };
    for (auto& t : tests) {
        Str got = trans::LangCodeFromLocale(t.locale);
        if (!str::Eq(got, t.want)) {
            logf("Translations_UnitTestLocale: '%s' => '%s', want '%s'\n", t.locale, got, t.want);
            return false;
        }
    }
    return true;
}

bool Translations_UnitTestUnescape() {
    struct {
        Str escaped;
        Str want;
    } tests[] = {
        {StrL("Font \\\"%s\\\" not found"), StrL("Font \"%s\" not found")},
        {StrL("Paused \\xC2\\xB7 %s"), StrL("Paused \xC2\xB7 %s")},
        {StrL("a\\nb\\tc\\\\d\\re"), StrL("a\nb\tc\\d\re")},
        {StrL("it\\'s"), StrL("it's")},
    };
    for (auto& t : tests) {
        TempStr got = trans::UnescapeTemp(t.escaped);
        // GetTranslation() matches on len first
        if (len(got) != len(t.want) || !str::Eq(got, t.want)) {
            logf("Translations_UnitTestUnescape: '%s' => '%s', want '%s'\n", t.escaped, got, t.want);
            return false;
        }
    }
    return true;
}

bool Translations_UnitTestLookup() {
    using namespace trans;
    ScopedMutex lock(&gCatalogMutex);
    void* saved = AtomicPtrGet(&gCurrentCatalog);
    Str d = StrL(
        "header\nheader\n:Open\nde:Offnen\n:Close\nfr:Fermer\n:Change Language\nde:Sprache\n:Change "
        "Language...\nde:Sprache...\n:Open\nde:Dup\n");
    auto* de = ParseTranslationsTxt(d, FindLangIdx(StrL("de")));
    auto* fr = ParseTranslationsTxt(d, FindLangIdx(StrL("fr")));
    defer {
        AtomicPtrSet(&gCurrentCatalog, saved);
        delete de;
        delete fr;
    };
    AtomicPtrSet(&gCurrentCatalog, de);
    bool ok = str::Eq(GetTranslation(StrL("Open")), StrL("Offnen"));
    ok = ok && str::Eq(GetTranslation(StrL("Close")), StrL("Close"));
    ok = ok && str::Eq(GetTranslation(StrL("New command")), StrL("New command"));
    ok = ok && str::Eq(GetTranslation(StrL("Change Language")), StrL("Sprache (Change Language)"));
    ok = ok && str::Eq(GetTranslation(StrL("Change Language...")), StrL("Sprache (Change Language)..."));
    // a substring of a key must not match
    ok = ok && str::Eq(GetTranslation(Str("Openx", 4)), StrL("Offnen"));

    Str held = GetTranslation(StrL("Change Language..."));
    AtomicPtrSet(&gCurrentCatalog, fr);
    ok = ok && str::Eq(GetTranslation(StrL("Close")), StrL("Fermer"));
    ok = ok && str::Eq(held, StrL("Sprache (Change Language)..."));
    auto read = [](bool* passed) {
        for (int i = 0; i < 10000; i++) {
            Str value = GetTranslation(StrL("Open"));
            if (!str::Eq(value, StrL("Open")) && !str::Eq(value, StrL("Offnen"))) {
                return;
            }
        }
        *passed = true;
    };
    bool passed = false;
    ThreadHandle thread = StartThread(MkFunc0<bool>(read, &passed), StrL("TranslationLookup"));
    for (int i = 0; i < 10000; i++) {
        AtomicPtrSet(&gCurrentCatalog, i % 2 ? de : fr);
    }
    ok = JoinThread(&thread, -1) && passed && ok;
    Str percents = StrL("2x3 150% (12.5%) ١٥٠% ۱۲٫۵٪.");
    ok = ok && str::Eq(RtlPercentagesTemp(percents), percents);
    Str embedded = StrL("2x3 \u202A150%\u202C (\u202A12.5%\u202C) \u202A١٥٠%\u202C \u202A۱۲٫۵٪\u202C.");
    for (Str lang : {StrL("ar"), StrL("fa"), StrL("ku"), StrL("he")}) {
        auto* rtl = ParseTranslationsTxt(d, FindLangIdx(lang));
        AtomicPtrSet(&gCurrentCatalog, rtl);
        ok = ok && str::Eq(RtlPercentagesTemp(percents), embedded);
        ok = ok && str::Eq(RtlPercentagesTemp(StrL("%date %user 2x3")), StrL("%date %user 2x3"));
        AtomicPtrSet(&gCurrentCatalog, saved);
        delete rtl;
    }
    return ok;
}

bool Translations_UnitTestAccessKeys() {
    Str english[] = {StrL("&File"), StrL("&Go To"), StrL("Read Aloud"), StrL("Debug")};
    constexpr int n = dimof(english);
    struct {
        Str titles[n];
        Str want[n];
    } tests[] = {
        {{StrL("&File"), StrL("&Go To"), StrL("Read Aloud"), StrL("Debug")},
         {StrL("&File"), StrL("&Go To"), StrL("&Read Aloud"), StrL("&Debug")}},
        // the first letter is taken: first letters of other words, then any letter
        {{StrL("&Datei"), StrL("&Gehe"), StrL("Debug Rot"), StrL("Debug")},
         {StrL("&Datei"), StrL("&Gehe"), StrL("Debug &Rot"), StrL("D&ebug")}},
        // Vietnamese: ASCII letters first, never T (Alt + T is a shortcut)
        {{StrL("T\xE1\xBA\xADp tin"), StrL("Nh\xE1\xBA\xA3y"),
          StrL("\xC4\x90\xE1\xBB\x8D"
               "c To"),
          StrL("Debug")},
         {StrL("T\xE1\xBA\xAD&p tin"), StrL("&Nh\xE1\xBA\xA3y"), StrL("\xC4\x90\xE1\xBB\x8D&c To"), StrL("&Debug")}},
        // Chinese: the English key in parentheses
        {{StrL("\xE6\x96\x87(&F)"), StrL("\xE5\x89\x8D"), StrL("\xE6\x9C\x97"), StrL("Debug")},
         {StrL("\xE6\x96\x87(&F)"), StrL("\xE5\x89\x8D(&G)"), StrL("\xE6\x9C\x97(&R)"), StrL("&Debug")}},
        // Arabic and Russian keys can't be typed on a Latin keyboard: the English
        // key instead, also for a '&' after the title
        {{StrL("&\xD9\x85\xD9\x84"), StrL("\xD9\x85\xD9\x84&"), StrL("\xD8\xA7\xD9\x84"), StrL("Debug")},
         {StrL("\xD9\x85\xD9\x84(&F)"), StrL("\xD9\x85\xD9\x84(&G)"), StrL("\xD8\xA7\xD9\x84(&R)"), StrL("&Debug")}},
        {{StrL("&\xD0\xA4\xD0\xB0\xD0\xB9\xD0\xBB"), StrL("\xD0\x9F\xD0\xB5\xD1\x80\xD0\xB5&\xD1\x85\xD0\xBE\xD0\xB4"),
          StrL("Read"), StrL("Debug")},
         {StrL("\xD0\xA4\xD0\xB0\xD0\xB9\xD0\xBB(&F)"),
          StrL("\xD0\x9F\xD0\xB5\xD1\x80\xD0\xB5\xD1\x85\xD0\xBE\xD0\xB4(&G)"), StrL("&Read"), StrL("&Debug")}},
    };
    StrVec eng;
    for (Str s : english) {
        eng.Append(s);
    }
    for (auto& t : tests) {
        StrVec titles;
        for (Str s : t.titles) {
            titles.Append(s);
        }
        AddMissingAccessKeys(titles, eng);
        for (int i = 0; i < n; i++) {
            if (!str::Eq(titles.At(i), t.want[i])) {
                logf("Translations_UnitTestAccessKeys: '%s' => '%s', want '%s'\n", t.titles[i], titles.At(i),
                     t.want[i]);
                return false;
            }
        }
    }
    return true;
}
#endif

Str Tr(Str s) {
    return trans::GetTranslation(s);
}

// the case-folded access key of a title, 0 if it has none
static int AccessKeyOf(WStr s) {
    for (int i = 0; i + 1 < s.len; i++) {
        if (s.s[i] != L'&') {
            continue;
        }
        if (s.s[i + 1] != L'&') {
            return FoldCaseRune(s.s[i + 1]);
        }
        i++;
    }
    return 0;
}

static bool IsAccessKeyLetter(int c) {
    // Alt + digit selects a tab
    return IsAlNumW(c) && !(c >= '0' && c <= '9');
}

// Where to put '&' in s, -1 if it has no ASCII letter to use. A key in another
// script can't be typed with a Latin keyboard, which is often the one in use
// (#6705). First letters of words go first.
static int FindAccessKeyPos(WStr s, const Vec<int>& used) {
    for (int pass = 0; pass < 2; pass++) {
        bool wantWordStart = pass == 0;
        bool prevInWord = false;
        for (int i = 0; i < s.len; i++) {
            int c = s.s[i];
            bool isWordStart = !prevInWord;
            prevInWord = IsAlNumW(c) || IsCombiningMark(c);
            if (c >= 0x80 || !IsAccessKeyLetter(c) || isWordStart != wantWordStart) {
                continue;
            }
            if (!VecContains(used, FoldCaseRune(c))) {
                return i;
            }
        }
    }
    return -1;
}

// s without its access key's '&', or a trailing '&' that marks nothing; some
// translations put it after a right-to-left title, where it made "(" the key
// of "Title&(&F)" (#6705)
static WStr RemoveAccessKeyMark(WStr s) {
    WCHAR* out = AllocArrayTemp<WCHAR>(s.len + 1);
    int n = 0;
    bool removed = false;
    for (int i = 0; i < s.len; i++) {
        if (s.s[i] == L'&' && i + 1 < s.len && s.s[i + 1] == L'&') {
            out[n++] = s.s[i++];
            out[n++] = s.s[i];
            continue;
        }
        if (s.s[i] == L'&' && !removed) {
            removed = true;
            continue;
        }
        out[n++] = s.s[i];
    }
    out[n] = 0;
    return WStr(out, n);
}

static bool IsAsciiLetterKey(int key) {
    return key >= 'a' && key <= 'z';
}

// the key for "Title(&X)": the English title's own, else another of its
// letters, else any; 0 if all are used
static char FindEnglishAccessKey(Str english, const Vec<int>& used) {
    int own = AccessKeyOf(ToWStrTemp(english));
    TempStr all = str::JoinTemp(english, StrL("abcdefghijklmnopqrstuvwxyz"));
    for (int i = -1; i < len(all); i++) {
        int c = i < 0 ? own : FoldCaseRune((u8)all.s[i]);
        if (c >= 'a' && c <= 'z' && !VecContains(used, c)) {
            return (char)(c - 'a' + 'A');
        }
    }
    return 0;
}

// Every title gets an ASCII letter as its key, unique among them: one of its
// own, else the English title's in parentheses, "Datei(&F)".
void AddMissingAccessKeys(StrVec& titles, const StrVec& english) {
    Vec<int> used;
    // Alt + T is CmdTranslateSelectionTooltip's shortcut, which wins over a menu
    VecAppend(used, (int)'t');
    for (int i = 0; i < len(titles); i++) {
        WStr ws = ToWStrTemp(titles.At(i));
        int key = AccessKeyOf(ws);
        if (IsAsciiLetterKey(key) && !VecContains(used, key)) {
            VecAppend(used, key);
            continue;
        }
        bool trailingMark = ws.len > 0 && ws.s[ws.len - 1] == L'&' && !AccessKeyOf(ws);
        if (key || trailingMark) {
            titles.SetAt(i, ToUtf8Temp(RemoveAccessKeyMark(ws)));
        }
    }
    for (int i = 0; i < len(titles); i++) {
        Str title = titles.At(i);
        WStr ws = ToWStrTemp(title);
        if (AccessKeyOf(ws)) {
            continue;
        }
        int pos = FindAccessKeyPos(ws, used);
        if (pos >= 0) {
            VecAppend(used, FoldCaseRune(ws.s[pos]));
            TempStr before = ToUtf8Temp(WStr(ws.s, pos));
            TempStr after = ToUtf8Temp(WStr(ws.s + pos, ws.len - pos));
            titles.SetAt(i, str::JoinTemp(before, StrL("&"), after));
            continue;
        }
        char key = FindEnglishAccessKey(english.At(i), used);
        if (key) {
            VecAppend(used, FoldCaseRune(key));
            titles.SetAt(i, fmt("%s(&%c)", title, key));
        }
    }
}
