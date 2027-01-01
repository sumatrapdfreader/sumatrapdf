/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Crypto.h"
#include "base/File.h"
#include "base/GuessFileType.h"
#include "gui/Dpi.h"
#include "base/Timer.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "AppSettings.h"
#include "LitDoc.h"
#include "RtfDoc.h"

#include "EngineAll.h"

// Keep engine creation independent of the application UI headers.
TempStr GetSumatraDataDirTemp();
bool IsStressTesting();
bool AnnotationsAreDisabled();
bool CanAccessDisk();

bool CanConvertOfficeDocuments() {
#if OS_WIN
    return gSettings && gSettings->officeUseExternalConverter && CanAccessDisk();
#else
    return false;
#endif
}

// Deterministic cache path for a cbx file on a slow drive. Uses
// md5(path + size) so it stays stable across opens of the same file, and
// reuses the file's own extension (.cbr/.cbz/.cb7/.cbt) so tooling that
// inspects the temp copy still sniffs the right format.
static TempStr GetCbxCachePathTemp(Str path, i64 fileSize) {
    TempStr dataDir = GetSumatraDataDirTemp();
    if (len(dataDir) == 0) {
        return {};
    }
    if (path::IsOnNetworkDrive(dataDir)) {
        // local-appdata is also remote (unusual) -- caching wouldn't help
        return {};
    }
    TempStr cacheDir = path::JoinTemp(dataDir, StrL("cbx-cache"));

    u8 digest[16]{};
    TempStr keyStr = fmt("%s|%lld", path, (long long)fileSize);
    CalcMD5Digest(keyStr, digest);
    TempStr hex = str::MemToHexTemp(Str((const char*)digest, dimofi(digest)));

    TempStr ext = path::GetExtTemp(path);
    if (len(ext) == 0) {
        ext = StrL(".cbx");
    }
    TempStr name = str::JoinTemp(hex, ext);
    return path::JoinTemp(cacheDir, name);
}

struct CbxCopyProgressState {
    file::CopyProgressCb callback;
    u64 lastUpdate = 0;
};

static void OnCbxCopyProgress(CbxCopyProgressState* s, file::CopyProgress* p) {
    // throttle to once every 100 ms; the "done" callback (bytesCopied ==
    // bytesTotal) always fires because CopyFileExW issues a final update.
    bool isFinal = (p->bytesTotal > 0 && p->bytesCopied == p->bytesTotal);
    u64 now = GetTickCount64();
    if (!isFinal && (now - s->lastUpdate) < 100) {
        return;
    }
    s->lastUpdate = now;
    s->callback.Call(p);
}

constexpr i64 kCbxNetworkLoadInMemoryMax = 32LL * 1024 * 1024;

// Network-drive cbx under 32 MB: one sequential read into RAM, then extract
// pages from those bytes. Avoids a local cache copy and the per-page re-open
// over the wire. On failure the caller falls through to the cache-copy path.
static EngineBase* MaybeCreateCbxFromMemory(Str path) {
    if (!path::IsOnNetworkDrive(path) || IsStressTesting()) {
        return nullptr;
    }
    i64 fileSize = file::GetSize(path);
    if (fileSize <= 0 || fileSize > kCbxNetworkLoadInMemoryMax) {
        return nullptr;
    }
    // Keep network RARs on the same path as local ones. The preferred
    // unrar.dll reader needs a file on disk.
    FileType ft = GuessFileTypeFromFile(path);
    if (ft == FileType::Rar || ft == FileType::Cbr) {
        return nullptr;
    }
    auto timeStart = TimeGet();
    Str data = file::ReadFile(path);
    if (len(data) == 0) {
        logf("MaybeCreateCbxFromMemory: ReadFile('%s') failed\n", path);
        return nullptr;
    }
    EngineBase* engine = CreateEngineCbxFromData(data);
    str::Free(data);
    if (!engine) {
        logf("MaybeCreateCbxFromMemory: CreateEngineCbxFromData('%s') failed\n", path);
        return nullptr;
    }
    engine->SetFilePath(path);
    logf("MaybeCreateCbxFromMemory: loaded '%s' (%lld bytes) in %.2f ms\n", path, (long long)fileSize,
         TimeSinceInMs(timeStart));
    return engine;
}

