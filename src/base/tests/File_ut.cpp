/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/File.h"
#include "base/FileWatcher.h"
#include "base/Win.h"

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

// the user's home: an existing directory wherever there is one
static void HomeDirTest() {
#if !OS_WASM
    TempStr home = GetHomeDirTemp();
    utassert(len(home) > 0);
    utassert(dir::Exists(home));
#endif
}

// FindExeInPathEnvTemp searches only absolute %PATH% directories, never the
// current directory, where a document's folder could plant an exe
// (GHSA-3w4j-f76f-p29f)
static void FindExeInPathEnvTest() {
#if OS_WIN
    TempStr root = path::JoinTemp(GetTempDirTemp(), fmt("sumut-find-exe-%u", (unsigned)GetCurrentProcessId()));
    TempStr cwdDir = path::JoinTemp(root, StrL("cwd"));
    TempStr binDir = path::JoinTemp(root, StrL("bin"));
    utassert(dir::CreateAll(cwdDir) && dir::CreateAll(binDir));
    Str exeName = StrL("sumatra-ut-planted.exe");
    utassert(file::WriteFile(path::JoinTemp(cwdDir, exeName), StrL("x")));
    // a directory with the exe's name is not the exe
    utassert(dir::CreateAll(path::JoinTemp(cwdDir, StrL("sub"), exeName)));

    WCHAR prevCwd[MAX_PATH * 2];
    DWORD nCwd = GetCurrentDirectoryW(dimof(prevCwd), prevCwd);
    utassert(nCwd > 0 && nCwd < dimof(prevCwd));
    DWORD nPath = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    WCHAR* prevPath = AllocArrayTemp<WCHAR>((int)nPath + 1);
    GetEnvironmentVariableW(L"PATH", prevPath, nPath);
    utassert(SetCurrentDirectoryW(CWStrTemp(cwdDir)));

    // drive-relative "C:sub" is the current directory of drive C
    TempStr driveRel = fmt("%c:sub", cwdDir.s[0]);
    TempStr relOnly = fmt(".;;sub;%s;\\;%s", driveRel, StrL(" . "));
    SetEnvironmentVariableW(L"PATH", CWStrTemp(relOnly));
    utassert(len(FindExeInPathEnvTemp(exeName)) == 0);

    // not found in bin yet; once there, that copy (quoted entry too)
    TempStr withBin = fmt(".;sub;\"%s\"", binDir);
    SetEnvironmentVariableW(L"PATH", CWStrTemp(withBin));
    utassert(len(FindExeInPathEnvTemp(exeName)) == 0);
    TempStr binExe = path::JoinTemp(binDir, exeName);
    utassert(file::WriteFile(binExe, StrL("x")));
    utassert(str::EqI(FindExeInPathEnvTemp(exeName), binExe));

    SetEnvironmentVariableW(L"PATH", prevPath);
    SetCurrentDirectoryW(prevCwd);
    dir::RemoveAll(root);
#endif
}

