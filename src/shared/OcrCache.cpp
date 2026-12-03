/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Crypto.h"
#include "base/DirScan.h"
#include "base/File.h"
#include "base/Pixmap.h"

#include "gui/UIModels.h"
#include "AppTools.h"
#include "EngineBase.h"
#include "Ocr.h"
#include "OcrCache.h"

constexpr Str kOcrCacheExtension = StrL(".ocr");
constexpr i64 kMaxOcrEntryBytes = 8 * 1024 * 1024;
constexpr i64 kMaxOcrCacheBytes = 128 * 1024 * 1024;
constexpr int kMaxOcrCacheFiles = 4096;
constexpr i64 kMaxOcrAgeSec = 30LL * 24 * 60 * 60;
constexpr u32 kOcrCacheVersion = 2;

TempStr OcrCacheIdentityTemp(const OcrEngine& ocr) {
    if (IsExternalOcr(ocr.backend)) {
        // The Python installation can replace its models independently of the app.
        return {};
    }
    if (ocr.native) {
#if OS_WIN
        return fmt("windows:%s", ocr.language);
#elif OS_DARWIN
        return fmt("mac:%s", ocr.language);
#endif
    }
    str::Builder identity(GetTempArena());
    identity.Append(fmt("tesseract:%s:%s", ocr.language, ocr.dataDir));
    StrVec codes;
    Split(&codes, ocr.language, StrL("+"));
    for (Str code : codes) {
        auto model = path::JoinTemp(ocr.dataDir, str::JoinTemp(code, StrL(".traineddata")));
        i64 size = file::GetSize(model);
        u64 mtime = FileTimeToU64(file::GetModificationTime(model));
        if (size <= 0 || !mtime) {
            return {};
        }
        identity.Append(fmt(":%lld:%llu", size, mtime));
    }
    return identity.TakeStr();
}

TempStr OcrCachePathTemp(Str identity, const Pixmap& pixels, int pageNo) {
    if (!len(identity) || pixels.format != PixmapFormat::BGRA8) {
        return {};
    }
    TempStr dir = GetPathInAppDataDirTemp(StrL("ocr-cache"));
    if (!len(dir)) {
        return {};
    }
    auto* hash = NewSha1Hasher();
    Sha1Update(hash, fmt("%u:%d:%dx%d:%.2f:%s", kOcrCacheVersion, pageNo, pixels.width, pixels.height,
                         (double)pixels.xres, identity));
    int rowBytes = pixels.width * 4;
    if (pixels.stride == rowBytes) {
        Sha1Update(hash, Str((const char*)pixels.data, pixels.height * rowBytes));
    } else {
        for (int y = 0; y < pixels.height; y++) {
            Sha1Update(hash, Str((const char*)pixels.data + (size_t)y * pixels.stride, rowBytes));
        }
    }
    u8 digest[20];
    Sha1Finish(hash, digest);
    auto hex = str::MemToHexTemp(Str((const char*)digest, dimofi(digest)));
    return path::JoinTemp(dir, str::JoinTemp(hex, kOcrCacheExtension));
}

struct OcrCacheHeader {
    u32 version;
    u32 textBytes;
    u32 glyphs;
    u32 quads;
    u8 digest[20];
};

static_assert(sizeof(Rect) == 16 && sizeof(QuadF) == 32 && sizeof(OcrCacheHeader) == 36);

static i64 OcrCacheBytes(const OcrCacheHeader& header) {
    return sizeof(OcrCacheHeader) + (i64)header.textBytes +
           (i64)header.glyphs * (sizeof(Rect) + (header.quads ? sizeof(QuadF) : 0));
}

