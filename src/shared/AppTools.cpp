/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/WinDynCalls.h"
#include "base/DbgHelpDyn.h"
#include "base/File.h"
#include "base/DirScan.h"
#include "base/Win.h"
#include "base/Launch.h"

#include "gui/UIModels.h"

#include "SumatraConfig.h"
#include "Translations.h"
#include "Version.h"
#include "AppTools.h"

// Registry, CSIDL, resources and Toolhelp are Windows-only. AppTools_posix.cpp
// supplies the portable app-data helpers.
#if OS_WIN

/* Returns true, if a Registry entry indicates that this executable has been
   created by an installer (and should be updated through an installer) */
static bool HasBeenInstalled() {
    // see GetDefaultInstallationDir() in Installer.cpp
    TempStr regPathUninst =
        str::JoinTemp(StrL("Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"), StrL(kAppName));
    TempStr installedPath = LoggedReadRegStr2Temp(regPathUninst, StrL("InstallLocation"));
    if (len(installedPath) == 0) {
        return false;
    }

    TempStr exePath = GetSelfExePathTemp();
    if (!str::EndsWithI(installedPath, StrL(".exe"))) {
        installedPath = path::JoinTemp(installedPath, path::GetBaseNameTemp(exePath));
    }
    return path::IsSame(installedPath, exePath);
}

static bool PathStripBaseNameInPlace(Str& path) {
    if (!path.s) {
        return false;
    }
    TempStr base = path::GetBaseNameTemp(path);
    if (base.s > path.s) {
        base.s[-1] = 0;
        path.len = (int)(base.s - path.s - 1);
        return true;
    }
    return false;
}

// return true if path is in a given dir, even if dir is a junction etc.
static bool IsPathInDirSmart(Str path, Str dir) {
    TempStr work = str::DupTemp(path);
    Str p = work;
    while (p) {
        if (path::IsSame(dir, p)) {
            return true;
        }
        if (!PathStripBaseNameInPlace(p)) {
            break;
        }
    }
    return false;
}

static bool IsExeInProgramFiles() {
    TempStr exePath = GetSelfExePathTemp();
    TempStr dir = GetSpecialFolderTemp(CSIDL_PROGRAM_FILES);
    if (IsPathInDirSmart(exePath, dir)) {
        return true;
    }
    dir = GetSpecialFolderTemp(CSIDL_PROGRAM_FILESX86);
    return IsPathInDirSmart(exePath, dir);
}

/* Return false if this program has been started from "Program Files" directory
   (which is an indicator that it has been installed) or from the last known
   location of a SumatraPDF installation: */
bool IsRunningInPortableMode() {
    // cache the result so that it will be consistent during the lifetime of the process
    static int sCacheIsPortable = -1; // -1 == uninitialized, 0 == installed, 1 == portable
    if (sCacheIsPortable != -1) {
        return sCacheIsPortable != 0;
    }

    sCacheIsPortable = 0;
    if (gIsStoreBuild) {
        return false;
    }

    if (HasBeenInstalled()) {
        return false;
    }

    if (!IsExeInProgramFiles()) {
        sCacheIsPortable = 1;
    }
    return sCacheIsPortable != 0;
}

bool IsDllBuild() {
    HRSRC resSrc = FindResourceW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), RT_RCDATA);
    return resSrc != nullptr;
}

// true if the executable name indicates installer or uninstaller mode
// (e.g. SumatraPDF-prerel-64-install.exe)
bool IsInstallerOrUninstallerExe() {
    TempStr exeName = path::GetBaseNameTemp(GetSelfExePathTemp());
    return str::ContainsI(exeName, StrL("uninstall")) || str::ContainsI(exeName, StrL("install"));
}

static Str gAppDataDir;

void DeleteAppTools() {
    // gAppDataDir is allocated from gPermArena (freed wholesale on exit)
    gAppDataDir = {};
}

