/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/AutoWin.h"
#include "base/UITask.h"
#if OS_WIN
#include <io.h>
#else
#include <limits.h>
#include <unistd.h>
#endif

#include "base/File.h"

// we pad data read with 3 zeros for convenience. That way returned
// data is a valid null-terminated string or WCHAR*.
// 3 is for absolute worst case of WCHAR* where last char was partially written
constexpr int kZeroPaddingCount = 3;

// GUI-subsystem exes can lack CRT stdout even when launched with a pipe.
void WriteStdout(Str data) {
    if (len(data) == 0) {
        return;
    }
#if OS_WIN
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, data.s, (DWORD)len(data), &written, nullptr);
        return;
    }
#endif
    fwrite(data.s, 1, (size_t)len(data), stdout);
}

void WriteStdoutLn(Str data) {
    WriteStdout(data);
    WriteStdout(StrL("\n"));
}

TempStr MakeUniqueFilePathTemp(Str path) {
    if (!file::Exists(path)) {
        return str::DupTemp(path);
    }
    TempStr noExt = path::GetPathNoExtTemp(path);
    TempStr ext = path::GetExtTemp(path);
    for (int i = 1; i < 10000; i++) {
        TempStr candidate = fmt("%s.%d%s", noExt, i, ext);
        if (!file::Exists(candidate)) {
            return candidate;
        }
    }
    return str::DupTemp(path);
}

bool FileTimeEq(const FILETIME& a, const FILETIME& b) {
    return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime;
}

#if OS_WIN

// Defined in Win.cpp; avoid pulling all of Win.h into this file.
void LogLastError(DWORD err = 0);

// Same value as HINSTANCE in WinMain for this image (exe or DLL).
// Using __ImageBase (not GetModuleHandle(nullptr)) so DLL builds report the
// DLL path, not the host process path.
EXTERN_C IMAGE_DOS_HEADER __ImageBase;

TempStr GetTempFilePathTemp(Str filePrefix) {
    WCHAR tempDir[MAX_PATH]{};
    DWORD res = ::GetTempPathW(dimof(tempDir), tempDir);
    if (!res || res >= dimof(tempDir)) {
        return {};
    }
    if (len(filePrefix) == 0) {
        return ToUtf8Temp(tempDir);
    }
    WCHAR path[MAX_PATH]{};
    WCHAR* filePrefixW = CWStrTemp(filePrefix);
    if (!GetTempFileNameW(tempDir, filePrefixW, 0, path)) {
        DWORD err = GetLastError();
        logf("GetTempFilePathTemp: GetTempFileNameW failed tempDir='%s' prefix='%s' lastError=%u\n", WStr(tempDir),
             filePrefix, err);
        LogLastError(err);
        return {};
    }
    return ToUtf8Temp(path);
}

// GetModuleFileNameW() truncates silently: on a buffer that is too small it
// fills it, returns the buffer size and sets ERROR_INSUFFICIENT_BUFFER, so a
// short read is the only way to know the whole path arrived. Grow until it
// does. initialCch is a parameter so tests can force the growing.
// kMaxPathCch is the longest path Windows itself accepts.
constexpr int kMaxPathCch = 32 * 1024;

TempWStr GetModulePathTemp(HMODULE mod, int initialCch) {
    int cch = initialCch < 1 ? 1 : initialCch;
    for (;;) {
        WCHAR* buf = AllocArrayTemp<WCHAR>(cch + 1);
        if (!buf) {
            return {};
        }
        DWORD n = GetModuleFileNameW(mod, buf, (DWORD)cch);
        if (n == 0) {
            LogLastError();
            return {};
        }
        if ((int)n < cch) {
            return WStr(buf, (int)n);
        }
        if (cch >= kMaxPathCch) {
            logf("GetModulePathTemp: path longer than %d chars\n", kMaxPathCch);
            return WStr(buf, (int)n);
        }
        cch *= 2;
    }
}

// "C:\dir" or "\\server\share": not "dir", ".", "\dir" (current drive) or
// "C:dir" (current dir of drive C)
static bool IsFullyQualifiedDir(Str dir) {
    if (len(dir) >= 3 && str::IsAlNum(dir.s[0]) && dir.s[1] == ':' && path::IsSep(dir.s[2])) {
        return true;
    }
    return len(dir) >= 3 && path::IsSep(dir.s[0]) && path::IsSep(dir.s[1]);
}

TempStr FindExeInPathEnvTemp(Str exeName) {
    if (len(exeName) == 0) {
        return {};
    }
    DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (size == 0) {
        return {};
    }
    WCHAR* buf = AllocArrayTemp<WCHAR>((int)size + 1);
    DWORD n = GetEnvironmentVariableW(L"PATH", buf, size);
    if (n == 0 || n >= size) {
        return {};
    }
    TempStr envPath = ToUtf8Temp(WStr(buf, (int)n));
    StrVec dirs;
    Split(&dirs, envPath, StrL(";"), true);
    for (Str dir : dirs) {
        // an entry can be quoted: "C:\Program Files\x"
        str::TrimWSInPlace(dir, str::TrimOpt::Both);
        if (len(dir) >= 2 && dir.s[0] == '"' && dir.s[len(dir) - 1] == '"') {
            dir = Str(dir.s + 1, len(dir) - 2);
        }
        if (!IsFullyQualifiedDir(dir)) {
            continue;
        }
        TempStr exe = path::JoinTemp(dir, exeName);
        if (path::GetType(exe) == path::Type::File) {
            return exe;
        }
    }
    return {};
}

// Path of this process image (exe or DLL that contains this code).
TempStr GetSelfExePathTemp() {
    return ToUtf8Temp(GetModulePathTemp((HMODULE)&__ImageBase, MAX_PATH + 1));
}

#endif

int FileTimeDiffInSecs(const FILETIME& ft1, const FILETIME& ft2) {
    i64 diff = (i64)FileTimeToU64(ft1) - (i64)FileTimeToU64(ft2);
    return (int)(diff / (i64)kFileTimeTicksPerSec);
}

// Directory containing GetSelfExePathTemp().
TempStr GetSelfExeDirTemp() {
    TempStr path = GetSelfExePathTemp();
#if !OS_WIN
    if (len(path) == 0) {
        return {};
    }
#endif
    return path::GetDirTemp(path);
}

TempStr GetPathInExeDirTemp(Str fileName) {
    TempStr dir = GetSelfExeDirTemp();
#if !OS_WIN
    if (len(dir) == 0) {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof(cwd))) {
            return fileName;
        }
        dir = str::DupTemp(Str(cwd));
    }
#endif
    TempStr path = path::JoinTemp(dir, fileName);
    path = path::NormalizeTemp(path);
    return path;
}