static bool DecodeOcrCache(Str bytes, PageText& result) {
    if (len(bytes) < (int)sizeof(OcrCacheHeader) || len(bytes) > kMaxOcrEntryBytes) {
        return false;
    }
    OcrCacheHeader header;
    memcpy(&header, bytes.s, sizeof(header));
    if (header.version != kOcrCacheVersion || header.quads > 1 || OcrCacheBytes(header) != len(bytes)) {
        return false;
    }
    Str body(bytes.s + sizeof(header), len(bytes) - (int)sizeof(header));
    u8 digest[20];
    CalcSHA1Digest(body, digest);
    if (memcmp(header.digest, digest, sizeof(digest))) {
        return false;
    }
    Str text(body.s, (int)header.textBytes);
    if (memchr(text.s, 0, len(text)) || Utf8CodepointCount(text) != (int)header.glyphs) {
        return false;
    }
    int glyphs = (int)header.glyphs;
    if (!glyphs) {
        return true;
    }
    result.text = str::Dup(text);
    result.coords = AllocArray<Rect>(glyphs);
    result.quads = header.quads ? AllocArray<QuadF>(glyphs) : nullptr;
    if (!result.text.s || !result.coords || (header.quads && !result.quads)) {
        FreePageText(&result);
        return false;
    }
    const char* data = body.s + header.textBytes;
    memcpy(result.coords, data, sizeof(Rect) * glyphs);
    if (result.quads) {
        memcpy(result.quads, data + sizeof(Rect) * glyphs, sizeof(QuadF) * glyphs);
    }
    result.nCodepoints = glyphs;
    return true;
}

bool ReadOcrCache(Str path, PageText& result) {
    if (!len(path)) {
        return false;
    }
    i64 size = file::GetSize(path);
    if (size < (i64)sizeof(OcrCacheHeader) || size > kMaxOcrEntryBytes ||
        FileAgeSec(file::GetModificationTime(path)) > kMaxOcrAgeSec) {
        return false;
    }
    Str bytes = file::ReadFile(path);
    bool ok = DecodeOcrCache(bytes, result);
    str::Free(bytes);
    if (ok) {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        file::SetModificationTime(path, now);
    }
    return ok;
}

struct OcrCacheFile {
    Str path;
    i64 size;
    u64 modified;
};

static void PruneOcrCache(Str directory) {
    static Mutex lock;
    ScopedMutex guard(&lock);
    Vec<OcrCacheFile> files;
    i64 total = 0;
    for (auto* entry : DirIter(directory)) {
        if (!str::EndsWith(entry->name, kOcrCacheExtension)) {
            continue;
        }
        if (entry->size < (i64)sizeof(OcrCacheHeader) || entry->size > kMaxOcrEntryBytes ||
            FileAgeSec(entry->modificationTime) > kMaxOcrAgeSec) {
            file::Delete(entry->filePath);
            continue;
        }
        VecAppend(files,
                  OcrCacheFile{str::DupTemp(entry->filePath), entry->size, FileTimeToU64(entry->modificationTime)});
        total += entry->size;
    }
    if (total <= kMaxOcrCacheBytes && len(files) <= kMaxOcrCacheFiles) {
        return;
    }
    VecSort(files, [](const OcrCacheFile* a, const OcrCacheFile* b) {
        return (a->modified > b->modified) - (a->modified < b->modified);
    });
    int count = len(files);
    for (const auto& entry : files) {
        if (total <= kMaxOcrCacheBytes && count <= kMaxOcrCacheFiles) {
            break;
        }
        if (file::Delete(entry.path)) {
            total -= entry.size;
            count--;
        }
    }
}

void WriteOcrCache(Str path, const PageText& result) {
    if (!len(path)) {
        return;
    }
    OcrCacheHeader header = {kOcrCacheVersion, (u32)len(result.text), (u32)result.nCodepoints, result.quads ? 1u : 0u};
    i64 size = OcrCacheBytes(header);
    if (size > kMaxOcrEntryBytes) {
        return;
    }
    AutoFree bytes(AllocArray<char>((int)size));
    if (!bytes) {
        return;
    }
    char* body = bytes.Get() + sizeof(header);
    if (header.glyphs) {
        memcpy(body, result.text.s, header.textBytes);
        char* data = body + header.textBytes;
        memcpy(data, result.coords, sizeof(Rect) * header.glyphs);
        if (result.quads) {
            memcpy(data + sizeof(Rect) * header.glyphs, result.quads, sizeof(QuadF) * header.glyphs);
        }
    }
    CalcSHA1Digest(Str(body, (int)size - (int)sizeof(header)), header.digest);
    memcpy(bytes.Get(), &header, sizeof(header));
    if (!dir::CreateForFile(path) || !file::WriteFileAtomic(path, Str(bytes.Get(), (int)size))) {
        return;
    }
    constexpr int kPruneEveryWrites = 32;
    constexpr i64 kLargeOcrEntryBytes = 512 * 1024;
    static AtomicInt writes;
    if (AtomicIntInc(&writes) % kPruneEveryWrites == 1 || size >= kLargeOcrEntryBytes) {
        PruneOcrCache(path::GetDirTemp(path));
    }
}