// crash reports from one machine: the default dir normalized to '' (LastError
// 0x12). Repeat path::NormalizeTemp's steps to see which one fails.
static void LogEmptyNormalizedDir(Str orig) {
    TempWStr ws = ToWStrTemp(orig);
    logf("SetAppDataDir: '%s' (len %d) normalized to '', wide len %d\n", orig, len(orig), len(ws));
    if (len(ws) == 0) {
        return;
    }
    WCHAR* pathZ = CWStrTemp(ws);
    SetLastError(0);
    DWORD cch = GetFullPathNameW(pathZ, 0, nullptr, nullptr);
    DWORD err = GetLastError();
    logf("  GetFullPathNameW size: %d, err: %d\n", (int)cch, (int)err);
    if (!cch) {
        return;
    }
    WCHAR* full = AllocArrayTemp<WCHAR>((int)cch);
    SetLastError(0);
    DWORD n = GetFullPathNameW(pathZ, cch, full, nullptr);
    err = GetLastError();
    logf("  GetFullPathNameW: %d, err: %d, '%s'\n", (int)n, (int)err, ToUtf8Temp(WStr(full, (int)n)));
    SetLastError(0);
    cch = GetLongPathNameW(full, nullptr, 0);
    err = GetLastError();
    logf("  GetLongPathNameW size: %d, err: %d\n", (int)cch, (int)err);
    if (cch > 0) {
        WCHAR* longBuf = AllocArrayTemp<WCHAR>((int)cch);
        SetLastError(0);
        n = GetLongPathNameW(full, longBuf, cch);
        err = GetLastError();
        TempStr longPath = n > 0 && n < cch ? ToUtf8Temp(WStr(longBuf, (int)n)) : TempStr{};
        logf("  GetLongPathNameW: %d, err: %d, '%s'\n", (int)n, (int)err, longPath);
    }
}

void SetAppDataDir(Str dir) {
    Str orig = dir;
    dir = path::NormalizeTemp(dir);
    if (len(dir) == 0 && len(orig) > 0) {
        LogEmptyNormalizedDir(orig);
    }
    // don't try to create root directories like d:\ (CreateAll would fail)
    bool isRootDir = len(dir) == 3 && dir.s[1] == ':' && dir.s[2] == '\\';
    if (!isRootDir) {
        bool ok = dir::CreateAll(dir);
        if (!ok) {
            logf("SetAppDataDir: failed to create directory '%s'\n", dir);
            LogLastError();
            ReportIf(true);
        }
    }
    // lives for the whole program: allocate from the perm arena. SetAppDataDir
    // is called at most a couple of times (default + a -appdata override), so the
    // (rare) replaced value being retained until exit is negligible.
    gAppDataDir = str::Dup(GetPermArena(), dir);
}

TempStr GetAppDataDirTemp() {
    if (gAppDataDir) {
        return gAppDataDir;
    }
    bool isPortable = IsRunningInPortableMode();
    TempStr dir;
    if (isPortable) {
        dir = GetSelfExeDirTemp();
        // sometimes people put executable in directory like c:\windows
        // and we can't write to it. in that case we'll fall back to %APPDATA%
        if (!dir::HasWriteAccess(dir)) {
            logf("GetAppDataDirTemp: no write access to '%s'\n", dir);
            dir = {};
        }
    }
    if (len(dir) == 0) {
        dir = GetSpecialFolderTemp(CSIDL_LOCAL_APPDATA, true);
        if (len(dir) == 0) {
            LogLastError();
            ReportIf(true);
            dir = GetTempDirTemp(); // shouldn't happen, last chance thing
        }
        dir = path::JoinTemp(dir, StrL(kAppName));
    }
    logf("GetAppDataDirTemp(): '%s'%s\n", dir, Str(isPortable ? " (portable)" : "(installed)"));
    SetAppDataDir(dir);
    return gAppDataDir;
}

// List of rules used to detect TeX editors.

#define kRegCurrentVer "Software\\Microsoft\\Windows\\CurrentVersion"