namespace path {

bool IsSep(char c) {
    return c == kPathSepChar || (OS_WIN && c == '/');
}

static bool IsSep(WCHAR c) {
    return c == kPathSepWChar || (OS_WIN && c == L'/');
}

// the Str / WStr path helpers share these bodies

template <typename S>
static S BaseNameT(S path) {
    int start = path.len;
    while (start > 0 && !IsSep(path.s[start - 1])) {
        start--;
    }
    return S(path.s + start, path.len - start);
}

template <typename S>
static S JoinTempT(S dir, S name, S name2, S sep) {
    if (name && IsSep(name.s[0])) {
        name = S(name.s + 1, name.len - 1);
    }
    S dirSep = sep;
    if (len(dir) == 0 || IsSep(dir.s[dir.len - 1])) {
        dirSep = {};
    }
    S res = str::JoinTemp(dir, dirSep, name);
    if (name2) {
        res = JoinTempT(res, name2, S{}, sep);
    }
    return res;
}

// "." for a bare name, the root ("\", "C:\" or a UNC "\\server") when the
// name sits right under it, else everything before the separator
template <typename S>
static S DirTempT(S path) {
    S baseName = BaseNameT(path);
    int n = (int)(baseName.s - path.s);
    if (n == 0) {
        return S{};
    }
    if (n == 2 && IsSep(path.s[0]) && IsSep(path.s[1])) {
        return str::DupTemp(path);
    }
    if (n == 1 || (n == 3 && path.s[1] == ':')) {
        return str::DupTemp(S(path.s, n));
    }
    return str::DupTemp(S(path.s, n - 1));
}

TempStr GetBaseNameTemp(Str path) {
    return BaseNameT(path);
}

TempStr JoinTemp(Str dir, Str name, Str name2) {
    return JoinTempT(dir, name, name2, StrL(kPathSep));
}

TempWStr JoinTemp(WStr dir, WStr name, WStr name2) {
    return JoinTempT(dir, name, name2, WStr(kPathSepWStr, 1));
}

Str Join(Arena* a, Str dir, Str name) {
    return str::Dup(a, JoinTemp(dir, name));
}

Str Join(Str dir, Str name) {
    return Join(nullptr, dir, name);
}

WStr Join(WStr dir, WStr name, WStr name2) {
    return wstr::Dup(JoinTemp(dir, name, name2));
}

TempStr GetDirTemp(Str path) {
    TempStr res = DirTempT(path);
    return res.s ? res : str::DupTemp(StrL("."));
}

TempWStr GetDirTemp(WStr path) {
    return DirTempT(path);
}

static int GetExtPos(Str path) {
    int ext = -1;
    for (int i = 0; i < path.len; i++) {
        char c = path.s[i];
        if (c == '.') {
            ext = i;
        } else if (IsSep(c)) {
            ext = -1;
        }
    }
    return ext;
}

TempStr GetExtTemp(Str path) {
    int ext = GetExtPos(path);
    if (ext < 0) {
        return StrL("");
    }
    return str::DupTemp(Str(path.s + ext, path.len - ext));
}

TempStr GetPathNoExtTemp(Str path) {
    int ext = GetExtPos(path);
    if (ext < 0) {
        return str::DupTemp(path);
    }
    return str::DupTemp(Str(path.s, ext));
}

TempStr ToOSTemp(Str path) {
#if OS_WIN
    return str::ReplaceTemp(path, StrL("/"), StrL("\\"));
#else
    return str::DupTemp(path);
#endif
}

static Str AdvanceUntilWildcardMatch(Str fileName, Str filter);

static bool MatchWildcardsRec(Str fileName, Str filter) {
    if (len(filter) == 0) {
        return len(fileName) == 0;
    }
    switch (filter.s[0]) {
        case '\0':
        case ';':
            return len(fileName) == 0;
        case '*': {
            Str filterRest(filter.s + 1, filter.len - 1);
            fileName = AdvanceUntilWildcardMatch(fileName, filterRest);
            return len(fileName) > 0 || len(filterRest) == 0 || filterRest.s[0] == ';';
        }
        case '?':
            return len(fileName) > 0 &&
                   MatchWildcardsRec(Str(fileName.s + 1, fileName.len - 1), Str(filter.s + 1, filter.len - 1));
        default:
            return len(fileName) > 0 && tolower((u8)fileName.s[0]) == tolower((u8)filter.s[0]) &&
                   MatchWildcardsRec(Str(fileName.s + 1, fileName.len - 1), Str(filter.s + 1, filter.len - 1));
    }
}

static Str AdvanceUntilWildcardMatch(Str fileName, Str filter) {
    while (len(fileName) > 0 && !MatchWildcardsRec(fileName, filter)) {
        fileName.s++;
        fileName.len--;
    }
    return fileName;
}

bool Match(Str path, Str filter) {
    Str baseName = GetBaseNameTemp(path);
    if (len(baseName) == 0) {
        return false;
    }
    while (str::ContainsChar(filter, ';')) {
        if (MatchWildcardsRec(baseName, filter)) {
            return true;
        }
        int semiIdx = str::IndexOfChar(filter, ';');
        filter = Str(filter.s + semiIdx + 1, filter.len - semiIdx - 1);
    }
    return MatchWildcardsRec(baseName, filter);
}

bool IsWslUnc(Str path) {
    return str::StartsWithI(path, StrL("\\\\wsl.localhost\\")) || str::StartsWithI(path, StrL("\\\\wsl$\\"));
}

bool IsWslMount(Str path) {
    if (len(path) == 0 || !str::StartsWithI(path, StrL("/mnt/"))) {
        return false;
    }
    if (path.len < 6) {
        return false;
    }
    char drive = (char)tolower((unsigned char)path.s[5]);
    return drive >= 'a' && drive <= 'z' && (path.len == 6 || IsSep(path.s[6]));
}

TempStr WslUncToUnixTemp(Str path) {
    if (len(path) == 0) {
        return {};
    }

    int off = 0;
    if (str::StartsWithI(path, StrL("\\\\wsl.localhost\\"))) {
        off = LenL("\\\\wsl.localhost\\");
    } else if (str::StartsWithI(path, StrL("\\\\wsl$\\"))) {
        off = LenL("\\\\wsl$\\");
    } else {
        return {};
    }

    for (; off < path.len && path.s[off] && !IsSep(path.s[off]); off++) {
        ;
    }
    if (off >= path.len || !IsSep(path.s[off]) || off + 1 >= path.len) {
        return {};
    }

    TempStr unixPath = str::JoinTemp(StrL("/"), Str(path.s + off + 1, path.len - off - 1));
    str::TransCharsInPlace(unixPath, StrL("\\"), StrL("/"));
    return unixPath;
}

TempStr WindowsToWslMountTemp(Str path) {
    if (len(path) == 0 || path.len < 3) {
        return {};
    }
    char drive = (char)tolower((unsigned char)path.s[0]);
    if (!(drive >= 'a' && drive <= 'z' && path.s[1] == ':' && IsSep(path.s[2]))) {
        return {};
    }

    TempStr rest = str::DupTemp(Str(path.s + 3, path.len - 3));
    str::TransCharsInPlace(rest, StrL("\\"), StrL("/"));
    return fmt("/mnt/%c/%s", drive, rest);
}

// path is dir, or something inside it. Only at a separator, so "C:\foo"
// does not contain "C:\foobar".
bool IsInDir(Str path, Str dir) {
    int n = len(dir);
    if (n == 0 || len(path) < n) {
        return false;
    }
    if (!str::StartsWithI(path, dir)) {
        return false;
    }
    if (len(path) == n) {
        return true;
    }
    if (IsSep(dir.s[n - 1])) {
        return true;
    }
    return IsSep(path.s[n]);
}

#if OS_WIN

Type GetType(Str path) {
    DWORD attrs = GetCachedAttributes(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return Type::None;
    }
    return (attrs & FILE_ATTRIBUTE_DIRECTORY) ? Type::Dir : Type::File;
}

// Network-drive attribute cache: GetFileAttributesExW on UNC/mapped drives is
// slow and menu rebuild / Exists / GetSize can hit the same path repeatedly.
// One entry stores full WIN32_FILE_ATTRIBUTE_DATA for both GetCachedAttributes
// and GetCachedAttributesEx.
struct AttrsCacheEntry {
    char* path = nullptr; // owned heap string
    bool ok = false;      // last GetFileAttributesEx result
    WIN32_FILE_ATTRIBUTE_DATA data{};
    u64 tickMs = 0;
};

static Mutex gAttrsCacheMutex;
static Vec<AttrsCacheEntry> gAttrsCache;
constexpr u64 kAttrsCacheTtlMs = 60ull * 60ull * 1000ull; // 1 hour
constexpr int kAttrsCacheMaxEntries = 512;

static void FreeAttrsCacheEntry(AttrsCacheEntry& e) {
    free(e.path);
    e.path = nullptr;
    e.ok = false;
    e.data = {};
    e.tickMs = 0;
}

// Look up a non-expired cache entry. Caller holds gAttrsCacheMutex.
// Returns true if a live entry was found (ok or failed query).
static bool LookupAttrsCache(Str path, u64 now, bool* okOut, WIN32_FILE_ATTRIBUTE_DATA* dataOut) {
    ReportDebugIf(!gAttrsCacheMutex.IsHeldByCurrentThread());
    for (int i = 0; i < len(gAttrsCache); i++) {
        AttrsCacheEntry& e = gAttrsCache[i];
        if (!e.path || !str::EqI(Str(e.path), path)) {
            continue;
        }
        if (now - e.tickMs > kAttrsCacheTtlMs) {
            FreeAttrsCacheEntry(e);
            return false;
        }
        *okOut = e.ok;
        *dataOut = e.data;
        return true;
    }
    return false;
}

// Insert or update cache entry. Caller holds gAttrsCacheMutex.
static void StoreAttrsCache(Str path, u64 now, bool ok, const WIN32_FILE_ATTRIBUTE_DATA& data) {
    ReportDebugIf(!gAttrsCacheMutex.IsHeldByCurrentThread());
    int freeIdx = -1;
    int oldestIdx = -1;
    u64 oldestTick = UINT64_MAX;
    for (int i = 0; i < len(gAttrsCache); i++) {
        AttrsCacheEntry& e = gAttrsCache[i];
        if (!e.path) {
            if (freeIdx < 0) {
                freeIdx = i;
            }
            continue;
        }
        if (str::EqI(Str(e.path), path)) {
            e.ok = ok;
            e.data = data;
            e.tickMs = now;
            return;
        }
        if (e.tickMs < oldestTick) {
            oldestTick = e.tickMs;
            oldestIdx = i;
        }
    }
    if (freeIdx < 0 && len(gAttrsCache) < kAttrsCacheMaxEntries) {
        freeIdx = len(gAttrsCache);
        VecAppendBlanks(gAttrsCache, 1);
    }
    if (freeIdx < 0) {
        freeIdx = oldestIdx;
    }
    if (freeIdx < 0) {
        return;
    }
    AttrsCacheEntry& e = gAttrsCache[freeIdx];
    FreeAttrsCacheEntry(e);
    Str owned = str::Dup(path);
    e.path = owned.s;
    e.ok = ok;
    e.data = data;
    e.tickMs = now;
}

// Non-fixed drive availability (network / removable / …). When a mapped or UNC
// drive is offline, GetFileAttributesEx is very slow; after the first failure
// we cache "unavailable" and fail subsequent paths on that drive for a few
// minutes without touching the network again.
struct DriveAvailEntry {
    DriveAvailEntry* next = nullptr;
    char driveName[128]; // "X" or "\\server\share"
    bool isAvailable = false;
    u64 lastCheckMs = 0;
};

static DriveAvailEntry* gDriveAvailHead = nullptr;
constexpr u64 kDriveAvailTtlMs = 4ull * 60ull * 1000ull; // 4 minutes

static UINT GetCachedDriveType(char drive);

// Fill keyOut with a non-fixed drive key ("X" or "\\server\share"). Returns
// false for fixed drives, relative paths, and paths we do not guard.
static bool GetNonFixedDriveKey(Str path, char* keyOut, int keyCap) {
    if (len(path) == 0 || !keyOut || keyCap < 2) {
        return false;
    }
    keyOut[0] = 0;
    int n = len(path);
    if (n < 2) {
        return false;
    }
    const char* s = path.s;

    bool sep0 = s[0] == '\\' || s[0] == '/';
    bool sep1 = s[1] == '\\' || s[1] == '/';
    if (sep0 && sep1) {
        // \\?\UNC\server\share\... or \\?\C:\... or \\server\share\...
        int start = 2;
        if (n >= 4 && (s[2] == '?' || s[2] == '.') && (s[3] == '\\' || s[3] == '/')) {
            if (s[2] == '.') {
                return false; // \\.\device
            }
            Str rest((char*)s + 4, n - 4);
            if (str::StartsWithI(rest, StrL("UNC\\")) || str::StartsWithI(rest, StrL("UNC/"))) {
                // skip "UNC\"
                start = 4 + 4;
            } else {
                // \\?\C:\... → treat rest as the real path
                return GetNonFixedDriveKey(rest, keyOut, keyCap);
            }
        }
        // Parse \\server\share from s[start..]
        if (start >= n) {
            return false;
        }
        int i = start;
        while (i < n && s[i] != '\\' && s[i] != '/') {
            i++;
        }
        if (i >= n || i == start) {
            return false; // no server or no share
        }
        int shareStart = i + 1;
        int j = shareStart;
        while (j < n && s[j] != '\\' && s[j] != '/') {
            j++;
        }
        if (j == shareStart) {
            return false;
        }
        // key = "\\server\share" (normalize seps to '\')
        int need = 2 + (i - start) + 1 + (j - shareStart) + 1;
        if (need > keyCap) {
            return false;
        }
        int p = 0;
        keyOut[p++] = '\\';
        keyOut[p++] = '\\';
        for (int k = start; k < i; k++) {
            keyOut[p++] = s[k];
        }
        keyOut[p++] = '\\';
        for (int k = shareStart; k < j; k++) {
            keyOut[p++] = s[k];
        }
        keyOut[p] = 0;
        return true;
    }

    if (s[1] != ':') {
        return false; // relative
    }
    char drive = (char)toupper((u8)s[0]);
    if (drive < 'A' || drive > 'Z') {
        return false;
    }
    UINT type = GetCachedDriveType(drive);
    // Guard everything that is not a local fixed disk. DRIVE_NO_ROOT_DIR is a
    // disconnected mapping — still use the availability cache.
    if (type == DRIVE_FIXED || type == DRIVE_UNKNOWN) {
        return false;
    }
    keyOut[0] = drive;
    keyOut[1] = 0;
    return true;
}

// Caller holds gAttrsCacheMutex. Drops expired nodes while scanning.
static DriveAvailEntry* FindDriveAvailLocked(Str driveName, u64 now) {
    ReportDebugIf(!gAttrsCacheMutex.IsHeldByCurrentThread());
    DriveAvailEntry** pp = &gDriveAvailHead;
    while (*pp) {
        DriveAvailEntry* e = *pp;
        if (now - e->lastCheckMs > kDriveAvailTtlMs) {
            *pp = e->next;
            free(e);
            continue;
        }
        if (str::EqI(Str(e->driveName), driveName)) {
            return e;
        }
        pp = &e->next;
    }
    return nullptr;
}

// Caller holds gAttrsCacheMutex.
static void StoreDriveAvailLocked(Str driveName, bool isAvailable, u64 now) {
    ReportDebugIf(!gAttrsCacheMutex.IsHeldByCurrentThread());
    DriveAvailEntry* e = FindDriveAvailLocked(driveName, now);
    if (e) {
        e->isAvailable = isAvailable;
        e->lastCheckMs = now;
        return;
    }
    e = AllocStruct<DriveAvailEntry>();
    if (!e) {
        return;
    }
    str::BufSet(Str(e->driveName, dimof(e->driveName)), driveName);
    e->isAvailable = isAvailable;
    e->lastCheckMs = now;
    e->next = gDriveAvailHead;
    gDriveAvailHead = e;
}

// Probe the drive root ("X:\" or "\\server\share\") without holding the mutex.
static bool ProbeDriveRootAccessible(Str driveKey) {
    TempStr root;
    if (len(driveKey) == 1) {
        root = fmt("%c:\\", driveKey.s[0]);
    } else {
        root = str::JoinTemp(driveKey, StrL("\\"));
    }
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(CWStrTemp(root), GetFileExInfoStandard, &data)) {
        return true;
    }
    // a share whose root the user can't read is online: files below may be readable (#6398)
    return GetLastError() == ERROR_ACCESS_DENIED;
}

