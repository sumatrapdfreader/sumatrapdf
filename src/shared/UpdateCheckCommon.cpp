/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/UITask.h"
#if OS_WIN
#include "base/Win.h"
#endif
#include "base/SquareTreeParser.h"
#include "base/Http.h"
#include "base/File.h"
#include "base/Crypto.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppTools.h"
#include "AppSettings.h"
#include "Version.h"
#include "SumatraConfig.h"
#include "Translations.h"
#include "SumatraPDF.h"
#include "Notifications.h"
#include "MainWindow.h"
#include "HomePage.h"
#include "UpdateCheck.h"
#include "UpdateCheckCommon.h"

// an available update surfaced by the pre-release startup notification; the
// "Download and update" link downloads & installs it (owned here until then)
UpdateInfo* gPendingUpdate = nullptr;

bool HasPendingPreReleaseUpdate() {
    return gPendingUpdate != nullptr;
}

void DeleteFileAfterDelay(Str path, int sleepMs) {
    if (sleepMs > 0) {
        SleepInMs(sleepMs);
    }
    // The launching executable may still be mapped when the first attempt runs.
    constexpr int kRetryDelayMs = 250;
    int attempts = OS_WIN && sleepMs > 0 ? 20 : 1;
    for (int attempt = 0; attempt < attempts; attempt++) {
        if (attempt > 0) {
            SleepInMs(kRetryDelayMs);
        }
        if (file::Delete(path)) {
            logf("Deleted '%s'\n", path);
            return;
        }
    }
    logf("Failed to delete '%s'\n", path);
}

#if OS_WIN
// Portable update: copy this process onto dstPath, relaunch it, and delete us.
void UpdateSelfTo(Str dstPath, int sleepMs) {
    ReportIf(len(dstPath) == 0);
    if (!file::Exists(dstPath)) {
        logf("UpdateSelfTo: failed because destination doesn't exist\n");
        return;
    }

    logf("UpdateSelfTo: '%s', sleep for %d ms\n", dstPath, sleepMs);
    // the launcher must exit before we overwrite it
    SleepInMs(sleepMs);

    TempStr srcPath = GetSelfExePathTemp();
    bool ok = file::OverwriteAtomicRetry(dstPath, srcPath, 20, 250);
    if (!ok) {
        logf("UpdateSelfTo: failed to overwrite '%s' with '%s'\n", dstPath, srcPath);
        return;
    }
    logf("UpdateSelfTo: copied self to '%s'\n", dstPath);

    TempStr args = fmt(R"(-sleep-ms 500 -delete-file "%s")", srcPath);
    CreateProcessHelper(dstPath, args);
}
#else
void UpdateSelfTo(Str, int) {}
#endif

bool IsTrustedUpdateDlUrl(Str dlURL) {
    return str::StartsWith(dlURL, kExpectedDlHost);
}

void BuildUpdateURL(str::Builder& url, Str baseURL, UpdateCheck updateCheckType) {
    url.Reset(baseURL);
    AppendClientInfoQuery(url);
    url.Append(StrL("&withPromo"));
    if (UpdateCheck::UserInitiated == updateCheckType) {
        url.Append(StrL("&force"));
    }
}

// each [Name, URL, Info] node of the Promo list as a home page promo line:
// "Try [Edna](https://edna.arslexis.io): Note taking web app"
static TempStr PromoMarkupTemp(SquareTreeNode* promo) {
    if (!promo) {
        return {};
    }
    str::Builder s;
    for (SquareTreeNode::DataItem* item : promo->data) {
        SquareTreeNode* n = item->child;
        Str name = n ? n->GetValue(StrL("Name")) : Str{};
        Str url = n ? n->GetValue(StrL("URL")) : Str{};
        if (len(name) == 0 || len(url) == 0) {
            continue;
        }
        s.Append(fmt("Try [%s](%s)", name, url));
        Str info = n->GetValue(StrL("Info"));
        if (len(info) > 0) {
            s.Append(fmt(": %s", info));
        }
        s.AppendChar('\n');
    }
    return ToStrTemp(s);
}