// If `path` is on a network drive and the local cache dir is not, copy
// it into a deterministically named file under <dataDir>/cbx-cache and
// return the cache path. Files under 32 MB are loaded in memory instead
// (see MaybeCreateCbxFromMemory). On cache hit we bump the access time so
// the stale-files sweep in DeleteStaleFilesAsync() keeps the file warm.
// Any failure (copy error, cache dir unavailable, ...) returns nullptr and
// the caller falls back to opening the original file directly.
static TempStr MaybeCopyCbxToLocalCache(Str path, file::CopyProgressCb copyProgress) {
    if (!path::IsOnNetworkDrive(path)) {
        return {};
    }
    // stress testing opens thousands of files back-to-back; copying each
    // one into the local cache would just churn the disk.
    if (IsStressTesting()) {
        return {};
    }
    i64 fileSize = file::GetSize(path);
    if (fileSize <= 0) {
        return {};
    }
    TempStr cachePath = GetCbxCachePathTemp(path, fileSize);
    if (len(cachePath) == 0) {
        return {};
    }
    if (file::Exists(cachePath)) {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        file::SetAccessTime(cachePath, now);
        logf("MaybeCopyCbxToLocalCache: cache hit '%s'\n", cachePath);
        return cachePath;
    }
    if (!dir::CreateForFile(cachePath)) {
        logf("MaybeCopyCbxToLocalCache: dir::CreateForFile('%s') failed\n", cachePath);
        return {};
    }

    auto timeStart = TimeGet();
    CbxCopyProgressState progState{copyProgress};
    file::CopyProgressCb cb;
    if (copyProgress.IsValid()) {
        cb = MkFunc1<CbxCopyProgressState, file::CopyProgress*>(OnCbxCopyProgress, &progState);
    }
    bool ok = file::Copy(cachePath, path, false, cb);
    if (!ok) {
        logf("MaybeCopyCbxToLocalCache: file::Copy('%s' -> '%s') failed\n", path, cachePath);
        file::Delete(cachePath);
        return {};
    }
    logf("MaybeCopyCbxToLocalCache: copied '%s' -> '%s' in %.2f ms\n", path, cachePath, TimeSinceInMs(timeStart));
    return cachePath;
}

static AtomicInt gOpenCacheSeq;

static TempStr GetOpenCacheDirTemp() {
    TempStr dataDir = GetSumatraDataDirTemp();
    if (len(dataDir) == 0) {
        return {};
    }
    return path::JoinTemp(dataDir, StrL("open-cache"));
}

// Copies we made of OneNote / Outlook extracts live under <dataDir>/open-cache,
// each in a folder of its own: open-cache/<id>/<attachment name>.
bool IsOpenCachePath(Str path) {
    TempStr dir = GetOpenCacheDirTemp();
    if (len(path) == 0 || len(dir) == 0) {
        return false;
    }
    if (!str::StartsWithI(path, dir)) {
        return false;
    }
    int n = len(dir);
    return len(path) > n && path::IsSep(path.s[n]);
}

// Read the source with FILE_SHARE_READ|WRITE|DELETE so the host can still
// exclusive-open or delete it the moment we close, then write our private copy.
static bool CopyUnlockingSource(Str dst, Str src) {
    Str data = file::ReadFile(src);
    if (len(data) == 0) {
        return false;
    }
    bool ok = file::WriteFile(dst, data);
    str::Free(data);
    if (!ok) {
        file::Delete(dst);
    }
    return ok;
}

// OneNote and Outlook extract the attachment to a cache file, launch us, then
// need exclusive access to that file (or its folder) to sync the section.
// Copy it into our open-cache and load the copy so we are not holding the
// original (issue #4705).
TempStr MaybeCopyEphemeralHostFile(Str path) {
    if (!path::IsEphemeralHostFile(path)) {
        return {};
    }
    if (IsOpenCachePath(path)) {
        return {};
    }
    i64 fileSize = file::GetSize(path);
    if (fileSize <= 0) {
        return {};
    }
    TempStr dir = GetOpenCacheDirTemp();
    if (len(dir) == 0) {
        return {};
    }
    if (!dir::CreateAll(dir)) {
        logf("MaybeCopyEphemeralHostFile: dir::CreateAll('%s') failed\n", dir);
        return {};
    }
    // a folder per copy keeps the attachment's name, which Save As suggests
    // (#6435); the time keeps instances apart, as each counts from 1
    TempStr copyDir;
    do {
        int seq = AtomicIntInc(&gOpenCacheSeq);
        copyDir = path::JoinTemp(dir, fmt("%lld-%d", UnixTimeMsNow(), seq));
    } while (dir::Exists(copyDir));
    if (!dir::Create(copyDir)) {
        logf("MaybeCopyEphemeralHostFile: dir::Create('%s') failed\n", copyDir);
        return {};
    }
    TempStr dst = path::JoinTemp(copyDir, path::GetBaseNameTemp(path));
    if (!CopyUnlockingSource(dst, path)) {
        logf("MaybeCopyEphemeralHostFile: copy '%s' -> '%s' failed\n", path, dst);
        dir::RemoveAll(copyDir);
        return {};
    }
    logf("MaybeCopyEphemeralHostFile: '%s' -> '%s'\n", path, dst);
    return dst;
}

