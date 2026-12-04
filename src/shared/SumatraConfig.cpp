/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"

#include "resource.h"
#include "Version.h"
#include "SumatraConfig.h"

bool gIsDebugBuild = IS_DEBUG;
bool gIsAsanBuild = IS_ASAN;

#ifdef PRE_RELEASE_VER
bool gIsPreReleaseBuild = true;
#else
bool gIsPreReleaseBuild = false;
#endif

// Day this file was compiled, e.g. "2026-10-03" for a __DATE__ of "Oct  3 2026".
TempStr BuiltOnDate() {
    const int kMonthLen = 3;
    const int kDayPos = 4;
    const int kYearPos = 7;
    const int kYearLen = 4;
    const char* months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char* d = __DATE__;

    int month = 1;
    while (month < 12 && memcmp(d, months + (month - 1) * kMonthLen, kMonthLen) != 0) {
        month++;
    }

    // day is space-padded
    int tens = d[kDayPos] == ' ' ? 0 : d[kDayPos] - '0';
    int day = tens * 10 + (d[kDayPos + 1] - '0');

    return fmt("%s-%02d-%02d", Str(d + kYearPos, kYearLen), month, day);
}

Str currentVersion = Str(CURR_VERSION_STRA);

#ifdef GIT_COMMIT_ID
Str gitCommitId = Str(QM(GIT_COMMIT_ID));
#else
Str gitCommitId;
#endif

static Str gSendMeAFileUrl;
static Str gSendMeAFileApiKey;

// Set at startup using strings from the command-line parser's permanent arena.
void SetSendMeAFileOverrides(Str url, Str apiKey) {
    gSendMeAFileUrl = url;
    gSendMeAFileApiKey = apiKey;
}

Str SendMeAFileUrl() {
    return gSendMeAFileUrl ? gSendMeAFileUrl : StrL("https://sendmeafile.arslexis.io");
}

TempStr SendMeAFileUploadKeyTemp() {
    if (gSendMeAFileApiKey) {
        return str::DupTemp(gSendMeAFileApiKey);
    }
#ifdef SENDMEAFILE_UPLOAD_KEY_XOR
    constexpr u8 kUploadKeyMask = 0x5a;
    Str encoded = StrL(QM(SENDMEAFILE_UPLOAD_KEY_XOR));
    int n = len(encoded) / 2;
    if (n == 0 || len(encoded) % 2 != 0) {
        return {};
    }
    char* key = AllocArrayTemp<char>(n + 1);
    if (!str::HexToMem(encoded, Str(key, n))) {
        return {};
    }
    for (int i = 0; i < n; i++) {
        key[i] ^= kUploadKeyMask;
    }
    key[n] = '\0';
    return Str(key, n);
#else
    return {};
#endif
}

#ifdef DISABLE_DOCUMENT_RESTRICTIONS
bool gDisableDocumentRestrictions = true;
#else
bool gDisableDocumentRestrictions = false;
#endif

bool gIsStoreBuild = false;

// set by -for-testing cmd-line flag, used for ad-hoc testing by humans
// or agents. Always starts a new instance, doesn't restore a session and
// doesn't save settings
bool gForTesting = false;

int GetAppIconID() {
    return IDI_SUMATRAPDF;
}