// clang-format off
static TextEditor editorRules[] = {
    {
        StrL("Code.exe"),
        StrL(R"(--goto "%f:%l")"),
        RegType::BinaryPath,
        StrL(kRegCurrentVer "\\Uninstall\\{771FD6B0-FA20-440A-A002-3B3BAC16DC50}_is1"),
        StrL("DisplayIcon"),
    },
    {
        StrL("WinEdt.exe"),
         StrL("\"[Open(|%f|);SelPar(%l,8)]\""),
        RegType::BinaryPath,
        StrL(kRegCurrentVer "\\App Paths\\WinEdt.exe"),
        {}
    },
    {
        StrL("WinEdt.exe"),
        StrL("\"[Open(|%f|);SelPar(%l,8)]\""),
        RegType::BinaryDir,
        StrL("Software\\WinEdt"),
        StrL("Install Root"),
    },
    {
        StrL("notepad++.exe"),
        StrL("-n%l \"%f\""),
        RegType::BinaryPath,
        StrL(kRegCurrentVer "\\App Paths\\notepad++.exe"),
        {}
    },
    {
        StrL("notepad++.exe"),
        StrL("-n%l \"%f\""),
        RegType::BinaryDir,
        StrL("Software\\Notepad++"),
        {}
    },
    {
        StrL("notepad++.exe"),
        StrL("-n%l \"%f\""),
        RegType::BinaryPath,
        StrL(kRegCurrentVer "\\Uninstall\\Notepad++"),
        StrL("DisplayIcon"),
    },
    {
        StrL("sublime_text.exe"),
        StrL("\"%f:%l:%c\""),
       RegType:: BinaryDir,
        StrL(kRegCurrentVer "\\Uninstall\\Sublime Text 3_is1"),
        StrL("InstallLocation"),
    },
    {
        StrL("sublime_text.exe"),
        StrL("\"%f:%l:%c\""),
        RegType::BinaryPath,
        StrL(kRegCurrentVer "\\Uninstall\\Sublime Text 3_is1"),
        StrL("DisplayIcon"),
    },
    {
        StrL("sublime_text.exe"),
        StrL("\"%f:%l:%c\""),
        RegType::BinaryDir,
        StrL(kRegCurrentVer "\\Uninstall\\Sublime Text 2_is1"),
         StrL("InstallLocation"),
    },
    {
        StrL("sublime_text.exe"),
        StrL("\"%f:%l:%c\""),
        RegType::BinaryPath,
        StrL(kRegCurrentVer "\\Uninstall\\Sublime Text 2_is1"),
        StrL("DisplayIcon"),
    },
    {
        StrL("sublime_text.exe"),
        StrL("\"%f:%l:%c\""),
        RegType::BinaryPath,
        StrL(kRegCurrentVer "\\Uninstall\\Sublime Text_is1"),
        StrL("DisplayIcon"),
    },
    {
        StrL("TeXnicCenter.exe"),
        StrL("/ddecmd \"[goto('%f', '%l')]\""),
        RegType::BinaryDir,
        StrL("Software\\ToolsCenter\\TeXnicCenterNT"),
        StrL("AppPath"),
    },
    {
        StrL("TeXnicCenter.exe"),
        StrL("/ddecmd \"[goto('%f', '%l')]\""),
        RegType::BinaryDir,
        StrL(kRegCurrentVer "\\Uninstall\\TeXnicCenter_is1"),
        StrL("InstallLocation"),
    },
    {
        StrL("TeXnicCenter.exe"),
        StrL("/ddecmd \"[goto('%f', '%l')]\""),
        RegType::BinaryDir,
        StrL(kRegCurrentVer "\\Uninstall\\TeXnicCenter Alpha_is1"),
        StrL("InstallLocation"),
    },
    {
        StrL("TEXCNTR.exe"),
        StrL("/ddecmd \"[goto('%f', '%l')]\""),
        RegType::BinaryDir,
        StrL("Software\\ToolsCenter\\TeXnicCenter"),
        StrL("AppPath"),
    },
    {
        StrL("TEXCNTR.exe"),
        StrL("/ddecmd \"[goto('%f', '%l')]\""),
        RegType::BinaryDir,
        StrL(kRegCurrentVer "\\Uninstall\\TeXnicCenter_is1"),
        StrL("InstallLocation"),
    },
    {
        StrL("WinShell.exe"),
        StrL("-c \"%f\" -l %l"),
        RegType::BinaryDir,
        StrL(kRegCurrentVer "\\Uninstall\\WinShell_is1"),
        StrL("InstallLocation"),
    },
    {
        StrL("gvim.exe"),
        StrL("\"%f\" +%l"),
        RegType::BinaryPath,
        StrL("Software\\Vim\\Gvim"),
        StrL("path"),
    },
    {
        // TODO: add this rule only if the latex-suite for ViM is installed
        // (http://vim-latex.sourceforge.net/documentation/latex-suite.txt)
        StrL("gvim.exe"),
        StrL("-c \":RemoteOpen +%l %f\""),
        RegType::BinaryPath,
        StrL("Software\\Vim\\Gvim"),
        StrL("path"),
    },
    {
        StrL("texmaker.exe"),
        StrL("\"%f\" -line %l"),
        RegType::SiblingPath,
        StrL(kRegCurrentVer "\\Uninstall\\Texmaker"),
        StrL("UninstallString"),
    },
    {
        StrL("TeXworks.exe"),
        StrL("-p=%l \"%f\""),
        RegType::BinaryDir,
        StrL(kRegCurrentVer "\\Uninstall\\{41DA4817-4D2A-4D83-AD02-6A2D95DC8DCB}_is1"),
        StrL("InstallLocation"),
        // TODO: find a way to detect where emacs is installed
        // "emacsclientw.exe","+%l \"%f\"", BinaryPath, "???", "???",
    },
};