// Deletes a copy MaybeCopyEphemeralHostFile() made, with its folder. A copy
// directly in open-cache is from a version that didn't use folders.
void DeleteOpenCacheCopy(Str path) {
    if (!IsOpenCachePath(path)) {
        return;
    }
    TempStr copyDir = path::GetDirTemp(path);
    if (IsOpenCachePath(copyDir)) {
        dir::RemoveAll(copyDir);
        return;
    }
    file::Delete(path);
}

// A file the user can easily lose: in the temporary folder, in a host app's
// cache (Outlook, OneNote) or our open-cache copy of one (#6437)
bool IsTemporaryFile(Str path) {
    return path::IsInTempDir(path) || path::IsEphemeralHostFile(path) || IsOpenCachePath(path);
}

// TemporaryFileDestDir when it names an existing folder
TempStr TemporaryFileDestDirTemp() {
    Str dir = gSettings->temporaryFileDestDir;
    if (len(dir) == 0 || !dir::Exists(dir)) {
        return {};
    }
    return str::DupTemp(dir);
}

static bool SameFileContent(Str path1, Str path2) {
    if (file::GetSize(path1) != file::GetSize(path2)) {
        return false;
    }
    Str d1 = file::ReadFile(path1);
    Str d2 = file::ReadFile(path2);
    bool same = len(d1) > 0 && str::Eq(d1, d2);
    str::Free(d1);
    str::Free(d2);
    return same;
}

// Where src goes in dir: under its own name, or with ".<N>" before the
// extension when that's taken (report.pdf, report.1.pdf, report.2.pdf). A file
// there with the same content is used as is: *reuse is set then
TempStr TemporaryFileCopyPathTemp(Str src, Str dir, bool* reuse) {
    *reuse = false;
    TempStr name = path::GetBaseNameTemp(src);
    TempStr ext = path::GetExtTemp(name);
    Str stem(name.s, len(name) - len(ext));
    for (int n = 0;; n++) {
        TempStr candidate = n == 0 ? name : fmt("%s.%d%s", stem, n, ext);
        TempStr dst = path::JoinTemp(dir, candidate);
        if (!file::Exists(dst)) {
            return dst;
        }
        if (SameFileContent(src, dst)) {
            *reuse = true;
            return dst;
        }
    }
}

// Copies a temporary file into dir (see TemporaryFileCopyPathTemp). The
// original stays: the app that made it may still need it. Returns the path
// to open, {} on failure
TempStr CopyTemporaryFileTo(Str src, Str dir) {
    bool reuse = false;
    TempStr dst = TemporaryFileCopyPathTemp(src, dir, &reuse);
    if (reuse) {
        logf("CopyTemporaryFileTo: '%s' is already in '%s'\n", src, dst);
        return dst;
    }
    if (!CopyUnlockingSource(dst, src)) {
        logf("CopyTemporaryFileTo: copy '%s' -> '%s' failed\n", src, dst);
        return {};
    }
    logf("CopyTemporaryFileTo: '%s' -> '%s'\n", src, dst);
    return dst;
}

// TemporaryFileAutoMove: a temporary file opens from its copy in
// TemporaryFileDestDir. {} when that doesn't apply or the copy failed
TempStr MaybeAutoCopyTemporaryFile(Str path) {
    if (!gSettings->temporaryFileAutoMove || !IsTemporaryFile(path) || !file::Exists(path)) {
        return {};
    }
    TempStr dir = TemporaryFileDestDirTemp();
    if (len(dir) == 0) {
        return {};
    }
    return CopyTemporaryFileTo(path, dir);
}