void FileUtilTest() {
    HomeDirTest();
    FindExeInPathEnvTest();
    FILETIME epoch = FileTimeFromU64(kFileTimeUnixEpoch);
    FILETIME oneSecond = FileTimeFromU64(kFileTimeUnixEpoch + kFileTimeTicksPerSec);
    utassert(FileTimeToU64(epoch) == kFileTimeUnixEpoch);
    utassert(FileTimeDiffInSecs(oneSecond, epoch) == 1);
    utassert(FileTimeDiffInSecs(epoch, oneSecond) == -1);

    utassert(path::IsInDir(StrL("/tmp/sum17E3.tmp.exe"), StrL("/tmp")));
    utassert(path::IsInDir(StrL("/tmp"), StrL("/tmp")));
    utassert(path::IsInDir(StrL("/tmp/a"), StrL("/tmp/")));
    utassert(!path::IsInDir(StrL("/tmp2/a"), StrL("/tmp")));
    utassert(!path::IsInDir(StrL("/temporary/a"), StrL("/temp")));
    utassert(!path::IsInDir(StrL("/tmp"), Str()));
    utassert(!path::IsInDir(StrL("a"), StrL("/tmp/a")));

#if OS_WIN
    Str path1 = StrL("C:\\Program Files\\SumatraPDF\\SumatraPDF.exe");

    TempStr baseName = path::GetBaseNameTemp(path1);
    utassert(str::Eq(baseName, StrL("SumatraPDF.exe")));

    TempStr dirName = path::GetDirTemp(path1);
    utassert(str::Eq(dirName, StrL("C:\\Program Files\\SumatraPDF")));
    baseName = path::GetBaseNameTemp(dirName);
    utassert(str::Eq(baseName, StrL("SumatraPDF")));

    dirName = path::GetDirTemp(StrL("C:\\Program Files"));
    utassert(str::Eq(dirName, StrL("C:\\")));
    dirName = path::GetDirTemp(dirName);
    utassert(str::Eq(dirName, StrL("C:\\")));
    dirName = path::GetDirTemp(StrL("\\\\server"));
    utassert(str::Eq(dirName, StrL("\\\\server")));
    dirName = path::GetDirTemp(StrL("file.exe"));
    utassert(str::Eq(dirName, StrL(".")));
    utassert(path::IsInDir(StrL("C:\\Temp\\sum17E3.tmp.exe"), StrL("C:\\Temp")));
    utassert(path::IsInDir(StrL("C:\\Temp\\a"), StrL("C:\\Temp\\")));
    utassert(!path::IsInDir(StrL("C:\\Temporary\\a"), StrL("C:\\Temp")));
    dirName = path::GetDirTemp(StrL("/etc"));
    utassert(str::Eq(dirName, StrL("/")));

    path1 = StrL("C:\\Program Files");
    Str path2 = path::Join(StrL("C:\\"), StrL("Program Files"));
    utassert(str::Eq(path1, path2));
    str::Free(path2);
    path2 = path::Join(path1, StrL("SumatraPDF"));
    utassert(str::Eq(path2, StrL("C:\\Program Files\\SumatraPDF")));
    str::Free(path2);
    path2 = path::Join(StrL("C:\\"), StrL("\\Windows"));
    utassert(str::Eq(path2, StrL("C:\\Windows")));
    str::Free(path2);

    utassert(path::Match(StrL("C:\\file.pdf"), StrL("*.pdf")));
    utassert(path::Match(StrL("C:\\file.pdf"), StrL("file.*")));
    utassert(path::Match(StrL("C:\\file.pdf"), StrL("*.xps;*.pdf")));
    utassert(path::Match(StrL("C:\\file.pdf"), StrL("*.xps;*.pdf;*.djvu")));
    utassert(path::Match(StrL("C:\\file.pdf"), StrL("f??e.p?f")));
    utassert(!path::Match(StrL("C:\\file.pdf"), StrL("*.xps;*.djvu")));
    utassert(!path::Match(StrL("C:\\dir.xps\\file.pdf"), StrL("*.xps;*.djvu")));
    // non-NUL-terminated slice shorter than filter must not over-read
    {
        const char* raw = "file.pdf";
        utassert(!path::Match(Str(raw, 4), StrL("file.pdf")));
    }
    // 6-byte non-NUL-terminated slice for /mnt/c
    {
        const char* raw = "/mnt/cx";
        utassert(path::IsWslMount(Str(raw, 6)));
    }
    utassert(!path::HasVariableDriveLetter(Str{}));
    utassert(!path::HasVariableDriveLetter(StrL("e.pdf")));

    utassert(path::IsEphemeralHostFile(StrL("C:\\Users\\x\\AppData\\Local\\Microsoft\\OneNote\\16.0\\cache\\a.pdf")));
    utassert(path::IsEphemeralHostFile(StrL("C:\\Users\\x\\AppData\\Local\\Temp\\OneNote\\tmp\\a.pdf")));
    utassert(path::IsEphemeralHostFile(
        StrL("C:\\Users\\x\\AppData\\Local\\Microsoft\\Windows\\INetCache\\Content.Outlook\\ABC\\a.pdf")));
    utassert(
        path::IsEphemeralHostFile(StrL("C:\\Users\\x\\AppData\\Local\\Microsoft\\Windows\\INetCache\\IE\\xyz\\a.pdf")));
    utassert(path::IsEphemeralHostFile(
        StrL("C:\\Users\\x\\AppData\\Local\\Packages\\Microsoft.Office.OneNote_8wekyb3d8bbwe\\LocalState\\a.pdf")));
    utassert(!path::IsEphemeralHostFile(StrL("C:\\docs\\paper.pdf")));
    utassert(!path::IsEphemeralHostFile(StrL("C:\\docs\\OneNotePDFs\\a.pdf")));
    utassert(!path::IsEphemeralHostFile(StrL("C:\\docs\\my-onenote-export.pdf")));
    {
        WCHAR tempDirW[MAX_PATH + 1];
        DWORD n = GetTempPathW(dimof(tempDirW), tempDirW);
        utassert(n > 0 && n <= MAX_PATH);
        TempStr tempDir = ToUtf8Temp(WStr(tempDirW, (int)n));
        utassert(path::IsInTempDir(path::JoinTemp(tempDir, StrL("Outlook attachment.pdf"))));
        utassert(!path::IsInTempDir(tempDir));
        utassert(!path::IsInTempDir(StrL("C:\\docs\\paper.pdf")));
    }
    utassert(!path::Match(StrL("C:\\file.pdf"), StrL("f??f.p?f")));
    utassert(!path::Match(StrL("C:\\.pdf"), StrL("?.pdf")));
    utassert(path::Match(StrL("\xC3\xA9.pdf"), StrL("\xC3\xA9.PDF")));
    {
        TempStr path = path::JoinTemp(StrL("foo"), StrL("bar"));
        utassert(str::Eq(path, StrL("foo\\bar")));

        path = path::JoinTemp(StrL("foo\\"), StrL("bar"));
        utassert(str::Eq(path, StrL("foo\\bar")));

        path = path::JoinTemp(StrL("foo"), StrL("\\bar"));
        utassert(str::Eq(path, StrL("foo\\bar")));

        path = path::JoinTemp(StrL("foo\\"), StrL("\\bar"));
        utassert(str::Eq(path, StrL("foo\\bar")));

        path = path::JoinTemp(StrL("foo\\"), StrL("\\bar\\"), StrL("\\z"));
        utassert(str::Eq(path, StrL("foo\\bar\\z")));

        path = path::JoinTemp(StrL("C:\\"), StrL("a"), StrL("b"));
        utassert(str::Eq(path, StrL("C:\\a\\b")));

        utassert(str::Eq(path::ToOSTemp(StrL("a/b")), StrL("a\\b")));
    }
    {
        Str path = path::Join(StrL("foo"), StrL("bar"));
        utassert(str::Eq(path, StrL("foo\\bar")));
        str::Free(path);

        path = path::Join(StrL("foo\\"), StrL("bar"));
        utassert(str::Eq(path, StrL("foo\\bar")));
        str::Free(path);

        path = path::Join(StrL("foo"), StrL("\\bar"));
        utassert(str::Eq(path, StrL("foo\\bar")));
        str::Free(path);

        path = path::Join(StrL("foo\\"), StrL("\\bar"));
        utassert(str::Eq(path, StrL("foo\\bar")));
        str::Free(path);

        // path = path::Join("foo\\", StrL("\\bar\\"), "\\z");
        // utassert(str::Eq(path, StrL("foo\\bar\\z")));
        // str::Free(path);
    }
    {
        // regression: NormalizeTemp() used GetFullPathNameW's 0-buffer size
        // (which includes the terminating NUL) as the result length, leaving
        // it one char too long so str::EqI() against the real path didn't match
        Str p = StrL("C:\\foo\\prince of persia technical doc.pdf");
        TempStr norm = path::NormalizeTemp(p);
        utassert(str::EqI(norm, p));
    }
    {
        // a UNC path is \\?\UNC\server\share when extended, not \\?\\\server\share
        Str shortUnc = StrL("\\\\server\\share\\doc.pdf");
        utassert(str::Eq(path::NormalizeTemp(shortUnc), shortUnc));

        str::Builder longName;
        for (int i = 0; i < MAX_PATH; i++) {
            longName.AppendChar('a');
        }
        TempStr longUnc = fmt("\\\\server\\share\\%s.pdf", ToStr(longName));
        TempStr expected = fmt("\\\\?\\UNC\\server\\share\\%s.pdf", ToStr(longName));
        TempStr norm = path::NormalizeTemp(longUnc);
        utassert(str::Eq(norm, expected));
        // already extended: unchanged
        utassert(str::Eq(path::NormalizeTemp(norm), expected));
    }
#else
    Str path1 = StrL("/Applications/SumatraPDF/SumatraPDF");

    TempStr baseName = path::GetBaseNameTemp(path1);
    utassert(str::Eq(baseName, StrL("SumatraPDF")));

    TempStr dirName = path::GetDirTemp(path1);
    utassert(str::Eq(dirName, StrL("/Applications/SumatraPDF")));
    baseName = path::GetBaseNameTemp(dirName);
    utassert(str::Eq(baseName, StrL("SumatraPDF")));

    dirName = path::GetDirTemp(StrL("/etc"));
    utassert(str::Eq(dirName, StrL("/")));
    dirName = path::GetDirTemp(StrL("file"));
    utassert(str::Eq(dirName, StrL(".")));

    Str path2 = path::Join(StrL("/Applications"), StrL("SumatraPDF"));
    utassert(str::Eq(path2, StrL("/Applications/SumatraPDF")));
    str::Free(path2);
    path2 = path::Join(StrL("/Applications/"), StrL("/SumatraPDF"));
    utassert(str::Eq(path2, StrL("/Applications/SumatraPDF")));
    str::Free(path2);

    utassert(path::Match(StrL("/tmp/file.pdf"), StrL("*.pdf")));
    utassert(path::Match(StrL("/tmp/file.pdf"), StrL("file.*")));
    utassert(path::Match(StrL("/tmp/file.pdf"), StrL("*.xps;*.pdf")));
    utassert(!path::Match(StrL("/tmp/file.pdf"), StrL("*.xps;*.djvu")));

    TempStr path = path::JoinTemp(StrL("foo"), StrL("bar"));
    utassert(str::Eq(path, StrL("foo/bar")));
    path = path::JoinTemp(StrL("foo/"), StrL("/bar"));
    utassert(str::Eq(path, StrL("foo/bar")));
    path = path::JoinTemp(StrL("foo/"), StrL("/bar/"), StrL("/z"));
    utassert(str::Eq(path, StrL("foo/bar/z")));
    path = path::JoinTemp(StrL("/"), StrL("a"), StrL("b"));
    utassert(str::Eq(path, StrL("/a/b")));
    utassert(str::Eq(path::ToOSTemp(StrL("/a/b")), StrL("/a/b")));

    Str joined = path::Join(StrL("foo"), StrL("bar"));
    utassert(str::Eq(joined, StrL("foo/bar")));
    str::Free(joined);

#if !OS_WASM
    TempStr tempDir = path::GetDirTemp(GetTempFilePathTemp(StrL("local-fs")));
    utassert(!path::IsOnNetworkDrive(tempDir));
    utassert(path::IsOnFixedDrive(tempDir));
#endif
#endif

#if OS_WIN
    {
        // a temp dir that doesn't fit the first buffer must come back whole:
        // the retry must run and return the same path as a roomy first try
        TempStr expected = GetTempDirTemp(MAX_PATH);
        utassert(len(expected) > 0);
        int sizes[] = {1, 2, 8};
        for (int cch : sizes) {
            TempStr got = GetTempDirTemp(cch);
            utassert(str::Eq(got, expected));
        }
    }
    {
        // the module path must come back whole no matter how small the first
        // buffer is, i.e. the growing loop must run and not truncate
        TempWStr expected = GetModulePathTemp((HMODULE) nullptr, MAX_PATH + 1);
        utassert(len(expected) > 0);
        int sizes[] = {1, 2, 8, 64};
        for (int cch : sizes) {
            TempWStr got = GetModulePathTemp((HMODULE) nullptr, cch);
            utassert(len(got) == len(expected));
            utassert(wstr::Eq(got, expected));
        }
    }
#endif

    {
        // write a temp file, map it and verify the view matches what was written
        TempStr path = GetTempFilePathTemp(StrL("mmap-test"));
        utassert(len(path) > 0);
        Str content = StrL("file::MemoryMap test content 0123456789");
        bool ok = file::WriteFile(path, content);
        utassert(ok);
        file::Mapping m;
        ok = file::MemoryMap(path, &m);
        utassert(ok);
        utassert(m.size == (i64)len(content));
        utassert(m.data && memcmp(m.data, content.s, (size_t)len(content)) == 0);
        file::MemoryUnmap(&m);
        utassert(!m.data && m.size == 0);
        ok = file::Delete(path);
        utassert(ok);
    }

#if OS_WIN
    {
        // the short path's length must not count the NUL terminator, and
        // path::IsSame must match long vs 8.3 short paths and a hardlink of
        // the same name in another folder. A hardlink under another name is
        // a different name, which IsSame rejects without opening files (#6669)
        TempStr path = path::JoinTemp(GetTempDirTemp(), StrL("short path test long name.txt"));
        utassert(file::WriteFile(path, StrL("x")));
        TempStr shortPath = path::ShortPathTemp(path);
        utassert(len(shortPath) > 0);
        utassert(len(shortPath) == (int)strlen(shortPath.s));
        utassert(file::Exists(shortPath));
        utassert(path::IsSame(path, shortPath));

        TempStr linkDir = path::JoinTemp(GetTempDirTemp(), StrL("is-same-hardlink-test"));
        dir::Create(linkDir);
        TempStr linkPath = path::JoinTemp(linkDir, StrL("short path test long name.txt"));
        file::Delete(linkPath);
        if (CreateHardLinkW(CWStrTemp(linkPath), CWStrTemp(path), nullptr)) {
            utassert(path::IsSame(path, linkPath));
            file::Delete(linkPath);
        }
        dir::RemoveAll(linkDir);

        TempStr otherPath = path::JoinTemp(GetTempDirTemp(), StrL("is-same-other-name.txt"));
        utassert(file::WriteFile(otherPath, StrL("x")));
        utassert(!path::IsSame(path, otherPath));
        file::Delete(otherPath);
        file::Delete(path);
    }

    {
        // the skip path must be copied: the caller may free or reuse its buffer
        TempStr path = path::JoinTemp(GetTempDirTemp(), StrL("file-watcher-skip-test.txt"));
        utassert(file::WriteFile(path, StrL("x")));
        Str callerBuf = str::Dup(path);
        FileWatcherSetSkipPath(callerBuf);
        memset(callerBuf.s, 'z', (size_t)len(callerBuf));
        WatchedFile* wf = FileWatcherSubscribe(path, Func0{});
        utassert(wf == nullptr);
        if (wf) {
            FileWatcherUnsubscribe(wf);
        }
        FileWatcherSetSkipPath(Str());
        str::Free(callerBuf);
        file::Delete(path);
    }
#endif
}