// Like GetFileAttributesExW(..., GetFileExInfoStandard, ...). Network paths
// share the same 1-hour path cache as GetCachedAttributes; unavailable
// non-fixed drives use a short drive-level availability cache.
bool GetCachedAttributesEx(Str path, WIN32_FILE_ATTRIBUTE_DATA* out) {
    if (out) {
        *out = {};
    }
    if (len(path) == 0 || !out) {
        return false;
    }
    LOG_UI_BLOCKING_OP("path::GetCachedAttributesEx '%s'", path);

    const bool network = IsOnNetworkDrive(path);

    char driveKeyBuf[128];
    const bool hasDriveKey = GetNonFixedDriveKey(path, driveKeyBuf, dimof(driveKeyBuf));
    Str driveKey = hasDriveKey ? Str(driveKeyBuf) : Str();

    // Non-fixed drive availability. Network paths check this first (before the
    // per-path attrs cache and GetFileAttributesEx): an offline share would
    // otherwise hang on every history/menu path. On cache miss for network we
    // probe the drive root once and remember the result for ~4 minutes.
    if (hasDriveKey) {
        const u64 now = GetTickCount64();
        bool needProbe = false;
        {
            AutoUnlockMutex lock(&gAttrsCacheMutex);
            DriveAvailEntry* e = FindDriveAvailLocked(driveKey, now);
            if (e) {
                if (!e->isAvailable) {
                    return false; // known offline — fail fast
                }
                // known available: continue to path cache / attribute query
            } else if (network) {
                needProbe = true;
            }
        }
        if (needProbe) {
            bool avail = ProbeDriveRootAccessible(driveKey);
            AutoUnlockMutex lock(&gAttrsCacheMutex);
            StoreDriveAvailLocked(driveKey, avail, GetTickCount64());
            if (!avail) {
                return false;
            }
        }
    }

    if (network) {
        const u64 now = GetTickCount64();
        bool ok = false;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        {
            AutoUnlockMutex lock(&gAttrsCacheMutex);
            if (LookupAttrsCache(path, now, &ok, &data)) {
                //      data.dwFileAttributes);
                if (ok) {
                    *out = data;
                }
                return ok;
            }
        }
    }

    WIN32_FILE_ATTRIBUTE_DATA data{};
    BOOL ok = GetFileAttributesExW(CWStrTemp(path), GetFileExInfoStandard, &data);
    if (!ok) {
        data = {};
    }

    if (ok) {
        if (hasDriveKey) {
            AutoUnlockMutex lock(&gAttrsCacheMutex);
            StoreDriveAvailLocked(driveKey, true, GetTickCount64());
        }
        if (network) {
            AutoUnlockMutex lock(&gAttrsCacheMutex);
            StoreAttrsCache(path, GetTickCount64(), true, data);
        }
        *out = data;
        return true;
    }

    // Attribute query failed. For non-network non-fixed drives (e.g. removable
    // with no media), learn availability after the first failure. Network was
    // already probed above on miss.
    if (hasDriveKey && !network) {
        const u64 now = GetTickCount64();
        bool needProbe = false;
        {
            AutoUnlockMutex lock(&gAttrsCacheMutex);
            DriveAvailEntry* e = FindDriveAvailLocked(driveKey, now);
            if (!e) {
                needProbe = true;
            }
        }
        if (needProbe) {
            bool avail = ProbeDriveRootAccessible(driveKey);
            AutoUnlockMutex lock(&gAttrsCacheMutex);
            StoreDriveAvailLocked(driveKey, avail, GetTickCount64());
        }
    }

    // failures aren't cached: a file created later must be found (#6398).
    // Offline shares already fail fast via the drive availability cache.
    return false;
}

// Like GetFileAttributesW: returns attributes or INVALID_FILE_ATTRIBUTES.
// On Windows, network-drive path results are cached for 1 hour (shared with
// GetCachedAttributesEx). Offline non-fixed drives (mapped/UNC/removable) are
// also remembered for ~4 minutes so later queries fail fast.
// Non-Windows: no cache (same as an uncached attribute query).
DWORD GetCachedAttributes(Str path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetCachedAttributesEx(path, &data)) {
        return INVALID_FILE_ATTRIBUTES;
    }
    return data.dwFileAttributes;
}

bool IsDirectory(Str path) {
    return GetType(path) == Type::Dir;
}