/* EngineCreate.cpp */
bool IsSupportedFileType(FileType kind, bool enableEngineEbooks) {
    if (kind == FileType::Unknown || kind == FileType::Directory) {
        return false;
    }
    if (IsLegacyOfficeType(kind)) {
        return CanConvertOfficeDocuments();
    }
    if (IsEngineMupdfSupportedFileType(kind) || IsEngineDjVuSupportedFileType(kind) ||
        IsEngineImageSupportedFileType(kind) || IsEngineCbxSupportedFileType(kind) ||
        IsEnginePsSupportedFileType(kind) || IsEngineDviSupportedFileType(kind) || IsEngineCajSupportedFileType(kind) ||
        kind == FileType::Lit || kind == FileType::Rtf) {
        return true;
    }
    if (!enableEngineEbooks) {
        return false;
    }
    return kind == FileType::Epub || kind == FileType::Fb2 || kind == FileType::Fb2z || kind == FileType::Mobi ||
           kind == FileType::PalmDoc || kind == FileType::HTML || kind == FileType::Txt;
}

static EngineBase* CreateEngineForKind(FileType kind, FileType contentHintKind, Str path, PasswordUI* pwdUI,
                                       bool enableChmEngine, file::CopyProgressCb copyProgress) {
    if (kind == FileType::Unknown) {
        return nullptr;
    }
    int dpi = DpiGet();
    EngineBase* engine = nullptr;
    // markdown has no native SumatraPDF engine; always use mupdf (cmark-gfm)
    if (kind == FileType::PDF || kind == FileType::Xps || kind == FileType::Ofd || kind == FileType::Markdown ||
        IsOfficeFileType(kind)) {
        return CreateEngineMupdfFromFile(path, kind, dpi, pwdUI);
    }
    if (IsEngineDjVuSupportedFileType(kind)) {
        return CreateEngineDjvuDecFromFile(path);
    }
    if (IsEngineImageSupportedFileType(kind)) {
        return CreateEngineImageFromFile(path);
    }
    if (kind == FileType::Directory) {
        // Image-dir engine only; a -folder-open-* flag could expose pdfs/other formats in toc.
        return CreateEngineImageDirFromFile(path);
    }

    if (IsEngineCbxSupportedFileType(kind)) {
        // reading a cbx straight off a network drive is painfully slow
        // (lazy-load re-opens the file for every page). Files under 32 MB
        // are read once into memory; larger ones are copied to a local
        // cache. FilePath() still reports the user's original path so file
        // history / bookmarks are unchanged.
        engine = MaybeCreateCbxFromMemory(path);
        if (engine) {
            return engine;
        }
        TempStr realPath = MaybeCopyCbxToLocalCache(path, copyProgress);
        return CreateEngineCbxFromFile(path, pwdUI, contentHintKind, realPath);
    }
    if (IsEnginePsSupportedFileType(kind)) {
        return CreateEnginePsFromFile(path);
    }
    if (IsEngineDviSupportedFileType(kind)) {
        return CreateEngineDviFromFile(path);
    }
    if (IsEngineCajSupportedFileType(kind)) {
        return CreateEngineCajFromFile(path, pwdUI);
    }
    if (kind == FileType::Lit) {
        return CreateEngineLitFromFile(path, pwdUI);
    }
    if (kind == FileType::Rtf) {
        return CreateEngineRtfFromFile(path, pwdUI);
    }
    if (enableChmEngine && (kind == FileType::Chm)) {
        return CreateEngineChmFromFile(path);
    }
    if (IsEngineMupdfSupportedFileType(kind)) {
        engine = CreateEngineMupdfFromFile(path, kind, dpi, pwdUI);
        // https://github.com/sumatrapdfreader/sumatrapdf/issues/2212
        // if failed to open with EngineMupdf, will also try to open
        // with my engine
        if (engine) {
            return engine;
        }
    }

    if (kind == FileType::Epub) {
        engine = CreateEngineEpubFromFile(path);
        if (!engine && path::IsDirectory(path)) {
            return CreateEngineImageDirFromFile(path);
        }
        return engine;
    }
    if (kind == FileType::Fb2 || kind == FileType::Fb2z) {
        return CreateEngineFb2FromFile(path);
    }
    if (kind == FileType::Mobi) {
        // AZW4 / Kindle Print Replica is a PDF inside a MOBI wrapper.
        Str pdf = ExtractPdfFromPrintReplicaFile(path);
        if (len(pdf) > 0) {
            engine = CreateEngineMupdfFromData(pdf, StrL("file.pdf"), pwdUI);
            str::Free(pdf);
            if (engine) {
                engine->SetFilePath(path);
                return engine;
            }
        }
        return CreateEngineMobiFromFile(path);
    }
    if (kind == FileType::PalmDoc) {
        return CreateEnginePdbFromFile(path);
    }
    if (kind == FileType::HTML) {
        return CreateEngineHtmlFromFile(path);
    }
    return nullptr;
}