#if OS_WIN
static void MakeDirTree(Str root) {
    utassert(dir::CreateAll(path::JoinTemp(root, StrL("a\\b"))));
    utassert(file::WriteFile(path::JoinTemp(root, StrL("top.txt")), StrL("x")));
    utassert(file::WriteFile(path::JoinTemp(root, StrL("a\\mid.txt")), StrL("x")));
    TempStr ro = path::JoinTemp(root, StrL("a\\b\\ro.txt"));
    utassert(file::WriteFile(ro, StrL("x")));
    SetFileAttributesW(CWStrTemp(ro), FILE_ATTRIBUTE_READONLY);
}

struct RemoveAllWorker {
    Str root;
    int rounds = 0;
    bool ok = true;
};

static void RemoveAllWorkerFn(RemoveAllWorker* w) {
    // a fresh path per round: a just-deleted dir can linger as delete-pending
    // while an indexer or scanner still holds it, which breaks a re-create
    for (int i = 0; i < w->rounds; i++) {
        TempStr root = fmt("%s-%d", w->root, i);
        MakeDirTree(root);
        if (!dir::RemoveAll(root) || dir::Exists(root)) {
            w->ok = false;
            return;
        }
    }
}
#endif

// A failed lookup of a network path must not hide a file created after it (#6398).
// Uses the loopback admin share; skipped when it isn't reachable.
void UncExistsTest() {
#if OS_WIN
    TempStr local = GetTempFilePathTemp(StrL("unc"));
    file::Delete(local);
    if (len(local) < 3 || local.s[1] != ':') {
        return;
    }
    TempStr unc = fmt("\\\\localhost\\%c$%s", local.s[0], Str(local.s + 2, len(local) - 2));
    TempStr uncRoot = fmt("\\\\localhost\\%c$\\", local.s[0]);
    if (GetFileAttributesW(CWStrTemp(uncRoot)) == INVALID_FILE_ATTRIBUTES) {
        return;
    }

    utassert(!file::Exists(unc));
    utassert(file::WriteFile(local, StrL("x")));
    utassert(file::Exists(unc));
    file::Delete(local);
#endif
}