// clang-format on

static bool didFindTextEditors = false;
static void FindTextEditors() {
    if (didFindTextEditors) {
        return;
    }
    StrVec found;
    int n = dimofi(editorRules);
    for (int i = 0; i < n; i++) {
        auto& rule = editorRules[i];
        Str regKey = rule.regKey;
        Str regValue = rule.regValue;
        TempStr path = LoggedReadRegStr2Temp(regKey, regValue);
        if (len(path) == 0) {
            continue;
        }

        TempStr exePath;
        Str binaryFileName = rule.binaryFilename;
        Str inverseSearchArgs = rule.inverseSearchArgs;
        if (rule.type == RegType::SiblingPath) {
            // remove file part
            TempStr dir = path::GetDirTemp(path);
            exePath = path::JoinTemp(dir, binaryFileName);
        } else if (rule.type == RegType::BinaryDir) {
            exePath = path::JoinTemp(path, binaryFileName);
        } else { // if (editor_rules[i].Type == BinaryPath)
            exePath = path;
        }
        // don't show duplicate entries
        if (found.FindI(exePath) != -1) {
            continue;
        }
        // don't show inexistent paths (and don't try again for them)
        if (!file::Exists(exePath)) {
            found.Append(exePath);
            continue;
        }

        rule.fullPath = str::Dup(exePath);
        rule.openFileCmd = str::Dup(fmt("\"%s\" %s", exePath, inverseSearchArgs));
        found.Append(exePath);
    }
    didFindTextEditors = true;
}

// Detect TeX editors installed on the system and construct the
// corresponding inverse search commands.
void DetectTextEditors(Vec<TextEditor*>& res) {
    FindTextEditors();
    int n = dimofi(editorRules);
    for (int i = 0; i < n; i++) {
        TextEditor* e = &editorRules[i];
        if (len(e->openFileCmd) == 0) {
            continue;
        }
        VecAppend(res, e);
    }
}

// Detected text-editor command lines plus the current setting, if any.
void CollectInverseSearchCommands(StrVec& out, Str cmdLine) {
    out.Reset();
    Vec<TextEditor*> textEditors;
    DetectTextEditors(textEditors);
    for (auto* e : textEditors) {
        AppendIfNotExists(&out, e->openFileCmd);
    }
    if (cmdLine) {
        AppendIfNotExists(&out, cmdLine);
    }
}

/* Default size for the window, happens to be american A4 size (I think) */
constexpr double kDefPageRatio = 612.0 / 792.0;

constexpr int kMinWinDx = 50;
constexpr int kMinWinDy = 50;
// how much of the title bar's width must be on screen to grab it
constexpr int kMinVisibleCaptionDx = 120;

// The lower half of the title bar must be in the work area across
// kMinVisibleCaptionDx (or the whole width of a narrower window), so the window
// can be dragged back. The upper half may be outside: a snapped frame's
// invisible resize border is.
static bool IsCaptionVisible(Rect r, Rect work, int captionDy) {
    Rect halfCaption(r.x, r.y + (captionDy / 2), r.dx, captionDy / 2);
    Rect visible = halfCaption.Intersect(work);
    if (visible.IsEmpty()) {
        return false;
    }
    return visible.dx >= std::min(r.dx, kMinVisibleCaptionDx);
}

