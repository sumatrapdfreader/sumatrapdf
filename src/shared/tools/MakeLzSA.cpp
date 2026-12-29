/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Pack files into the format defined in base/LzmaSimpleArchive.cpp.

#include "base/Base.h"
#include "base/ByteReaderWriter.h"
#include "base/File.h"
#include "base/DirScan.h"
#include "base/LzmaSimpleArchive.h"

#include <LzmaEnc.h>
#include <Bra.h>
#include <zlib.h> // for crc32

namespace lzsa {

constexpr int kLzmaMagicId = 0x41537a4c;
constexpr int kLzmaHeaderSize = 1 + LZMA_PROPS_SIZE;
// first byte of an entry stored as is
constexpr u8 kStoredMarker = (u8)-1;

// Store: for an archive that is compressed as a whole later, e.g. inside
// a .wasm the web server sends with brotli. Compressing twice gains nothing.
enum class Packing {
    Lzma,
    Store
};

static bool IsStored(const lzma::FileInfo* fi) {
    return fi->compressedSize > 0 && fi->compressedData[0] == kStoredMarker;
}

static bool Compress(const char* uncompressed, size_t uncompressedSize, char* compressed, size_t* compressedSize,
                     Packing packing) {
    ReportIf(*compressedSize < uncompressedSize + 1);
    if (*compressedSize < uncompressedSize + 1) return false;

    if (packing == Packing::Lzma && *compressedSize >= kLzmaHeaderSize) {
        ISzAlloc lzmaAlloc{[](ISzAllocPtr, size_t size) { return malloc(size); },
                           [](ISzAllocPtr, void* ptr) { free(ptr); }};
        CLzmaEncProps props;
        LzmaEncProps_Init(&props);

        // always apply the BCJ filter for speed (else two or three compression passes would be required)
        AutoFree<u8> bcj_enc(AllocArray<u8>((int)uncompressedSize));
        if (bcj_enc) {
            memcpy(bcj_enc, uncompressed, uncompressedSize);
            UInt32 x86State = Z7_BRANCH_CONV_ST_X86_STATE_INIT_VAL;
            Z7_BRANCH_CONV_ST_ENC(X86)(bcj_enc, uncompressedSize, 0, &x86State);
        }
        compressed[0] = bcj_enc ? 1 : 0;

        SizeT outSize = *compressedSize - kLzmaHeaderSize;
        SizeT propsSize = LZMA_PROPS_SIZE;
        SRes res =
            LzmaEncode((Byte*)compressed + kLzmaHeaderSize, &outSize, bcj_enc ? bcj_enc : (const Byte*)uncompressed,
                       uncompressedSize, &props, (Byte*)compressed + 1, &propsSize, true /* add EOS marker */, nullptr,
                       &lzmaAlloc, &lzmaAlloc);
        if (SZ_OK == res && propsSize == LZMA_PROPS_SIZE && outSize + kLzmaHeaderSize <= uncompressedSize) {
            *compressedSize = outSize + kLzmaHeaderSize;
            return true;
        }
    }

    compressed[0] = (char)kStoredMarker;
    memcpy(compressed + 1, uncompressed, uncompressedSize);
    *compressedSize = uncompressedSize + 1;
    return true;
}

static bool AppendEntry(str::Builder& data, str::Builder& content, Str filePath, Str inArchiveName, Packing packing,
                        lzma::FileInfo* fi = nullptr) {
    size_t nameLen = (size_t)len(inArchiveName);
    ReportIf(nameLen > UINT32_MAX - 25);
    u32 headerSize = 25 + (u32)nameLen;
    FILETIME ft = file::GetModificationTime(filePath);

    constexpr int kBufSize = 24;

    Str fileData = file::ReadFile(filePath);
    AutoCall freeFileData(free, (void*)fileData.s);
    if (!(u8*)fileData.s || (size_t)len(fileData) >= UINT32_MAX) {
        fprintf(stderr, "Failed to read \"%s\" for compression\n", CStrTemp(filePath));
        return false;
    }
    u32 fileDataCrc = crc32(0, (const u8*)fileData.s, (u32)len(fileData));
    size_t compressedSize = (size_t)len(fileData) + 1;
    AutoFree<char> buffer;
    const char* compressed = nullptr;
    // the previous archive could have been made with different packing
    bool samePacking = fi && IsStored(fi) == (packing == Packing::Store);
    if (samePacking && fi->uncompressedCrc32 == fileDataCrc && fi->uncompressedSize == (size_t)len(fileData)) {
        compressedSize = fi->compressedSize;
        compressed = (const char*)fi->compressedData;
    } else {
        buffer.Set((char*)malloc(compressedSize));
        if (!buffer || !Compress(fileData.s, (size_t)len(fileData), buffer, &compressedSize, packing)) {
            return false;
        }
        compressed = buffer;
    }

    ByteWriterLE meta(kBufSize);
    meta.Write32(headerSize);
    meta.Write32((u32)compressedSize);
    meta.Write32((u32)len(fileData));
    meta.Write32(fileDataCrc);
    meta.Write32(ft.dwLowDateTime);
    meta.Write32(ft.dwHighDateTime);
    ReportIf(meta.Size() != kBufSize);
    data.Append(meta.AsByteSlice());
    data.Append(inArchiveName);
    data.AppendChar('\0');
    return content.Append(Str((char*)compressed, (int)compressedSize));
}

// creates an archive from files (starting at index skipFiles);
// file paths may be relative to the current directory or absolute and
// may end in a colon followed by the desired path in the archive
// (this is required for absolute paths)
bool CreateArchive(Str archivePath, StrVec& files, Packing packing, size_t skipFiles = 0) {
    Str prevData = file::ReadFile(archivePath);
    AutoFree<char> prevDataFree(prevData.s);
    lzma::SimpleArchive prevArchive;
    if (!lzma::ParseSimpleArchive((const u8*)prevData.s, prevData.len, &prevArchive)) {
        prevArchive.filesCount = 0;
    }

    str::Builder data;
    str::Builder content;

    constexpr int kBufSize = 8;
    ByteWriterLE lzsaHeader(kBufSize);
    lzsaHeader.Write32(kLzmaMagicId);
    lzsaHeader.Write32((u32)(len(files) - (int)skipFiles));
    ReportIf(lzsaHeader.Size() != kBufSize);
    data.Append(lzsaHeader.AsByteSlice());

    for (int i = (int)skipFiles; i < len(files); i++) {
        Str filePath = files[i];
        Str sep = str::SliceFromCharLast(filePath, ':');
        TempStr utf8Name = str::DupTemp(sep ? Str(sep.s + 1) : filePath);
        if (sep) {
            filePath.len = (int)(sep.s - filePath.s);
        }

        str::TransCharsInPlace(utf8Name, StrL("/"), StrL("\\"));
        // the reader rejects the whole archive on such a name, so fail here instead
        if (!lzma::IsSafeEntryName(utf8Name)) {
            fprintf(stderr, "In-archive name must be a relative path without '.', '..' or ':': %s\n", utf8Name.s);
            return false;
        }

        int idx = GetIdxFromName(&prevArchive, utf8Name);
        lzma::FileInfo* fi = nullptr;
        if (idx != -1) fi = &prevArchive.files[idx];
        if (!AppendEntry(data, content, filePath, utf8Name, packing, fi)) return false;
    }

    Str hdr = ToStr(data);
    u32 headerCrc32 = crc32(0, (const u8*)hdr.s, (u32)hdr.len);
    ByteWriterLE buf(4);
    buf.Write32(headerCrc32);
    ReportIf(buf.Size() != 4);
    data.Append(buf.AsByteSlice());
    if (!data.Append(ToStr(content))) return false;

    Str d = ToStr(data);
    // unchanged archive: keep the old mtime so the build doesn't relink the exe.
    // str::Eq() stops at the first NUL, which an archive has in its header, so
    // compare the bytes: otherwise every archive stays at its first content
    if (d.len == prevData.len && MemEq(d.s, prevData.s, d.len)) {
        return true;
    }
    return file::WriteFile(archivePath, d);
}

// packs every file under dir (named relative to dir, e.g. dir/a/b.txt => a\b.txt)
// plus extraFiles given as <path>[:<in-archive name>]
bool CreateArchiveFromDir(Str archivePath, Str dir, StrVec& extraFiles, Packing packing) {
    StrVec files;
    int n = dir.len;
    DirIter di{dir};
    di.recurse = true;
    di.includeFiles = true;
    di.includeDirs = false;
    for (DirIterEntry* de : di) {
        Str path = de->filePath;
        Str archiveName = Str(path.s + n, path.len - n);
        if (archiveName && (archiveName.s[0] == '\\' || archiveName.s[0] == '/')) {
            archiveName = Str(archiveName.s + 1, archiveName.len - 1);
        }
        TempStr s = str::JoinTemp(path, StrL(":"), archiveName);
        files.Append(s);
    }
    for (Str f : extraFiles) {
        files.Append(f);
    }
    return CreateArchive(archivePath, files, packing, 0);
}

} // namespace lzsa