// The real path of a UNC path is \\server\share\..., and a path longer than
// GetNonVirtualTemp's first buffer still resolves.
void NonVirtualPathTest() {
#if OS_WIN
    // the real path has long names; %TEMP% can be 8.3 (C:\Users\RUNNER~1\...)
    TempStr local = path::NormalizeTemp(GetTempFilePathTemp(StrL("nonvirt")));
    file::Delete(local);
    if (len(local) < 3 || local.s[1] != ':') {
        return;
    }

    TempStr uncRoot = fmt("\\\\localhost\\%c$\\", local.s[0]);
    if (GetFileAttributesW(CWStrTemp(uncRoot)) != INVALID_FILE_ATTRIBUTES) {
        TempStr unc = fmt("\\\\localhost\\%c$%s", local.s[0], Str(local.s + 2, len(local) - 2));
        utassert(file::WriteFile(local, StrL("x")));
        TempStr real = path::GetNonVirtualTemp(unc);
        utassert(str::EqI(real, unc));
        file::Delete(local);
    }

    // \\?\ lets the dirs exceed MAX_PATH; 6 x 200 chars is past MAX_PATH * 4
    TempStr root = fmt("\\\\?\\%s", local);
    utassert(dir::Create(root));
    str::Builder seg;
    for (int i = 0; i < 200; i++) {
        seg.AppendChar('d');
    }
    TempStr deep = root;
    for (int i = 0; i < 6; i++) {
        deep = path::JoinTemp(deep, ToStr(seg));
        utassert(dir::Create(deep));
    }
    TempStr deepFile = path::JoinTemp(deep, StrL("f.txt"));
    utassert(file::WriteFile(deepFile, StrL("x")));
    TempStr real = path::GetNonVirtualTemp(deepFile);
    Str want = Str(deepFile.s + 4, len(deepFile) - 4);
    utassert(str::EqI(real, want));
    dir::RemoveAll(root);
#endif
}