// Prefix needed by Win32 for paths >= MAX_PATH, e.g.
// C:\dir\x => \\?\C:\dir\x and \\server\share\x => \\?\UNC\server\share\x
static TempWStr LongPathTemp(WStr path) {
    WStr prefix = WStrL(L"\\\\?\\");
    if (len(path) < MAX_PATH || wstr::StartsWith(path.s, prefix)) {
        return path;
    }

    WStr uncStart = WStrL(L"\\\\");
    if (!wstr::StartsWith(path.s, uncStart)) {
        return str::JoinTemp(prefix, path);
    }
    WStr serverAndRest(path.s + len(uncStart), len(path) - len(uncStart));
    return str::JoinTemp(WStrL(L"\\\\?\\UNC\\"), serverAndRest);
}

static TempWStr NormalizeTemp(WStr path) {
    LOG_UI_BLOCKING_OP("path::NormalizeTemp '%s'", path);
    WCHAR* pathZ = CWStrTemp(path);
    // GetFullPathNameW is path-string math only (relative→absolute, collapse
    // . / ..). It does not require the path to exist and does not hit the
    // network for UNC/mapped paths the way GetLongPathNameW does.
    DWORD cch = GetFullPathNameW(pathZ, 0, nullptr, nullptr);
    if (!cch) {
        return str::DupTemp(path);
    }

    WCHAR* fullPathBuf = AllocArrayTemp<WCHAR>((int)cch);
    DWORD nChars = GetFullPathNameW(pathZ, cch, fullPathBuf, nullptr);
    TempWStr fullPath = WStr(fullPathBuf, (int)nChars);

    // GetLongPathNameW / GetShortPathNameW query the filesystem (each path
    // component) and are very slow on network drives when called on the UI
    // thread (open, tab switch, menu rebuild). Skip them for network paths —
    // absolute form from GetFullPathNameW is enough.
    if (PathIsNetworkPathW(fullPath.s) || PathIsNetworkPathW(pathZ)) {
        return LongPathTemp(fullPath);
    }

    TempWStr normPath = fullPath;
    cch = GetLongPathNameW(fullPath.s, nullptr, 0);
    if (cch > 0) {
        WCHAR* longBuf = AllocArrayTemp<WCHAR>((int)cch);
        DWORD nLong = GetLongPathNameW(fullPath.s, longBuf, cch);
        // 0 or a bigger size if the file was deleted or renamed since the size query
        if (nLong == 0 || nLong >= cch) {
            return LongPathTemp(fullPath);
        }
        normPath = WStr(longBuf, (int)nLong);
        if (cch <= MAX_PATH) {
            return normPath;
        }
    }

    cch = GetShortPathNameW(fullPath.s, nullptr, 0);
    if (cch && cch <= MAX_PATH) {
        WCHAR* shortBuf = AllocArrayTemp<WCHAR>((int)cch);
        DWORD nShort = GetShortPathNameW(fullPath.s, shortBuf, cch);
        if (nShort > 0 && nShort < cch) {
            return WStr(shortBuf, (int)nShort);
        }
    }
    return LongPathTemp(normPath);
}

// Absolute path form. Local drives also expand 8.3 names via GetLongPathNameW;
// network paths skip that (too slow on the UI thread) and only use GetFullPathNameW.
TempStr NormalizeTemp(Str path) {
    TempWStr s = ToWStrTemp(path);
    TempWStr ws = NormalizeTemp(s);
    return ToUtf8Temp(ws);
}

TempStr ShortPathTemp(Str path) {
    TempWStr pathW = ToWStrTemp(path);
    TempWStr normPath = NormalizeTemp(pathW);
    DWORD cch = GetShortPathNameW(normPath.s, nullptr, 0);
    if (!cch) {
        return ToUtf8Temp(normPath);
    }
    WCHAR* buf = AllocArrayTemp<WCHAR>((int)cch + 1);
    // on success the return value is the length without the NUL
    DWORD n = GetShortPathNameW(normPath.s, buf, cch);
    if (!n || n >= cch) {
        return ToUtf8Temp(normPath);
    }
    return ToUtf8Temp(WStr(buf, (int)n));
}

static bool IsSameFileHandleInformation(BY_HANDLE_FILE_INFORMATION& fi1, BY_HANDLE_FILE_INFORMATION fi2) {
    return fi1.dwVolumeSerialNumber == fi2.dwVolumeSerialNumber && fi1.nFileIndexLow == fi2.nFileIndexLow &&
           fi1.nFileIndexHigh == fi2.nFileIndexHigh && fi1.nFileSizeLow == fi2.nFileSizeLow &&
           fi1.nFileSizeHigh == fi2.nFileSizeHigh && fi1.dwFileAttributes == fi2.dwFileAttributes &&
           fi1.nNumberOfLinks == fi2.nNumberOfLinks && FileTimeEq(fi1.ftLastWriteTime, fi2.ftLastWriteTime) &&
           FileTimeEq(fi1.ftCreationTime, fi2.ftCreationTime);
}