#define FailIf(cond, msg, ...)                  \
    if (cond) {                                 \
        fprintf(stderr, msg "\n", __VA_ARGS__); \
        return errorStep;                       \
    }

#if OS_WIN
static void MyParseCmdLine(WStr cmdLine, StrVec& args) {
    int nArgs = 0;
    WCHAR** argsArr = CommandLineToArgvW(cmdLine.s, &nArgs);
    for (int i = 0; i < nArgs; i++) {
        Str arg = ToUtf8Temp(argsArr[i]);
        args.Append(arg);
    }
    LocalFree((void*)argsArr);
}
#endif

int mainVerify(Str archivePath) {
    int errorStep = 1;
    Str fileData = file::ReadFile(archivePath);
    AutoFree freeFileData(fileData.s);
    FailIf(!(u8*)fileData.s, "Failed to read \"%s\"", archivePath.s);
    errorStep++;

    lzma::SimpleArchive lzsa;
    bool ok = lzma::ParseSimpleArchive((const u8*)fileData.s, fileData.len, &lzsa);
    FailIf(!ok, "\"%s\" is no valid LzSA file", archivePath.s);
    errorStep++;

    for (int i = 0; i < lzsa.filesCount; i++) {
        auto data = lzma::GetFileDataByIdx(&lzsa, i, nullptr);
        AutoCall freeData(free, (void*)data);
        FailIf(!data, "Failed to extract data for \"%s\"", lzsa.files[i].name.s);
        errorStep++;
    }

    printf("Verified all %d archive entries\n", lzsa.filesCount);
    return 0;
}