static void ApplyEngineSettings(EngineBase* engine) {
    if (!engine || !gSettings) {
        return;
    }
    engine->disableAntiAlias = gSettings->disableAntiAlias;
    engine->disableAutoLinks = gSettings->disableAutoLinks;
}

EngineBase* CreateEngineFromFile(Str path, PasswordUI* pwdUI, bool enableChmEngine, file::CopyProgressCb copyProgress) {
    ReportIf(len(path) == 0);

    if (str::EndsWithI(path, StrL(".p7m"))) {
        Str fileData = file::ReadFile(path);
        Str extracted = ExtractP7m(fileData);
        str::Free(fileData);
        if (len(extracted) > 0) {
            FileType kind = GuessFileTypeFromData(extracted);
            if (kind == FileType::PDF) {
                EngineBase* engine = CreateEngineMupdfFromData(extracted, StrL("file.pdf"), pwdUI);
                str::Free(extracted);
                if (engine) {
                    engine->SetFilePath(path);
                    ApplyEngineSettings(engine);
                    return engine;
                }
            } else {
                str::Free(extracted);
            }
        }
    }

    // try to open with the engine guess from file name; if that fails,
    // guess the file type from content (one disk read inside
    // GuessFileTypeFromData) and retry.
    FileType kind = GuessFileTypeFromName(path);
#if OS_WIN
    if ((IsLegacyOfficeType(kind) || kind == FileType::Pptx) && CanConvertOfficeDocuments()) {
        Str pdf = ConvertOfficeToPdf(path, kind);
        EngineBase* preview = CreateOfficePreview(pdf, path);
        str::Free(pdf);
        if (preview) {
            ApplyEngineSettings(preview);
            return preview;
        }
    }
#endif

    // For archive-backed engines (cbx), pre-sniff the content upfront so
    // Archive::Open can skip its own 2 KiB read. For all other
    // engines the hint is unused.
    FileType contentHint = FileType::Unknown;
    if (IsEngineCbxSupportedFileType(kind)) {
        contentHint = GuessFileTypeFromFile(path);
        // OFD images are resources, not comic-book pages.
        if (contentHint == FileType::Ofd) {
            kind = contentHint;
        }
    }

    EngineBase* engine = CreateEngineForKind(kind, contentHint, path, pwdUI, enableChmEngine, copyProgress);
    if (engine) {
        ApplyEngineSettings(engine);
        return engine;
    }

    if (contentHint == FileType::Unknown) {
        contentHint = GuessFileTypeFromFile(path);
    }
    // avoid trying the same engine type twice (e.g. FileType::Cbz vs FileType::Zip
    // both use the cbx engine, causing duplicate password prompts)
    bool sameCbx = IsEngineCbxSupportedFileType(kind) && IsEngineCbxSupportedFileType(contentHint);
    if (kind != contentHint && !sameCbx) {
        engine = CreateEngineForKind(contentHint, contentHint, path, pwdUI, enableChmEngine, copyProgress);
    }
    ApplyEngineSettings(engine);
    return engine;
}