void EnsureAreaVisibility(Rect& r) {
    // adjust to the work-area of the current monitor (not necessarily the primary one)
    Rect work = GetWorkAreaRect(r, nullptr);

    // make sure that the window is neither too small nor bigger than the monitor
    if (r.dx < kMinWinDx || r.dx > work.dx) {
        r.dx = std::min((int)((double)work.dy * kDefPageRatio), work.dx);
    }
    if (r.dy < kMinWinDy || r.dy > work.dy) {
        r.dy = work.dy;
    }

    int captionDy = GetSystemMetrics(SM_CYCAPTION);
    if (!IsCaptionVisible(r, work, captionDy)) {
        r = Rect(work.TL(), r.Size());
    }
}

// A window with only a sliver of its title bar on screen is moved back.
bool AppTools_UnitTestCaptionVisible() {
    Rect work(0, 0, 1920, 1040);
    constexpr int captionDy = 24;
    struct {
        Rect r;
        bool want;
    } cases[] = {
        {Rect(100, 100, 800, 600), true},   // all on screen
        {Rect(1800, 100, 800, 600), true},  // 120 px of the title bar
        {Rect(1900, 100, 800, 600), false}, // 20 px
        {Rect(-780, 100, 800, 600), false}, // 20 px on the left
        {Rect(100, -7, 800, 1054), true},   // snapped: top resize border above the work area
        {Rect(100, -20, 800, 600), true},   // lower half of the title bar partly inside
        {Rect(100, 1030, 800, 600), false}, // title bar below the work area
        {Rect(100, -40, 800, 600), false},  // title bar above the work area
        {Rect(1840, 100, 80, 600), true},   // narrow window, all of it on screen
        {Rect(1870, 100, 80, 600), false},  // narrow window, 50 of 80 px on screen
    };
    for (auto& c : cases) {
        if (IsCaptionVisible(c.r, work, captionDy) != c.want) {
            fprintf(stderr, "IsCaptionVisible(%d, %d, %d, %d): want %d\n", c.r.x, c.r.y, c.r.dx, c.r.dy, (int)c.want);
            return false;
        }
    }
    return true;
}

Rect GetDefaultWindowPos() {
    RECT workArea;
    SystemParametersInfo(SPI_GETWORKAREA, 0, &workArea, 0);
    Rect work = ToRect(workArea);

    Rect r = work;
    r.dx = std::min((int)((double)r.dy * kDefPageRatio), work.dx);
    r.x = work.x + ((work.dx - r.dx) / 2);

    return r;
}

// build id of the running exe (see GetPeBuildIdTemp), cached; empty on error
Str BuildIdOfAppExe() {
    static Str id;
    if (id) {
        return id;
    }
    TempStr res = GetPeBuildIdTemp(GetSelfExePathTemp());
    if (len(res) == 0) {
        return {};
    }
    id = str::Dup(res);
    return id;
}

TempStr GetWebViewDataDirTemp() {
    TempStr dir = GetSpecialFolderTemp(CSIDL_LOCAL_APPDATA, false);
    if (len(dir) == 0) {
        // no such folder, e.g. started with a different USERPROFILE.
        // WebView2 can't be used without a profile folder.
        dir = GetTempDirTemp();
    }
    if (len(dir) == 0) {
        return {};
    }
    dir = path::JoinTemp(dir, StrL("SumatraPDF-data"));
    char id[7] = "000000";
    Str buildId = BuildIdOfAppExe();
    if (buildId) {
        str::BufSet(Str(id, dimof(id)), buildId);
    }
    dir = path::JoinTemp(dir, Str(id));
    return path::JoinTemp(dir, fmt("webview-%llu", GetCurrProcessId()));
}

// seconds since ft, from a FILETIME's 100-ns ticks
static i64 FileTimeAgeSecs(FILETIME ft, const ULARGE_INTEGER& now) {
    ULARGE_INTEGER t;
    t.LowPart = ft.dwLowDateTime;
    t.HighPart = ft.dwHighDateTime;
    if (t.QuadPart >= now.QuadPart) {
        return 0;
    }
    return (i64)((now.QuadPart - t.QuadPart) / 10000000ULL);
}