bool IsSame(Str path1, Str path2) {
    if (str::IsNull(path1) || str::IsNull(path2)) {
        return false;
    }
    if (str::EqI(path1, path2)) {
        return true;
    }
    // Different file names are different files, without opening them: callers
    // compare one path to every open tab (#6669). Not when a name may be an 8.3
    // short name (FOO~1.PDF), which only the file system can match. A junction
    // changes the folder, not the name, so it still gets matched below; only a
    // hard link under another name is missed.
    TempStr base1 = GetBaseNameTemp(path1);
    TempStr base2 = GetBaseNameTemp(path2);
    bool mayBeShortName = str::Contains(base1, StrL("~")) || str::Contains(base2, StrL("~"));
    if (!mayBeShortName && !str::EqI(base1, base2)) {
        return false;
    }
    LOG_UI_BLOCKING_OP("path::IsSame '%s' and '%s'", path1, path2);

    WCHAR* path1W = CWStrTemp(path1);
    WCHAR* path2W = CWStrTemp(path2);
    bool isSame = false;
    bool needFallback = true;
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE h1 = CreateFileW(path1W, 0, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    HANDLE h2 = INVALID_HANDLE_VALUE;
    if (h1 != INVALID_HANDLE_VALUE) {
        h2 = CreateFileW(path2W, 0, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    }

    if (h1 != INVALID_HANDLE_VALUE && h2 != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION fi1, fi2;
        if (GetFileInformationByHandle(h1, &fi1) && GetFileInformationByHandle(h2, &fi2)) {
            isSame = IsSameFileHandleInformation(fi1, fi2);
            needFallback = false;
        }
    }

    if (h1 != INVALID_HANDLE_VALUE) {
        CloseHandle(h1);
    }
    if (h2 != INVALID_HANDLE_VALUE) {
        CloseHandle(h2);
    }

    if (!needFallback) {
        return isSame;
    }

    TempStr npath1 = NormalizeTemp(path1);
    TempStr npath2 = NormalizeTemp(path2);
    return npath1 && str::EqI(npath1, npath2);
}

bool HasVariableDriveLetter(Str path) {
    if (len(path) < 2 || path.s[1] != ':') {
        return false;
    }
    char root[] = R"(?:\)";
    root[0] = (char)toupper((u8)path.s[0]);
    if (root[0] < 'A' || 'Z' < root[0]) {
        return false;
    }

    uint driveType = GetDriveTypeA(root);
    switch (driveType) {
        case DRIVE_REMOVABLE:
        case DRIVE_CDROM:
        case DRIVE_NO_ROOT_DIR:
            return true;
    }
    return false;
}

// Drive-letter -> GetDriveTypeW cache. Mappings change rarely and
// IsOnNetworkDrive() / GetNonFixedDriveKey() run in front of every cached
// attribute query, so keep a short TTL rather than querying the drive each call.
constexpr u64 kDriveTypeCacheTtlMs = 60ull * 1000ull;
static Mutex gDriveTypeMutex;
static u64 gDriveTypeTick[26];
static UINT gDriveType[26];

// drive is an upper-case letter 'A'..'Z'
static UINT GetCachedDriveType(char drive) {
    int idx = drive - 'A';
    u64 now = GetTickCount64();
    {
        AutoUnlockMutex lock(&gDriveTypeMutex);
        u64 tick = gDriveTypeTick[idx];
        if (tick != 0 && (now - tick) <= kDriveTypeCacheTtlMs) {
            return gDriveType[idx];
        }
    }
    WCHAR root[] = LR"(?:\)";
    root[0] = (WCHAR)drive;
    // resolved locally from the mount point, unlike WNetGetConnection
    UINT type = GetDriveTypeW(root);
    AutoUnlockMutex lock(&gDriveTypeMutex);
    gDriveTypeTick[idx] = now;
    gDriveType[idx] = type;
    return type;
}

static bool IsNetworkDriveLetter(char drive) {
    return GetCachedDriveType(drive) == DRIVE_REMOTE;
}

// PathIsNetworkPathW() answers this for a drive-letter path by going through
// WNetGetConnection -> NetWkstaGetInfo, i.e. a synchronous RPC to the
// LanmanWorkstation service: ~0.3 ms per call on a mapped drive here, and it
// can block for seconds when the server behind a mapping is unreachable.
// Decide from the path shape (UNC is a pure string question) plus a cached
// GetDriveType (local) instead.
bool IsOnNetworkDrive(Str path) {
    int n = len(path);
    if (n < 2) {
        return false;
    }
    const char* s = path.s;
    bool sep0 = s[0] == '\\' || s[0] == '/';
    bool sep1 = s[1] == '\\' || s[1] == '/';
    if (sep0 && sep1) {
        // \\?\UNC\server\share is UNC; \\?\C:\... is a drive-letter path;
        // \\.\ names a device and is never a network path
        if (n >= 4 && (s[2] == '?' || s[2] == '.') && (s[3] == '\\' || s[3] == '/')) {
            if (s[2] == '.') {
                return false;
            }
            Str rest((char*)s + 4, n - 4);
            if (str::StartsWithI(rest, StrL("UNC\\")) || str::StartsWithI(rest, StrL("UNC/"))) {
                return true;
            }
            return IsOnNetworkDrive(rest);
        }
        return true; // \\server\share
    }
    if (s[1] != ':') {
        return false; // relative path
    }
    char drive = (char)toupper((u8)s[0]);
    if (drive < 'A' || drive > 'Z') {
        return false;
    }
    return IsNetworkDriveLetter(drive);
}

bool IsCloudPlaceholder(Str path) {
    DWORD attrs = GetCachedAttributes(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    const DWORD cloudBits =
        FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    return (attrs & cloudBits) != 0;
}

// For logs: what kind of storage a file is on, e.g. "remote NTFS" or
// "fixed NTFS cloud-placeholder". Slow saves / opens are usually explained by
// the drive, not by the document. Can be slow on a network drive: log only.
TempStr StorageInfoTemp(Str path) {
    LOG_UI_BLOCKING_OP("path::StorageInfoTemp '%s'", path);
    WCHAR fullPath[MAX_PATH]{};
    if (!GetFullPathNameW(CWStrTemp(path), dimof(fullPath), fullPath, nullptr)) {
        return str::DupTemp(StrL("unknown"));
    }
    WCHAR root[MAX_PATH]{};
    if (!GetVolumePathNameW(fullPath, root, dimof(root))) {
        return str::DupTemp(StrL("unknown"));
    }
    Str type = StrL("unknown");
    switch (GetDriveTypeW(root)) {
        case DRIVE_FIXED:
            type = StrL("fixed");
            break;
        case DRIVE_REMOTE:
            type = StrL("remote");
            break;
        case DRIVE_REMOVABLE:
            type = StrL("removable");
            break;
        case DRIVE_CDROM:
            type = StrL("cdrom");
            break;
        case DRIVE_RAMDISK:
            type = StrL("ramdisk");
            break;
    }
    WCHAR fsName[64]{};
    if (!GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fsName, dimof(fsName))) {
        fsName[0] = 0;
    }
    TempStr res = fmt("%s %s", type, WStr(fsName));
    if (IsCloudPlaceholder(path)) {
        res = str::JoinTemp(res, StrL(" cloud-placeholder"));
    }
    return res;
}

// True if this directory name is one used by OneNote / Outlook / IE to extract
// an attachment that the host still needs to rewrite or delete.
static bool IsEphemeralHostDirName(Str name) {
    static SeqStrings kNames = "OneNote\0Content.Outlook\0INetCache\0Temporary Internet Files\0";
    for (Str n = SeqStrFirst(kNames); len(n) > 0; n = SeqStrNext(n)) {
        if (str::EqI(n, name)) {
            return true;
        }
    }
    return str::StartsWithI(name, StrL("Microsoft.Office.OneNote"));
}

// Files extracted by OneNote, Outlook, and similar hosts into a cache folder.
// Opening those in place keeps a handle (or a directory watch) on the host's
// file, and the host then fails to sync with "denied access to the file"
// (issue #4705). Detection is by path component only; the file need not exist.
bool IsEphemeralHostFile(Str path) {
    if (len(path) == 0) {
        return false;
    }
    int start = 0;
    int nPath = len(path);
    for (int i = 0; i <= nPath; i++) {
        bool sep = (i == nPath) || IsSep(path.s[i]);
        if (!sep) {
            continue;
        }
        int n = i - start;
        if (n > 0 && IsEphemeralHostDirName(Str(path.s + start, n))) {
            return true;
        }
        start = i + 1;
    }
    return false;
}

// long form of an existing path: GetTempPath() can return an 8.3 short one
// (C:\Users\JOHNDO~1\AppData\Local\Temp)
static TempStr LongPathTemp(Str path) {
    WCHAR buf[MAX_PATH * 2];
    DWORD n = GetLongPathNameW(CWStrTemp(path), buf, dimof(buf));
    if (n == 0 || n >= dimof(buf)) {
        return str::DupTemp(path);
    }
    return ToUtf8Temp(WStr(buf, (int)n));
}

// Is path inside the user's temporary folder (%TEMP%)? Files there get deleted
// by whatever put them there, or by Disk Cleanup (#6437)
bool IsInTempDir(Str path) {
    if (len(path) == 0) {
        return false;
    }
    WCHAR dirW[MAX_PATH + 1];
    DWORD n = GetTempPathW(dimof(dirW), dirW);
    if (n == 0 || n > MAX_PATH) {
        return false;
    }
    TempStr dir = LongPathTemp(ToUtf8Temp(WStr(dirW, (int)n)));
    if (len(dir) > 0 && !IsSep(dir.s[len(dir) - 1])) {
        dir = str::JoinTemp(dir, StrL("\\"));
    }
    TempStr p = NormalizeTemp(path);
    // long form of the parent: GetLongPathName() fails for a file that doesn't
    // exist. Only 8.3 names (with a '~') have one; skipping the rest saves a
    // network round trip per file on a UNC path
    if (str::IndexOfChar(p, '~') >= 0) {
        p = path::JoinTemp(LongPathTemp(path::GetDirTemp(p)), path::GetBaseNameTemp(p));
    }
    return len(p) > len(dir) && str::StartsWithI(p, dir);
}

bool IsOnFixedDrive(Str path) {
    WCHAR* ws = CWStrTemp(path);
    if (PathIsNetworkPathW(ws)) {
        return false;
    }

    uint type;
    WCHAR root[MAX_PATH];
    if (GetVolumePathNameW(ws, root, dimof(root))) {
        type = GetDriveType(root);
    } else {
        type = GetDriveType(ws);
    }
    return DRIVE_FIXED == type;
}

// True if the volume behind `path` is reachable right now. Used when the user
// explicitly asks to drop deleted history entries: a present USB stick or
// mapped share with a missing file should be cleaned up, but an unplugged
// drive / offline share must not — we can't tell those files from deleted.
bool IsOnAvailableDrive(Str path) {
    if (len(path) == 0) {
        return false;
    }

    char keyBuf[128];
    if (GetNonFixedDriveKey(path, keyBuf, dimof(keyBuf))) {
        Str key(keyBuf);
        const u64 now = GetTickCount64();
        {
            AutoUnlockMutex lock(&gAttrsCacheMutex);
            DriveAvailEntry* e = FindDriveAvailLocked(key, now);
            if (e) {
                return e->isAvailable;
            }
        }
        bool avail = ProbeDriveRootAccessible(key);
        AutoUnlockMutex lock(&gAttrsCacheMutex);
        StoreDriveAvailLocked(key, avail, GetTickCount64());
        return avail;
    }

    WCHAR* ws = CWStrTemp(path);
    WCHAR root[MAX_PATH];
    if (GetVolumePathNameW(ws, root, dimof(root))) {
        return GetFileAttributesW(root) != INVALID_FILE_ATTRIBUTES;
    }

    int n = len(path);
    if (n >= 2 && path.s[1] == ':') {
        WCHAR driveRoot[] = L"X:\\";
        driveRoot[0] = (WCHAR)toupper((u8)path.s[0]);
        if (driveRoot[0] < L'A' || driveRoot[0] > L'Z') {
            return false;
        }
        UINT type = GetDriveTypeW(driveRoot);
        if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) {
            return false;
        }
        return GetFileAttributesW(driveRoot) != INVALID_FILE_ATTRIBUTES;
    }
    return false;
}

bool SupportsChangeNotifications(Str pathA) {
    WCHAR* path = CWStrTemp(pathA);
    if (PathIsNetworkPathW(path)) {
        return false;
    }

    WCHAR root[MAX_PATH];
    if (!GetVolumePathNameW(path, root, dimof(root))) {
        return false;
    }

    WCHAR fsName[MAX_PATH];
    if (!GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fsName, dimof(fsName))) {
        return false;
    }
    return wstr::EqI(fsName, WStrL(L"NTFS")) || wstr::EqI(fsName, WStrL(L"ReFS"));
}

bool IsAbsolute(Str path) {
    return !PathIsRelativeW(CWStrTemp(path));
}

TempStr GetNonVirtualTemp(Str virtualPath) {
    LOG_UI_BLOCKING_OP("path::GetNonVirtualTemp '%s'", virtualPath);
    HANDLE hFile = CreateFileW(CWStrTemp(virtualPath), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return virtualPath;
    }

    WCHAR buf[MAX_PATH * 4];
    WCHAR* realPath = buf;
    DWORD ret = GetFinalPathNameByHandleW(hFile, realPath, dimof(buf), FILE_NAME_NORMALIZED);
    // too small: ret is the size needed, including the NUL
    if (ret >= dimof(buf)) {
        DWORD cch = ret;
        realPath = AllocArrayTemp<WCHAR>((int)cch);
        ret = realPath ? GetFinalPathNameByHandleW(hFile, realPath, cch, FILE_NAME_NORMALIZED) : 0;
        if (ret >= cch) {
            ret = 0;
        }
    }

    CloseHandle(hFile);
    if (ret == 0) {
        return virtualPath;
    }

    // \\?\UNC\server\share => \\server\share, \\?\C:\dir => C:\dir
    TempStr res = ToUtf8Temp(WStr(realPath, (int)ret));
    Str uncPrefix = StrL("\\\\?\\UNC\\");
    if (str::StartsWithI(res, uncPrefix)) {
        return str::JoinTemp(StrL("\\\\"), Str(res.s + len(uncPrefix), len(res) - len(uncPrefix)));
    }
    str::TrimPrefix(res, StrL("\\\\?\\"));
    return res;
}