// dir::RemoveAll must remove nested and read-only content and must be safe
// to call from several threads at once (the shutdown WebView profile removal
// races the DeleteStaleFilesAsync sweep)
void DirRemoveAllTest() {
#if OS_WIN
    TempStr root = GetTempFilePathTemp(StrL("rmall"));
    file::Delete(root);
    MakeDirTree(root);
    utassert(dir::Empty(root));
    utassert(dir::Exists(root));
    utassert(!file::Exists(path::JoinTemp(root, StrL("top.txt"))));
    utassert(!dir::Exists(path::JoinTemp(root, StrL("a"))));

    MakeDirTree(root);
    utassert(dir::RemoveAll(root));
    utassert(!dir::Exists(root));
    utassert(!dir::RemoveAll(root));

    const int kThreads = 4;
    const int kRounds = 25;
    const DWORD kTimeoutMs = 60 * 1000;
    RemoveAllWorker workers[kThreads];
    ThreadHandle threads[kThreads];
    for (int i = 0; i < kThreads; i++) {
        workers[i].root = str::Dup(fmt("%s-%d", root, i));
        workers[i].rounds = kRounds;
        threads[i] = StartThread(MkFunc0(RemoveAllWorkerFn, &workers[i]), StrL("RemoveAllWorker"));
    }
    DWORD res = WaitForMultipleObjects(kThreads, threads, TRUE, kTimeoutMs);
    utassert(res != WAIT_TIMEOUT && "concurrent dir::RemoveAll deadlocked");
    for (int i = 0; i < kThreads; i++) {
        if (res == WAIT_TIMEOUT) {
            TerminateThread(threads[i], 1);
        }
        SafeCloseThreadHandle(&threads[i]);
        utassert(workers[i].ok);
        str::Free(workers[i].root);
    }
#endif

#if !OS_WASM
    // a missing dir fails on every platform
    TempStr missing = GetTempFilePathTemp(StrL("rmmissing"));
    file::Delete(missing);
    utassert(!dir::RemoveAll(missing));
    utassert(!dir::Empty(missing));
#endif
}

