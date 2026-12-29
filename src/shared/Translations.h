/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

namespace trans {

int GetLangsCount();

Str GetCurrentLangCode();

void SetCurrentLangByCode(Str langCode);
Str ValidateLangCode(Str langCode);

// Returns s on a miss. Translated strings stay valid across language changes until Destroy().
Str GetTranslation(Str s);
Str GetLangCodeByIdx(int idx);
Str GetLangNameByIdx(int idx);
bool IsCurrLangRtl();
Str DetectUserLang();
Str LangCodeFromLocale(Str locale);
void Destroy();

} // namespace trans

// For display only, after formatting. Keep the original text for edits and searches.
TempStr RtlPercentagesTemp(Str text);

// Gives each title without an access key ("&X") a key no other title uses
// (#6705). english has the untranslated titles, in the same order.
void AddMissingAccessKeys(StrVec& titles, const StrVec& english);

// the OS's UI languages, most preferred first; implemented per platform
void GetSystemPreferredLocales(StrVec& out);

Str Tr(Str s);
inline Str Tr(const char* s) {
    return Tr(Str(s));
}
template <int N>
inline Str Tr(const char (&s)[N]) {
    return Tr(Str((char*)s, N - 1));
}

// TrN() marks strings that need to be translated but are used in a context
// that doesn't allow calling Trans::GetTranslationTemp() (e.g. when used as part
// of a struct). This allows the translation manager script to see the string
// but they'll need additional code that does Trans::GetTranslationTemp() on them
#define TrN(x) StrL(x)