int printUsage(Str exeName) {
    int errorStep = 0;
    FailIf(true,
           "Usage:\n  %s <archive.lzsa>\n    verify archive\n  %s [-store] <archive.lzsa> <filename>[:<in-archive "
           "name>] [...]\n    "
           "create archive from files\n  %s [-store] <archive.lzsa> <dir> [<filename>[:<in-archive name>] ...]\n    "
           "create archive from directory (names relative to it) plus optional extra files\n  -store: don't compress "
           "the files",
           exeName.s, exeName.s, exeName.s);
}

int main(__unused int argc, __unused char** argv) {
#if OS_WIN && IS_DEBUG
    // report memory leaks on stderr
    _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
#endif

    StrVec args;
#if OS_WIN
    MyParseCmdLine(GetCommandLine(), args);
#else
    for (int i = 0; i < argc; i++) {
        args.Append(Str(argv[i]));
    }
#endif
    int errorStep = 1;

    auto exeName = path::GetBaseNameTemp(args[0]);

    // MakeLZSA -store ...
    lzsa::Packing packing = lzsa::Packing::Lzma;
    if (len(args) > 1 && str::Eq(args[1], StrL("-store"))) {
        packing = lzsa::Packing::Store;
        args.RemoveAt(1);
    }

    int nArgs = len(args);
    // first arg is exe path, the rest is
    if (nArgs < 2) {
        return printUsage(exeName);
    }

    Str archiveName = args[1];
    if (nArgs == 2 && file::Exists(archiveName)) {
        return mainVerify(archiveName);
    }

    if (nArgs < 3) {
        return printUsage(exeName);
    }
    errorStep++;

    // MakeLZSA out.lzsa <dir> [file[:name] ...]
    Str dir = args[2];
    if (dir::Exists(dir)) {
        StrVec extraFiles;
        for (int i = 3; i < nArgs; i++) {
            extraFiles.Append(args[i]);
        }
        bool ok = lzsa::CreateArchiveFromDir(archiveName, dir, extraFiles, packing);
        FailIf(!ok, "Failed to create \"%s\" from directory \"%s\"", archiveName.s, dir.s);
        return 0;
    }

    bool ok = lzsa::CreateArchive(archiveName, args, packing, 2);
    FailIf(!ok, "Failed to create \"%s\"", args[1].s);

    return 0;
}