static EngineBase* CreateEngineForKindFromData(FileType kind, Str data, Str nameHint, PasswordUI* pwdUI) {
    if (kind == FileType::Unknown || len(data) == 0) {
        return nullptr;
    }
    if (kind == FileType::Ofd) {
        // a .zip name would give MuPDF's comic handler priority
        return CreateEngineMupdfFromData(data, StrL("file.ofd"), pwdUI);
    }
    if (kind == FileType::PDF || kind == FileType::Xps || kind == FileType::Markdown || IsOfficeFileType(kind)) {
        return CreateEngineMupdfFromData(data, nameHint, pwdUI);
    }
    if (IsEngineDjVuSupportedFileType(kind)) {
        return CreateEngineDjvuDecFromData(data);
    }
    if (IsEngineImageSupportedFileType(kind)) {
        return CreateEngineImageFromData(data);
    }
    if (IsEngineCbxSupportedFileType(kind)) {
        return CreateEngineCbxFromData(data);
    }
    if (IsEngineMupdfSupportedFileType(kind)) {
        EngineBase* engine = CreateEngineMupdfFromData(data, nameHint, pwdUI);
        if (engine) {
            return engine;
        }
    }
    if (kind == FileType::Epub) {
        return CreateEngineEpubFromData(data);
    }
    if (kind == FileType::Fb2 || kind == FileType::Fb2z) {
        return CreateEngineFb2FromData(data);
    }
    if (kind == FileType::Mobi) {
        Str pdf = ExtractPdfFromPrintReplicaData(data);
        if (len(pdf) > 0) {
            EngineBase* engine = CreateEngineMupdfFromData(pdf, StrL("file.pdf"), pwdUI);
            str::Free(pdf);
            if (engine) {
                return engine;
            }
        }
        return CreateEngineMobiFromData(data);
    }
    return nullptr;
}

EngineBase* CreateEngineFromData(Str data, Str nameHint, PasswordUI* pwdUI) {
    if (len(data) == 0) {
        return nullptr;
    }
    FileType kind = GuessFileTypeFromName(nameHint, true);
    // OFD images are resources, not comic-book pages
    bool maybeZip = kind == FileType::Ofd || IsEngineCbxSupportedFileType(kind) || kind == FileType::Unknown;
    if (maybeZip && GuessFileTypeFromData(data) == FileType::Zip && GuessFileTypeFromZipData(data) == FileType::Ofd) {
        kind = FileType::Ofd;
    }
    EngineBase* engine = CreateEngineForKindFromData(kind, data, nameHint, pwdUI);
    if (!engine) {
        FileType contentKind = GuessFileTypeFromData(data);
        if (contentKind != kind) {
            engine = CreateEngineForKindFromData(contentKind, data, nameHint, pwdUI);
        }
    }
    ApplyEngineSettings(engine);
    return engine;
}

EngineCachedPdf::~EngineCachedPdf() {
    str::Free(cachedPdf);
}

// the proxy's FilePath() stays the user's file, not the cached conversion
bool EngineCachedPdf::OpenCachedPdf(Str pdfPath) {
    cachedPdf = str::Dup(pdfPath);
    pdfEngine = CreateEngineMupdfFromFile(cachedPdf, FileType::PDF, DpiGet(), nullptr);
    if (!pdfEngine) {
        return false;
    }
    CopyStateFromPdfEngine();
    return true;
}

EngineBase* EngineCachedPdf::Clone() {
    if (len(cachedPdf) == 0 || !file::Exists(cachedPdf)) {
        return nullptr;
    }
    EngineBase* inner = CreateEngineMupdfFromFile(cachedPdf, FileType::PDF, DpiGet(), nullptr);
    if (!inner) {
        return nullptr;
    }
    EngineCachedPdf* clone = NewEmpty();
    if (FilePath()) {
        clone->SetFilePath(FilePath());
    }
    clone->pdfEngine = inner;
    clone->cachedPdf = str::Dup(cachedPdf);
    clone->CopyStateFromPdfEngine();
    return clone;
}

// saving as .pdf writes the cached conversion; anything else copies the original
bool EngineCachedPdf::SaveFileAs(Str dstPath) {
    if (str::EndsWithI(dstPath, StrL(".pdf")) && len(cachedPdf) > 0) {
        return file::Copy(dstPath, cachedPdf, false);
    }
    Str srcPath = FilePath();
    return len(srcPath) > 0 && file::Copy(dstPath, srcPath, false);
}

static bool IsEngineMupdf(EngineBase* engine) {
    if (!engine) {
        return false;
    }
    return engine->kind == kindEngineMupdf;
}

bool EngineSupportsAnnotations(EngineBase* engine) {
    if (AnnotationsAreDisabled()) {
        return false;
    }
    if (!IsEngineMupdf(engine)) {
        return false;
    }
    return EngineMupdfIsPdf(engine);
}