#endif

} // namespace path

namespace file {

Str ReadFile(Str path) {
    return ReadFileWithArena(path, nullptr);
}

bool StartsWith(Str path, Str s) {
    u8* buf = AllocArrayTemp<u8>(s.len);
    if (!buf) {
        return false;
    }
    if (ReadN(path, buf, s.len) != s.len) {
        return false;
    }
    return MemEq(buf, s.s, s.len);
}

#if !OS_WIN
int ReadN(Str path, u8* buf, size_t toRead) {
    FILE* fp = OpenFILE(path);
    if (!fp) {
        return -1;
    }
    AutoCall closeFile(fclose, fp);
    ZeroMemory(buf, toRead);
    size_t nRead = fread((void*)buf, 1, toRead, fp);
    if (nRead == 0 && ferror(fp)) {
        return -1;
    }
    return (int)nRead;
}

Str ReadFileWithArena(Str filePath, Arena* a) {
    LOG_UI_BLOCKING_OP("file::ReadFileWithArena '%s'", filePath);
    char* d = nullptr;
    int res;
    int size = 0;
    FILE* fp = OpenFILE(filePath);
    if (!fp) {
        return {};
    }
    AutoCall closeFile(fclose, fp);
    res = fseek(fp, 0, SEEK_END);
    if (res != 0) {
        return {};
    }
    long fileSize = ftell(fp);
    size_t nRead = 0;
    if (fileSize < 0 || fileSize > INT_MAX - kZeroPaddingCount) {
        goto Error;
    }
    size = (int)fileSize;
    d = AllocArray<char>(a, size + kZeroPaddingCount);
    if (!d) {
        goto Error;
    }
    res = fseek(fp, 0, SEEK_SET);
    if (res != 0) {
        goto Error;
    }

    nRead = fread((void*)d, 1, size, fp);
    if (nRead != (size_t)size) {
        int err = ferror(fp);
        int isEof = feof(fp);
        logf("ReadFileWithArena: fread() failed, path: '%s', size: %d, nRead: %d, err: %d, isEof: %d\n", filePath,
             (int)size, (int)nRead, err, isEof);
        ReportIf(!(isEof || (err != 0)));
        goto Error;
    }

    return Str(d, size);
Error:
    Free(a, (void*)d);
    return {};
}
#endif

#if OS_WIN

FILE* OpenFILE(Str path) {
    ReportIf(len(path) == 0);
    if (len(path) == 0) {
        return nullptr;
    }
    return _wfopen(CWStrTemp(path), L"rb");
}

bool GetReadStamp(FILE* f, ReadStamp& stamp) {
    HANDLE h = (HANDLE)_get_osfhandle(_fileno(f));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }
    stamp.size = (i64)(((u64)info.nFileSizeHigh << 32) | info.nFileSizeLow);
    stamp.mtime = FileTimeToU64(info.ftLastWriteTime);
    stamp.device = info.dwVolumeSerialNumber;
    stamp.id = ((u64)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    return stamp.size >= 0;
}

bool WriteFile(Str path, Str d) {
    const void* data = (const void*)d.s;
    size_t dataLen = (size_t)d.len;
    HANDLE fh = CreateFileW(CWStrTemp(path), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    if (INVALID_HANDLE_VALUE == fh) {
        // keep GetLastError for callers; also log for diagnostics (installer upgrades)
        DWORD err = GetLastError();
        logf("file::WriteFile: CreateFileW failed for '%s' lastError=%u\n", path, err);
        SetLastError(err);
        return false;
    }
    AutoCloseHandle h(fh);

    DWORD size = 0;
    BOOL ok = ::WriteFile(h, data, (DWORD)dataLen, &size, nullptr);
    if (!ok || dataLen != (size_t)size) {
        DWORD err = GetLastError();
        logf("file::WriteFile: WriteFile failed for '%s' ok=%d wrote=%u want=%zu lastError=%u\n", path, (int)ok, size,
             dataLen, err);
        SetLastError(err);
        return false;
    }
    return true;
}

static FileHandle OpenReadOnly(Str path) {
    return CreateFileW(CWStrTemp(path), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                       nullptr);
}

void Close(FileHandle h) {
    if (h != kInvalidFileHandle && h != nullptr) {
        CloseHandle(h);
    }
}

// Reads up to toRead bytes from the front of the file, zero-filling the rest of
// buf. Returns the number of bytes read or -1 on failure.
//
// Goes to CreateFileW directly instead of the portable fopen()/fread() version:
// the CRT allocates a FILE and its buffer, takes the lowio handle-table lock and
// copies through that buffer before calling CreateFileW anyway. This runs once
// per page when opening an image directory, so that overhead is worth skipping.
// share flags match what the CRT's "rb" mode uses, plus DELETE so we don't
// block someone else from replacing the file while we read it
static HANDLE OpenForSequentialRead(Str path) {
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    DWORD flags = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN;
    return CreateFileW(CWStrTemp(path), GENERIC_READ, share, nullptr, OPEN_EXISTING, flags, nullptr);
}

int ReadN(Str path, u8* buf, size_t toRead) {
    ReportIf(len(path) == 0);
    if (len(path) == 0 || !buf || toRead > (size_t)UINT32_MAX) {
        return -1;
    }
    HANDLE h = OpenForSequentialRead(path);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    AutoCloseHandle hf(h);
    ZeroMemory(buf, toRead);
    DWORD nRead = 0;
    // a short read at end of file is not an error, same as fread()
    if (!::ReadFile(h, buf, (DWORD)toRead, &nRead, nullptr)) {
        return -1;
    }
    return (int)nRead;
}

static i64 GetSizeFromHandle(FileHandle h) {
    if (h == nullptr || h == kInvalidFileHandle) {
        return -1;
    }
    LARGE_INTEGER size{};
    BOOL ok = GetFileSizeEx(h, &size);
    if (!ok) {
        return -1;
    }
    return size.QuadPart;
}

// Reads the whole file into memory allocated from a (heap if a is nullptr),
// followed by kZeroPaddingCount zero bytes so the result is also a valid
// NUL-terminated char* / WCHAR*.
//
// Skips the CRT for the same reason ReadN() does, plus two wins that matter
// more here because this is used for whole (potentially large) files:
//  - the portable version sizes the file with fseek(END)/ftell(), which is a
//    32-bit long on Windows, so it can't read files >= 2GB at all
//  - we allocate without zeroing: the buffer is immediately overwritten with
//    file data, so pre-zeroing it is a second full-size memset per file
Str ReadFileWithArena(Str filePath, Arena* a) {
    ReportIf(len(filePath) == 0);
    if (len(filePath) == 0) {
        return {};
    }
    LOG_UI_BLOCKING_OP("file::ReadFileWithArena '%s'", filePath);
    HANDLE h = OpenForSequentialRead(filePath);
    if (h == INVALID_HANDLE_VALUE) {
        return {};
    }
    AutoCloseHandle hf(h);

    i64 fileSize = GetSizeFromHandle(h);
    if (fileSize < 0 || fileSize > (i64)(INT_MAX - kZeroPaddingCount)) {
        return {};
    }
    int size = (int)fileSize;
    char* d = (char*)Alloc(a, (size_t)size + kZeroPaddingCount);
    if (!d) {
        return {};
    }
    memset(d + size, 0, kZeroPaddingCount);

    int nTotal = 0;
    while (nTotal < size) {
        DWORD nRead = 0;
        // ::ReadFile is allowed to return less than asked for; loop until done
        if (!::ReadFile(h, d + nTotal, (DWORD)(size - nTotal), &nRead, nullptr)) {
            DWORD err = GetLastError();
            logf("ReadFileWithArena: ReadFile() failed, path: '%s', size: %d, nRead: %d, lastError: %u\n", filePath,
                 size, nTotal, err);
            Free(a, (void*)d);
            return {};
        }
        if (nRead == 0) {
            // unexpected end of file (someone truncated it while we were reading)
            logf("ReadFileWithArena: unexpected eof, path: '%s', size: %d, nRead: %d\n", filePath, size, nTotal);
            Free(a, (void*)d);
            return {};
        }
        nTotal += (int)nRead;
    }
    return Str(d, size);
}

// GetCachedAttributes: network paths cached 1hr (avoids UI-thread stalls in
// menu/toolbar rebuild -> CanViewExternally -> file::Exists).
bool Exists(Str path) {
    return path::GetType(path) == path::Type::File;
}

// Maps the whole file at path into memory as a read-only view backed by the
// OS file cache. Unlike ReadFile() this doesn't commit private memory for the
// file content: pages are faulted in from disk on first access and can be
// discarded by the OS under memory pressure. Caveats: the file stays locked
// against writers for the lifetime of the mapping, and if the backing file
// becomes unreadable while mapped (e.g. a network drive disconnects),
// touching a mapped page raises EXCEPTION_IN_PAGE_ERROR instead of returning
// an error, so avoid mapping files on unreliable media.
bool MemoryMap(Str path, Mapping* res) {
    HANDLE hFile = OpenReadOnly(path);
    if (hFile == kInvalidFileHandle) {
        return false;
    }
    i64 size = GetSizeFromHandle(hFile);
    if (size <= 0) {
        CloseHandle(hFile);
        return false;
    }
    HANDLE hMapping = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!hMapping) {
        CloseHandle(hFile);
        return false;
    }
    // mapping the full file can fail in 32-bit builds for files larger than
    // the available address space
    void* data = MapViewOfFile(hMapping, FILE_MAP_READ, 0, 0, 0);
    if (!data) {
        CloseHandle(hMapping);
        CloseHandle(hFile);
        return false;
    }
    res->data = (u8*)data;
    res->size = size;
    res->hFile = hFile;
    res->hMapping = hMapping;
    return true;
}

void MemoryUnmap(Mapping* m) {
    if (m->data) {
        UnmapViewOfFile(m->data);
    }
    if (m->hMapping) {
        CloseHandle(m->hMapping);
    }
    if (m->hFile != kInvalidFileHandle && m->hFile != nullptr) {
        CloseHandle(m->hFile);
    }
    *m = {};
}

static bool GetInfo(Str path, WIN32_FILE_ATTRIBUTE_DATA& fileInfo) {
    return path::GetCachedAttributesEx(path, &fileInfo);
}

i64 GetSize(Str path) {
    ReportIf(len(path) == 0);
    if (len(path) == 0) {
        return -1;
    }
    WIN32_FILE_ATTRIBUTE_DATA fileInfo{};
    if (!GetInfo(path, fileInfo)) {
        // Cache can fail (e.g. "drive offline" short-circuit or a cached
        // negative attrs result). Probe directly and recover when the path is fine.
        WIN32_FILE_ATTRIBUTE_DATA direct{};
        BOOL ok = GetFileAttributesExW(CWStrTemp(path), GetFileExInfoStandard, &direct);
        if (!ok || (direct.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            return -1;
        }
        u64 sz = ((u64)direct.nFileSizeHigh << 32) | (u64)direct.nFileSizeLow;
        return (i64)sz;
    }
    if (fileInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        return -1;
    }
    LARGE_INTEGER size;
    size.HighPart = (LONG)fileInfo.nFileSizeHigh;
    size.LowPart = fileInfo.nFileSizeLow;
    return size.QuadPart;
}

bool Delete(Str filePath) {
    if (len(filePath) == 0) {
        return false;
    }
    BOOL ok = DeleteFileW(CWStrTemp(filePath));
    ok |= (GetLastError() == ERROR_FILE_NOT_FOUND);
    if (!ok) {
        LogLastError();
        return false;
    }
    return true;
}

bool DeleteFileToTrash(Str path) {
    // SHFileOperation pumps messages. A temp-arena path is wiped when that
    // pumps a frame, and the shell then reports the file as missing.
    WStr pathW = ToWStr(path);
    int n = len(pathW) + 2;
    WCHAR* buf = AllocArray<WCHAR>(nullptr, n);
    if (buf && pathW.s && len(pathW) > 0) {
        memcpy(buf, pathW.s, (size_t)len(pathW) * sizeof(WCHAR));
    }
    wstr::Free(pathW);
    if (!buf) {
        return false;
    }
    FILEOP_FLAGS flags = FOF_NO_UI | FOF_ALLOWUNDO;
    uint op = FO_DELETE;
    SHFILEOPSTRUCTW shfo = {nullptr, op, buf, nullptr, flags, FALSE, nullptr, nullptr};
    int res = SHFileOperationW(&shfo);
    Free(nullptr, buf);
    return res == 0;
}

bool Copy(Str dst, Str src, bool dontOverwrite) {
    BOOL ok = CopyFileW(CWStrTemp(src), CWStrTemp(dst), (BOOL)dontOverwrite);
    if (!ok) {
        LogLastError();
        return false;
    }
    return true;
}

static DWORD CALLBACK CopyProgressRoutine(LARGE_INTEGER TotalFileSize, LARGE_INTEGER TotalBytesTransferred,
                                          LARGE_INTEGER /*StreamSize*/, LARGE_INTEGER /*StreamBytesTransferred*/,
                                          DWORD /*dwStreamNumber*/, DWORD /*dwCallbackReason*/, HANDLE /*hSourceFile*/,
                                          HANDLE /*hDestinationFile*/, LPVOID lpData) {
    const auto* cb = (const CopyProgressCb*)lpData;
    CopyProgress p;
    p.bytesCopied = TotalBytesTransferred.QuadPart;
    p.bytesTotal = TotalFileSize.QuadPart;
    cb->Call(&p);
    return PROGRESS_CONTINUE;
}

bool Copy(Str dst, Str src, bool dontOverwrite, const CopyProgressCb& cbProgress) {
    if (!cbProgress.IsValid()) {
        return Copy(dst, src, dontOverwrite);
    }
    BOOL cancel = FALSE;
    DWORD flags = dontOverwrite ? COPY_FILE_FAIL_IF_EXISTS : 0;
    BOOL ok = CopyFileExW(CWStrTemp(src), CWStrTemp(dst), CopyProgressRoutine, (LPVOID)&cbProgress, &cancel, flags);
    if (!ok) {
        LogLastError();
        return false;
    }
    return true;
}

bool SetAccessTime(Str path, FILETIME accessTime) {
    AutoCloseHandle h(CreateFileW(CWStrTemp(path), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, 0, nullptr));
    if (!h.IsValid()) {
        return false;
    }
    return SetFileTime(h, nullptr, &accessTime, nullptr);
}

FILETIME GetModificationTime(Str filePath) {
    FILETIME lastMod{};
    WIN32_FILE_ATTRIBUTE_DATA fileInfo;
    if (GetInfo(filePath, fileInfo)) {
        lastMod = fileInfo.ftLastWriteTime;
    }
    return lastMod;
}

DWORD GetAttributes(Str path) {
    return path::GetCachedAttributes(path);
}

bool SetAttributes(Str path, DWORD attrs) {
    return SetFileAttributesW(CWStrTemp(path), attrs);
}

bool SetModificationTime(Str path, FILETIME lastMod) {
    AutoCloseHandle h(CreateFileW(CWStrTemp(path), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, 0, nullptr));
    if (!h.IsValid()) {
        return false;
    }
    return SetFileTime(h, nullptr, nullptr, &lastMod);
}

int GetZoneIdentifier(Str filePath) {
    TempStr path = str::JoinTemp(filePath, StrL(":Zone.Identifier"));
    return (int)GetPrivateProfileIntW(L"ZoneTransfer", L"ZoneId", URLZONE_INVALID, CWStrTemp(path));
}

bool SetZoneIdentifier(Str filePath, int zoneId) {
    TempStr path = str::JoinTemp(filePath, StrL(":Zone.Identifier"));
    TempStr id = fmt("%d", zoneId);
    return WritePrivateProfileStringW(L"ZoneTransfer", L"ZoneId", CWStrTemp(id), CWStrTemp(path));
}

bool DeleteZoneIdentifier(Str filePath) {
    LOG_UI_BLOCKING_OP("file::DeleteZoneIdentifier '%s'", filePath);
    TempStr path = str::JoinTemp(filePath, StrL(":Zone.Identifier"));
    if (DeleteFileW(CWStrTemp(path))) {
        return true;
    }
    DWORD err = GetLastError();
    // no stream, or a file system without streams (a NAS share answers
    // ERROR_INVALID_NAME): nothing to delete, nothing worth a log line
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_INVALID_NAME) {
        return true;
    }
    LogLastError(err);
    return false;
}

bool Rename(Str newPath, Str oldPath) {
    if (len(newPath) == 0 || len(oldPath) == 0) {
        return false;
    }
    BOOL ok = MoveFileW(CWStrTemp(oldPath), CWStrTemp(newPath));
    if (!ok) {
        DWORD err = GetLastError();
        logf("file::Rename: MoveFileW failed old='%s' new='%s' lastError=%u\n", oldPath, newPath, err);
        LogLastError(err);
        return false;
    }
    return true;
}

// Like Rename() but overwrites newPath if it exists, and doesn't return until
// the rename is on disk. Used to publish a file written to a temp path.
bool RenameReplace(Str newPath, Str oldPath) {
    if (len(newPath) == 0 || len(oldPath) == 0) {
        return false;
    }
    DWORD flags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
    return MoveFileExW(CWStrTemp(oldPath), CWStrTemp(newPath), flags) != 0;
}

// Write a sibling temporary file, then rename it over path: a crash or a full
// disk mid-write leaves the previous file intact. Deliberately no
// FlushFileBuffers / MOVEFILE_WRITE_THROUGH: they wait until the data is on the
// disk, and caches don't need to survive a power cut right after they were
// written. The rename itself waits until other programs that have path open
// (indexer, sync tool, antivirus) let go of it: 11 s on a user's laptop, #6651.
// So settings, saved from the UI thread often, are not written with this.
bool WriteFileAtomic(Str path, Str data) {
    if (len(path) == 0) {
        return false;
    }
    LOG_UI_BLOCKING_OP("file::WriteFileAtomic '%s'", path);
    u64 t0 = GetTickCount64();
    TempStr dir = path::GetDirTemp(path);
    WCHAR tempPathW[MAX_PATH]{};
    if (!GetTempFileNameW(len(dir) ? CWStrTemp(dir) : L".", L"tmp", 0, tempPathW)) {
        return false;
    }
    Str tempPath = ToUtf8Temp(tempPathW);
    u64 t1 = GetTickCount64();
    bool ok = false;
    u64 t2 = t1;
    {
        HANDLE h = CreateFileW(tempPathW, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            ok = WriteAll(h, data);
            t2 = GetTickCount64();
            ok = CloseHandle(h) && ok;
        }
    }
    u64 t3 = GetTickCount64();
    // not RenameReplace: its MOVEFILE_WRITE_THROUGH waits for the disk
    ok = ok && MoveFileExW(tempPathW, CWStrTemp(path), MOVEFILE_REPLACE_EXISTING);
    u64 t4 = GetTickCount64();
    // which step is slow when a save stalls (antivirus scans on close, ...)
    if (t4 - t0 > 500) {
        logf("WriteFileAtomic: %d ms for %d bytes: temp name %d, write %d, close %d, rename %d ms\n", (int)(t4 - t0),
             len(data), (int)(t1 - t0), (int)(t2 - t1), (int)(t3 - t2), (int)(t4 - t3));
    }
    if (ok) {
        return true;
    }
    Delete(tempPath);
    return false;
}

bool OverwriteAtomicRetry(Str dst, Str src, int retryCount, int retrySleepMs) {
    if (len(dst) == 0 || len(src) == 0) {
        return false;
    }

    TempStr dstDir = path::GetDirTemp(dst);
    TempStr dstName = path::GetBaseNameTemp(dst);
    WCHAR* dstDirW = CWStrTemp(dstDir);
    WCHAR* prefixW = CWStrTemp(dstName);
    WCHAR prefix[4] = L"tmp";
    int prefixLen = (int)wcslen(prefixW);
    prefixLen = std::min(prefixLen, 3);
    for (int i = 0; i < prefixLen; i++) {
        prefix[i] = prefixW[i];
    }
    if (prefixLen > 0) {
        prefix[prefixLen] = 0;
    }

    WCHAR tempPathW[MAX_PATH]{};
    if (!GetTempFileNameW(dstDirW, prefix, 0, tempPathW)) {
        LogLastError();
        return false;
    }

    TempStr tempPath = ToUtf8Temp(tempPathW);
    if (!Copy(tempPath, src, false)) {
        Delete(tempPath);
        return false;
    }

    retryCount = std::max(retryCount, 1);
    for (int i = 0; i < retryCount; i++) {
        BOOL ok = MoveFileExW(CWStrTemp(tempPath), CWStrTemp(dst), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (ok) {
            return true;
        }
        if (i + 1 < retryCount && retrySleepMs > 0) {
            Sleep((DWORD)retrySleepMs);
        }
    }

    LogLastError();
    Delete(tempPath);
    return false;
}

FileHandle OpenReadWrite(Str path, bool createIfMissing) {
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    DWORD disposition = createIfMissing ? OPEN_ALWAYS : OPEN_EXISTING;
    return CreateFileW(CWStrTemp(path), GENERIC_READ | GENERIC_WRITE, share, nullptr, disposition,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}

i64 SeekEnd(FileHandle h) {
    LARGE_INTEGER zero = {};
    LARGE_INTEGER pos = {};
    if (!SetFilePointerEx(h, zero, &pos, FILE_END)) {
        return -1;
    }
    return pos.QuadPart;
}

bool WriteAll(FileHandle h, Str data) {
    int written = 0;
    while (written < data.len) {
        DWORD n = 0;
        if (!::WriteFile(h, data.s + written, (DWORD)(data.len - written), &n, nullptr) || n == 0) {
            return false;
        }
        written += (int)n;
    }
    return true;
}

#endif

bool ReadStampMatchesPath(Str path, const ReadStamp& stamp) {
    FILE* f = OpenFILE(path);
    if (!f) {
        return false;
    }
    ReadStamp current;
    bool matches = GetReadStamp(f, current) && current == stamp;
    fclose(f);
    return matches;
}

} // namespace file

namespace dir {

// errOut (optional) gets the OS error when creation fails, so callers can log why.
// 0 there means the create itself reported success but the directory wasn't there
// afterwards.
bool CreateForFile(Str path, int* errOut) {
    TempStr dir = path::GetDirTemp(path);
    return CreateAll(dir, errOut);
}

#if OS_WIN

bool Exists(WStr dir) {
    return Exists(ToUtf8Temp(dir));
}

bool Exists(Str dir) {
    return path::IsDirectory(dir);
}

bool Create(Str dir) {
    BOOL ok = CreateDirectoryW(CWStrTemp(dir), nullptr);
    if (ok) {
        return true;
    }
    return ERROR_ALREADY_EXISTS == GetLastError() && Exists(dir);
}

// Create dir and all missing parents (like mkdir -p). Uses SHCreateDirectoryExW
// so intermediates are created in one call instead of recursive CreateDirectory.
bool CreateAll(Str dir, int* errOut) {
    if (errOut) {
        *errOut = 0;
    }
    if (len(dir) == 0) {
        return false;
    }
    if (Exists(dir)) {
        return true;
    }
    int err = SHCreateDirectoryExW(nullptr, CWStrTemp(dir), nullptr);
    if (errOut) {
        *errOut = err;
    }
    // ALREADY_EXISTS / FILE_EXISTS can mean a file is in the way; require a directory.
    // A false here with err == ERROR_SUCCESS means the create reported success but the
    // directory was gone by the time we looked (e.g. removed by another thread).
    if (err == ERROR_SUCCESS || err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS) {
        return Exists(dir);
    }
    return false;
}

// Plain Win32 recursive delete. SHFileOperation is not safe to call from two
// threads at once: both block forever in the shell's jump-list update.
static bool DeleteDirContents(Str dir) {
    WIN32_FIND_DATAW fd{};
    TempStr pattern = path::JoinTemp(dir, StrL("*"));
    HANDLE h = FindFirstFileExW(CWStrTemp(pattern), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    bool ok = true;
    do {
        WStr name = WStr(fd.cFileName);
        if (wstr::Eq(name, WStrL(L".")) || wstr::Eq(name, WStrL(L".."))) {
            continue;
        }
        TempStr path = path::JoinTemp(dir, ToUtf8Temp(name));
        bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool isLink = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) {
            SetFileAttributesW(CWStrTemp(path), FILE_ATTRIBUTE_NORMAL);
        }
        // a junction or symlink is removed as an entry, never followed
        if (isDir && !isLink && !DeleteDirContents(path)) {
            ok = false;
        }
        BOOL removed = isDir ? RemoveDirectoryW(CWStrTemp(path)) : DeleteFileW(CWStrTemp(path));
        if (!removed) {
            ok = false;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

bool RemoveAll(Str dir) {
    if (!Exists(dir)) {
        return false;
    }
    bool ok = DeleteDirContents(dir);
    SetFileAttributesW(CWStrTemp(dir), FILE_ATTRIBUTE_NORMAL);
    return RemoveDirectoryW(CWStrTemp(dir)) && ok;
}

// Delete everything inside dir but keep dir itself, so code that races with us
// still finds the directory there (see SaveThumbnail / dir::CreateAll).
bool Empty(Str dir) {
    if (!Exists(dir)) {
        return false;
    }
    return DeleteDirContents(dir);
}

bool HasWriteAccess(Str dir) {
    if (len(dir) == 0) {
        return false;
    }
    TempStr path = path::JoinTemp(dir, StrL("__sumatra_write_test__.tmp"));
    HANDLE h = CreateFileW(CWStrTemp(path), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(h);
    return true;
}

#endif

} // namespace dir

bool FileSystemEntryExists(Str s) {
    return path::GetType(s) != path::Type::None;
}

#if OS_WIN

// the user's Downloads folder, where web browsers save files by default
TempStr GetDownloadsDirTemp() {
    PWSTR pathW = nullptr;
    TempStr res;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &pathW)) && pathW) {
        res = ToUtf8Temp(pathW);
    }
    CoTaskMemFree(pathW);
    return res;
}

// %USERPROFILE%, as Node / Rust tools resolve ~; the profile folder when unset
TempStr GetHomeDirTemp() {
    WCHAR buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return ToUtf8Temp(WStr(buf, (int)n));
    }

    WCHAR drive[MAX_PATH];
    WCHAR path[MAX_PATH];
    DWORD driveLen = GetEnvironmentVariableW(L"HOMEDRIVE", drive, MAX_PATH);
    DWORD pathLen = GetEnvironmentVariableW(L"HOMEPATH", path, MAX_PATH);
    if (driveLen > 0 && driveLen < MAX_PATH && pathLen > 0 && pathLen < MAX_PATH) {
        WCHAR combined[MAX_PATH * 2];
        int pos = 0;
        for (DWORD i = 0; i < driveLen && pos < MAX_PATH * 2 - 1; i++) {
            combined[pos++] = drive[i];
        }
        for (DWORD i = 0; i < pathLen && pos < MAX_PATH * 2 - 1; i++) {
            combined[pos++] = path[i];
        }
        combined[pos] = 0;
        return ToUtf8Temp(WStr(combined, pos));
    }

    PWSTR pathW = nullptr;
    TempStr res;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &pathW)) && pathW) {
        res = ToUtf8Temp(pathW);
    }
    CoTaskMemFree(pathW);
    return res;
}

#endif