// delete locally cached copies of cbx files that haven't been opened in a
// while. Network-drive cbx archives over 32 MB are copied under
// <data>/cbx-cache/ to avoid slow re-reads; they're pure cache so evicting
// cold entries is safe.
static void DeleteStaleCbxCacheFiles(Str dataDir, const ULARGE_INTEGER& now) {
    TempStr cacheDir = path::JoinTemp(dataDir, StrL("cbx-cache"));
    if (path::GetType(cacheDir) != path::Type::Dir) {
        return;
    }
    constexpr i64 kMaxAgeSec = 7LL * 24 * 60 * 60;
    DirIter di{cacheDir};
    di.includeFiles = true;
    di.includeDirs = false;
    for (DirIterEntry* de : di) {
        TempStr ext = path::GetExtTemp(de->name);
        bool isCbx = str::EqI(ext, StrL(".cbx")) || str::EqI(ext, StrL(".cbz")) || str::EqI(ext, StrL(".cbr")) ||
                     str::EqI(ext, StrL(".cb7")) || str::EqI(ext, StrL(".cbt"));
        if (!isCbx) {
            continue;
        }
        i64 ageSec = FileTimeAgeSecs(de->accessTime, now);
        if (ageSec < kMaxAgeSec) {
            continue;
        }
        bool ok = file::Delete(de->filePath);
        logf("DeleteStaleCbxCacheFiles: delete '%s' (age %lld days) -> %d\n", de->filePath,
             (long long)(ageSec / (24LL * 60 * 60)), (int)ok);
    }
}

// Copies of OneNote/Outlook extracts, a folder each (files directly in
// open-cache are from older versions). Delete leftovers from a crash; live
// tabs delete their own copy when the tab closes.
static void DeleteStaleOpenCacheFiles(Str dataDir, const ULARGE_INTEGER& now) {
    TempStr cacheDir = path::JoinTemp(dataDir, StrL("open-cache"));
    if (path::GetType(cacheDir) != path::Type::Dir) {
        return;
    }
    constexpr i64 kMaxAgeSec = 24LL * 60 * 60;
    DirIter di{cacheDir};
    di.includeFiles = true;
    di.includeDirs = true;
    for (DirIterEntry* de : di) {
        // listing a folder updates its access time, writing its copy doesn't
        FILETIME atime = de->isDir ? de->modificationTime : de->accessTime;
        i64 ageSec = FileTimeAgeSecs(atime, now);
        if (ageSec < kMaxAgeSec) {
            continue;
        }
        bool ok = de->isDir ? dir::RemoveAll(de->filePath) : file::Delete(de->filePath);
        logf("DeleteStaleOpenCacheFiles: delete '%s' (age %lld h) -> %d\n", de->filePath, (long long)(ageSec / 3600),
             (int)ok);
    }
}

// WebView2 can keep its browser process alive for several seconds after
// SumatraPDF exits. Each process therefore gets its own profile directory;
// remove profiles whose owning process no longer exists. If WebView2 still
// has a file open, this harmlessly fails and a later startup retries.
static void DeleteStaleWebViewProfiles() {
    TempStr webViewRoot = path::GetDirTemp(GetWebViewDataDirTemp());
    if (len(webViewRoot) == 0) {
        return;
    }
    DirIter webViews{webViewRoot};
    webViews.includeFiles = false;
    webViews.includeDirs = true;
    for (DirIterEntry* de : webViews) {
        Str pidText = de->name;
        if (!str::TrimPrefix(pidText, StrL("webview-")) || len(pidText) == 0) {
            continue;
        }
        bool isPid = true;
        for (int i = 0; i < len(pidText); i++) {
            if (!str::IsDigit(pidText.s[i])) {
                isPid = false;
                break;
            }
        }
        if (!isPid) {
            continue;
        }
        int pid = ParseInt(pidText);
        if (pid <= 0) {
            continue;
        }
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
        if (process) {
            bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
            CloseHandle(process);
            if (running) {
                continue;
            }
        } else if (GetLastError() != ERROR_INVALID_PARAMETER) {
            continue;
        }
        bool ok = dir::RemoveAll(de->filePath);
        logf("DeleteStaleWebViewProfiles: remove '%s' -> %d\n", de->filePath, (int)ok);
    }
}

// the caches both apps fill on Windows; dataDir is the app's GetSumatraDataDirTemp()
void DeleteStaleWinCaches(Str dataDir) {
    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER now;
    now.LowPart = nowFt.dwLowDateTime;
    now.HighPart = nowFt.dwHighDateTime;
    if (len(dataDir) > 0) {
        DeleteStaleCbxCacheFiles(dataDir, now);
        DeleteStaleOpenCacheFiles(dataDir, now);
    }
    DeleteStaleWebViewProfiles();
}