#if OS_WIN
namespace {
struct OverflowWatch {
    AtomicInt calls = 0;
    AtomicBool release = 0;
};
} // namespace

// the first call blocks the watcher thread, so ReadDirectoryChangesW isn't
// re-armed and the dir's change buffer overflows
static void OnOverflowBlocker(OverflowWatch* w) {
    if (AtomicIntInc(&w->calls) != 1) {
        return;
    }
    for (int i = 0; i < 1000 && !AtomicBoolGet(&w->release); i++) {
        SleepInMs(10);
    }
}

static void OnOverflowTarget(OverflowWatch* w) {
    AtomicIntInc(&w->calls);
}

static bool WaitForCalls(OverflowWatch* w, int n) {
    for (int i = 0; i < 500 && AtomicIntGet(&w->calls) < n; i++) {
        SleepInMs(10);
    }
    return AtomicIntGet(&w->calls) >= n;
}
#endif

// a change lost in a ReadDirectoryChangesW buffer overflow must still be reported
void FileWatcherOverflowTest() {
#if OS_WIN
    TempStr dir = GetTempFilePathTemp(StrL("fwover"));
    file::Delete(dir);
    utassert(dir::CreateAll(dir));
    TempStr blockerPath = path::JoinTemp(dir, StrL("blocker.txt"));
    TempStr targetPath = path::JoinTemp(dir, StrL("target.txt"));
    utassert(file::WriteFile(blockerPath, StrL("x")));
    utassert(file::WriteFile(targetPath, StrL("x")));

    OverflowWatch blocker;
    OverflowWatch target;
    WatchedFile* wfBlocker = FileWatcherSubscribe(blockerPath, MkFunc0(OnOverflowBlocker, &blocker));
    WatchedFile* wfTarget = FileWatcherSubscribe(targetPath, MkFunc0(OnOverflowTarget, &target));
    utassert(wfBlocker && wfTarget);

    // the watch is armed asynchronously: a write before that goes unseen
    for (int i = 0; i < 50 && AtomicIntGet(&blocker.calls) == 0; i++) {
        utassert(file::WriteFile(blockerPath, StrL("y")));
        SleepInMs(100);
    }
    utassert(AtomicIntGet(&blocker.calls) > 0);

    // ~200 bytes per notification: far more than the 16 KB buffer
    Str longName = StrL("overflow-file-with-a-long-name-to-fill-the-change-buffer-quickly-0123456789");
    for (int i = 0; i < 300; i++) {
        utassert(file::WriteFile(path::JoinTemp(dir, fmt("%s-%d.txt", longName, i)), StrL("x")));
    }
    utassert(file::WriteFile(targetPath, StrL("changed")));
    AtomicBoolSet(&blocker.release, true);

    utassert(WaitForCalls(&target, 1));

    FileWatcherUnsubscribe(wfBlocker);
    FileWatcherUnsubscribe(wfTarget);
    FileWatcherWaitForShutdown();
    dir::RemoveAll(dir);
#endif
}