UpdateInfo* ParseUpdateInfo(Str d) {
    // if a user configures os-wide proxy that is not a regular ie proxy
    // (which we pick up) we might get garbage http response
    // check if response looks valid
    if (len(d) == 0) {
        return nullptr;
    }
    Str prefix = (d.s[0] == '[') ? StrL("[SumatraPDF]") : StrL("SumatraPDF");
    if (!str::StartsWith(d, prefix)) {
        return nullptr;
    }

    SquareTreeNode* root = ParseSquareTree(d);
    if (!root) {
        return nullptr;
    }
    AutoDelete delRoot(root);

    SetPromoString(PromoMarkupTemp(root->GetChild(StrL("Promo"))));

    SquareTreeNode* node = root->GetChild(StrL("SumatraPDF"));
    if (!node) {
        return nullptr;
    }

    Str latestVer = node->GetValue(StrL("Latest"));
    if (!IsValidProgramVersion(latestVer)) {
        return nullptr;
    }
    auto* res = new UpdateInfo();
    res->latestVer = str::Dup(latestVer);
    Str onDate = node->GetValue(StrL("BuiltOn"));
    if (onDate) {
        res->builtOn = str::Dup(onDate);
    }

    // those are optional. if missing, we'll just tell the user to go to website to download
    res->installer64 = str::Dup(node->GetValue(StrL("Installer64")));
    res->installerArm64 = str::Dup(node->GetValue(StrL("InstallerArm64")));
    res->installer32 = str::Dup(node->GetValue(StrL("Installer32")));

    res->portable64 = str::Dup(node->GetValue(StrL("PortableExe64")));
    res->portableArm64 = str::Dup(node->GetValue(StrL("PortableExeArm64")));
    res->portable32 = str::Dup(node->GetValue(StrL("PortableExe32")));
    res->downloadPage = str::Dup(node->GetValue(StrL("DownloadPage")));

#if OS_DARWIN
    // ng: a mac build replaces itself with the .zip of its architecture:
    // ZipArm64 / ZipX64, ZipArm64Sha256 / ZipX64Sha256; DmgArm64 / DmgX64 is
    // what the browser gets when we can't
    Str arch = IsArmBuild() ? StrL("Arm64") : StrL("X64");
    res->dlURL = str::Dup(node->GetValue(fmt("Zip%s", arch)));
    res->dlSha256 = str::Dup(node->GetValue(fmt("Zip%sSha256", arch)));
    Str dmg = node->GetValue(fmt("Dmg%s", arch));
    if (len(dmg) > 0) {
        str::ReplaceWithCopy(&res->downloadPage, dmg);
    }
#else

    // figure out which executable to download
    Str dlURL;
    bool isDll = IsDllBuild();
    if (IsArmBuild()) {
        dlURL = isDll ? res->installerArm64 : res->portableArm64;
    } else if (IsProcess64()) {
        dlURL = isDll ? res->installer64 : res->portable64;
    } else {
        dlURL = isDll ? res->installer32 : res->portable32;
    }
    res->dlURL = str::Dup(dlURL);
#endif
    return res;
}

static bool IsLinuxPkgKeyChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
}

LinuxPkgKind ParseLinuxPackageInfo(Str d, TempStr* keyOut) {
    *keyOut = {};
    Str kindStr;
    Str key;
    StrVec lines;
    Split(&lines, d, StrL("\n"));
    for (Str line : lines) {
        if (str::TrimPrefix(line, StrL("Kind:")) > 0) {
            str::TrimWsBoth(line);
            kindStr = line;
        } else if (str::TrimPrefix(line, StrL("Key:")) > 0) {
            str::TrimWsBoth(line);
            key = line;
        }
    }
    if (len(key) == 0 || len(key) > 64) {
        return LinuxPkgKind::None;
    }
    for (int i = 0; i < len(key); i++) {
        if (!IsLinuxPkgKeyChar(key.s[i])) {
            return LinuxPkgKind::None;
        }
    }
    static const struct {
        const char* name;
        LinuxPkgKind kind;
    } kinds[] = {
        {"deb", LinuxPkgKind::Deb},           {"rpm", LinuxPkgKind::Rpm}, {"arch", LinuxPkgKind::Arch},
        {"appimage", LinuxPkgKind::AppImage}, {"tar", LinuxPkgKind::Tar}, {"aur", LinuxPkgKind::Aur},
    };
    for (auto& k : kinds) {
        if (str::Eq(kindStr, Str(k.name))) {
            *keyOut = str::DupTemp(key);
            return k.kind;
        }
    }
    return LinuxPkgKind::None;
}

bool FindLinuxPackage(Str updateInfo, Str key, TempStr* urlOut, TempStr* sha256Out) {
    *urlOut = {};
    *sha256Out = {};
    SquareTreeNode* root = ParseSquareTree(updateInfo);
    if (!root) {
        return false;
    }
    AutoDelete delRoot(root);
    SquareTreeNode* node = root->GetChild(StrL("SumatraPDF"));
    if (!node) {
        return false;
    }
    Str url = node->GetValue(fmt("Package-%s", key));
    if (len(url) == 0) {
        return false;
    }
    *urlOut = str::DupTemp(url);
    *sha256Out = str::DupTemp(node->GetValue(fmt("Package-%s-Sha256", key)));
    return true;
}

bool LinuxPkgInstallsItself(LinuxPkgKind kind) {
    return kind == LinuxPkgKind::Deb || kind == LinuxPkgKind::Rpm || kind == LinuxPkgKind::Arch ||
           kind == LinuxPkgKind::AppImage;
}

// gathers the facts DecideUpdateCheck needs from settings and permissions
bool ShouldCheckForUpdate(UpdateCheck updateCheckType, bool inProgress) {
    UpdateCheckFacts f;
    f.inProgress = inProgress;
    // when forcing, we download pre-release, which shows a greater version
    // than our build, so only a user-initiated check may download it
#ifdef FORCE_AUTO_UPDATE
    f.forcePreReleaseOnly = true;
#endif
    f.userInitiated = updateCheckType == UpdateCheck::UserInitiated;
    f.hasInternet = HasPermission(Perm::InternetAccess);
    f.canSavePrefs = HasPermission(Perm::SavePreferences);
    f.checkForUpdates = gSettings->checkForUpdates;
    FILETIME never{};
    f.firstStart = FileTimeEq(gSettings->timeOfLastUpdateCheck, never);
    f.isPreRelease = gIsPreReleaseBuild;
    FILETIME currentTimeFt;
    GetSystemTimeAsFileTime(&currentTimeFt);
    f.secsSinceLast = FileTimeDiffInSecs(currentTimeFt, gSettings->timeOfLastUpdateCheck);
    return DecideUpdateCheck(f) == UpdateCheckChoice::Check;
}