#endif // OS_WIN

// Generate full path for a file or directory for storing data
TempStr GetPathInAppDataDirTemp(Str name) {
    if (len(name) == 0) {
        return {};
    }
    TempStr dir = GetAppDataDirTemp();
    return path::JoinTemp(dir, name);
}

// Portable helpers shared with AppTools_posix.cpp.

// Format the file size in a short form that rounds to the largest size unit
// e.g. "3.48 GB", "12.38 MB", "23 KB"
TempStr FormatFileSizeShortTransTemp(i64 size) {
    Str units[3] = {Tr("GB"), Tr("MB"), Tr("KB")};
    return str::FormatSizeShortTemp(size, units);
}

// format file size in a readable way e.g. 1348258 is shown
// as "1.29 MB (1,348,258 Bytes)"
TempStr FormatFileSizeTransTemp(i64 size) {
    if (size <= 0) {
        return fmt("%d", size);
    }
    TempStr n1 = FormatFileSizeShortTransTemp(size);
    TempStr n2 = str::FormatNumWithThousandSepTemp(size);
    return fmt("%s (%s %s)", n1, n2, Tr("Bytes"));
}

// returns true if file exists
bool LaunchFileIfExists(Str path) {
    if (len(path) == 0) {
        return false;
    }
    if (!file::Exists(path)) {
        logf("LaunchFileIfExists: !file::Exists('%s')\n", path);
        return false;
    }
    if (gIsStoreBuild) {
        path = path::GetNonVirtualTemp(path);
        logf("LaunchFileIfExists: gIsStoreBuild, path='%s'\n", path);
    }
    LaunchFileShell(path, {}, StrL("open"));
    return true;
}

#if OS_WIN

// Updates the drive letter for a path that could have been on a removable drive,
// if that same path can be found on a different removable drive
// returns true if the path has been changed
bool AdjustVariableDriveLetter(Str& path) {
    // Don't bother if the file path is still valid
    if (file::Exists(path)) {
        return false;
    }
    // only check absolute path on drives i.e. those that start with "d:\"
    if (len(path) < 4 || path.s[1] != ':') {
        return false;
    }

    // Iterate through all (other) removable drives and try to find the file there
    char szDrive[] = "A:\\";
    char origDrive = path.s[0];
    for (DWORD driveMask = GetLogicalDrives(); driveMask; driveMask >>= 1) {
        if ((driveMask & 1) && szDrive[0] != origDrive && path::HasVariableDriveLetter(Str(szDrive))) {
            path.s[0] = szDrive[0];
            if (file::Exists(path)) {
                return true;
            }
        }
        szDrive[0]++;
    }
    path.s[0] = origDrive;
    return false;
}

// files are considered untrusted, if they're either loaded from a
// non-file URL in plugin mode, or if they're marked as being from
// an untrusted zone (e.g. by the browser that's downloaded them)
bool IsUntrustedFile(Str filePath, Str fileURL) {
    TempStr protocol;
    if (fileURL && !str::IsNull(str::Parse(fileURL, "%S:", &protocol))) {
        if (len(protocol) > 1 && !str::EqI(protocol, StrL("file"))) {
            return true;
        }
    }

    if (file::GetZoneIdentifier(filePath) >= URLZONE_INTERNET) {
        return true;
    }

    // check all parents of embedded files and ADSs as well
    TempStr path = str::DupTemp(filePath);
    while (len(path) > 2 && str::ContainsChar(Str(path.s + 2, path.len - 2), ':')) {
        Str lastColon = str::SliceFromCharLast(path, ':');
        *lastColon.s = '\0';
        path.len = (int)(lastColon.s - path.s);
        if (file::GetZoneIdentifier(path) >= URLZONE_INTERNET) {
            return true;
        }
    }

    return false;
}

TempStr GetTempDirPathTemp() {
    return GetTempDirTemp();
}

#endif // OS_WIN

TempStr PathForDisplayTemp(Str path) {
#if OS_WASM
    return path::GetBaseNameTemp(path);
#else
    return str::DupTemp(path);
#endif
}
