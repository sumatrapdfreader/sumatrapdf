/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/ByteReaderWriter.h"

#include <LzmaDec.h>
#include <Bra.h>
#include "base/LzmaSimpleArchive.h"

/*
Implements extracting data from a simple archive format, made up by me.
For the description of the format, see comment below, above ParseSimpleArchive().
Archives are simple to create (in SumatraPDF, we used to use lzma.exe and a python script)
there's a tool for creating them in ../MakeLzSA.cpp

LzmaDecode and the x86 BCJ decoder come from ext/lzma/C (LzmaDec.c, Bra86.c) compiled into
base and SumatraPDF.exe — not from libsumatrapdf.dll (libarchive uses liblzma instead).
The installer must decompress IDR_EMBEDDED_PAK (which contains libsumatrapdf.dll) without
calling into that DLL.
*/

// 'LzSA' for "Lzma Simple Archive"
constexpr int kLzmaMagicId = 0x41537a4c;

namespace lzma {

struct ISzAllocatorAlloc : ISzAlloc {
    Arena* a;

    static void* AllocCb(ISzAllocPtr p, size_t size) {
        const auto* alloc = static_cast<const ISzAllocatorAlloc*>(p);
        return ::Alloc(alloc->a, size);
    }
    static void FreeCb(ISzAllocPtr p, void* address) {
        const auto* alloc = static_cast<const ISzAllocatorAlloc*>(p);
        ::Free(alloc->a, address);
    }

    explicit ISzAllocatorAlloc(Arena* a) {
        this->Alloc = AllocCb;
        this->Free = FreeCb;
        this->a = a;
    }
};

/* code adapted from https://gnunet.org/svn/gnunet/src/util/crypto_crc.c (public domain) */
static u32 crc_table[256];

static u32 lzma_crc32(u32 crc32, const u8* data, size_t data_len) {
    static const bool crc_table_ready = []() {
        u32 i, j;
        u32 h = 1;
        crc_table[0] = 0;
        for (i = 128; i; i >>= 1) {
            h = (h >> 1) ^ ((h & 1) ? 0xEDB88320 : 0);
            for (j = 0; j < 256; j += 2 * i) {
                crc_table[i + j] = crc_table[j] ^ h;
            }
        }
        return true;
    }();
    (void)crc_table_ready;

    crc32 = crc32 ^ 0xFFFFFFFF;
    while (data_len-- > 0) {
        crc32 = (crc32 >> 8) ^ crc_table[(crc32 ^ *data++) & 0xFF];
    }
    return crc32 ^ 0xFFFFFFFF;
}

// adapted from lzma/C/Lzma86Dec.c
// (main difference: the uncompressed size isn't stored in bytes 6 to 13)

constexpr int kLzmaHeaderSize = 1 + LZMA_PROPS_SIZE;

// the first compressed byte indicates whether compression is LZMA (0), LZMA+BJC (1) or none (-1)
static bool Decompress(const u8* compressed, size_t compressedSize, u8* uncompressed, size_t uncompressedSize,
                       Arena* a) {
    if (compressedSize < 1) {
        return false;
    }

    u8 usesX86Filter = compressed[0];
    // handle stored data
    if (usesX86Filter == (u8)-1) {
        if (uncompressedSize != compressedSize - 1) {
            return false;
        }
        memcpy(uncompressed, compressed + 1, compressedSize - 1);
        return true;
    }

    if (compressedSize < kLzmaHeaderSize || usesX86Filter > 1) {
        return false;
    }

    SizeT uncompressedSizeCmp = uncompressedSize;
    SizeT compressedSizeTmp = compressedSize - kLzmaHeaderSize;

    ISzAllocatorAlloc lzmaAlloc(a);
    ELzmaStatus status;
    u8* dest = uncompressed;
    u8* src = (u8*)(compressed + kLzmaHeaderSize);
    u8* propData = (u8*)(compressed + 1);
    int res = LzmaDecode(dest, &uncompressedSizeCmp, src, &compressedSizeTmp, propData, LZMA_PROPS_SIZE,
                         LZMA_FINISH_END, &status, &lzmaAlloc);

    if (SZ_OK != res || status != LZMA_STATUS_FINISHED_WITH_MARK) {
        logf("lzma::Decompress: LzmaDecode failed, res=%d status=%d, decoded %d of %d bytes, consumed %d of %d\n", res,
             (int)status, (int)uncompressedSizeCmp, (int)uncompressedSize, (int)compressedSizeTmp,
             (int)(compressedSize - kLzmaHeaderSize));
        return false;
    }
    if (uncompressedSizeCmp != uncompressedSize) {
        logf("lzma::Decompress: decoded %d bytes, expected %d\n", (int)uncompressedSizeCmp, (int)uncompressedSize);
        return false;
    }

    if (usesX86Filter) {
        UInt32 x86State = Z7_BRANCH_CONV_ST_X86_STATE_INIT_VAL;
        Z7_BRANCH_CONV_ST_DEC(X86)((Byte*)uncompressed, uncompressedSize, 0, &x86State);
    }

    return true;
}

/* archiveHeader points to the beginning of archive, which has a following format:

u32   magic_id 0x41537a4c ("LzSA' for "Lzma Simple Archive")
u32   number of files
for each file:
  u32        length of file metadata (from this field to file name's 0-terminator)
  u32        file size compressed
  u32        file size uncompressed
  u32        crc32 checksum of uncompressed data
  FILETIME   last modification time in Windows's FILETIME format (8 bytes)
  char[...]  file name, 0-terminated
u32   crc32 checksum of the header (i.e. data so far)
for each file:
  compressed file data (for each file, the first byte indicates the compression method)

Integers are little-endian.
*/

// magic_id + number of files
constexpr int kHeaderStartSize = 4 + 4;

// 4 * u32 + FILETIME + name
constexpr int kFileEntryMinSize = (4 * 4) + 8 + 1;

// callers join an entry name with a destination dir and write the file there,
// so it must be a relative path that stays inside it: no absolute or UNC path,
// no drive letter (C:x), no empty, "." or ".." component, and no ':' (which
// would also name an NTFS alternate stream)
bool IsSafeEntryName(Str name) {
    if (len(name) == 0) {
        return false;
    }
    const char* compStart = name.s;
    const char* end = name.s + name.len;
    for (const char* p = name.s;; p++) {
        bool atEnd = (p == end);
        if (!atEnd && (*p == ':' || *p == 0)) {
            return false;
        }
        if (!atEnd && *p != '\\' && *p != '/') {
            continue;
        }
        int n = (int)(p - compStart);
        if (n == 0) {
            return false;
        }
        if (compStart[0] == '.' && (n == 1 || (n == 2 && compStart[1] == '.'))) {
            return false;
        }
        if (atEnd) {
            return true;
        }
        compStart = p + 1;
    }
}

bool ParseSimpleArchive(const u8* archiveHeader, int dataLen, SimpleArchive* archiveOut) {
    if (dataLen < kHeaderStartSize) {
        return false;
    }

    ByteReader br(archiveHeader, dataLen);
    u32 magic_id = br.UInt32LE();
    if (magic_id != kLzmaMagicId) {
        return false;
    }

    u32 filesCount = br.UInt32LE();
    if (filesCount > dimof(archiveOut->files)) {
        return false;
    }
    archiveOut->filesCount = (int)filesCount;

    FileInfo* fi;
    for (u32 i = 0; i < filesCount; i++) {
        if (br.Offset() + kFileEntryMinSize > dataLen) {
            return false;
        }

        u32 fileHeaderSize = br.UInt32LE();
        if (fileHeaderSize < kFileEntryMinSize || fileHeaderSize > 1024) {
            return false;
        }
        int fileHdrSize = (int)fileHeaderSize;
        if (br.Offset() + fileHdrSize - 4 > dataLen) {
            return false;
        }

        fi = &archiveOut->files[i];
        fi->compressedSize = br.UInt32LE();
        fi->uncompressedSize = br.UInt32LE();
        fi->uncompressedCrc32 = br.UInt32LE();
        fi->ftModified.dwLowDateTime = br.UInt32LE();
        fi->ftModified.dwHighDateTime = br.UInt32LE();
        // the name fills the rest of the entry, then its NUL: no strlen on
        // bytes that haven't been checked yet
        int nameLen = fileHdrSize - kFileEntryMinSize;
        fi->name = Str((char*)archiveHeader + br.Offset(), nameLen);
        br.Skip(nameLen);
        if (br.Char() != '\0' || memchr(fi->name.s, 0, (size_t)nameLen)) {
            return false;
        }
        if (!IsSafeEntryName(fi->name)) {
            logf("lzma::ParseSimpleArchive: unsafe entry name '%s'\n", fi->name);
            return false;
        }
    }

    if (br.Offset() + 4 > dataLen) {
        return false;
    }

    int headerSize = br.Offset();
    u32 headerCrc32 = br.UInt32LE();
    u32 realCrc = lzma_crc32(0, archiveHeader, (u32)headerSize);
    if (headerCrc32 != realCrc) {
        return false;
    }

    for (u32 i = 0; i < filesCount; i++) {
        fi = &archiveOut->files[i];
        // overflow check
        if (fi->compressedSize > (u32)(dataLen - br.Offset())) {
            return false;
        }
        int compressedSize = (int)fi->compressedSize;
        fi->compressedData = archiveHeader + br.Offset();
        br.Skip(compressedSize);
    }

    return br.Offset() == dataLen;
}

int GetIdxFromName(SimpleArchive* archive, Str fileName) {
    for (int i = 0; i < archive->filesCount; i++) {
        if (str::Eq(archive->files[i].name, fileName)) {
            return i;
        }
    }
    return -1;
}

u8* GetFileDataByIdx(SimpleArchive* archive, int idx, Arena* a) {
    if (idx < 0 || idx >= archive->filesCount) {
        return nullptr;
    }

    FileInfo* fi = &archive->files[idx];
    if (fi->uncompressedSize > INT_MAX - 2) {
        return nullptr;
    }

    // over-allocate by 2 bytes and zero them so the result is always null-terminated
    size_t allocSize = (size_t)fi->uncompressedSize + 2;
    u8* uncompressed = (u8*)Alloc(a, allocSize);
    if (!uncompressed) {
        logf("lzma::GetFileDataByIdx: '%s': failed to allocate %d bytes\n", fi->name, (int)allocSize);
        return nullptr;
    }
    uncompressed[fi->uncompressedSize] = 0;
    uncompressed[fi->uncompressedSize + 1] = 0;

    bool ok = Decompress(fi->compressedData, fi->compressedSize, uncompressed, fi->uncompressedSize, a);
    if (!ok) {
        logf("lzma::GetFileDataByIdx: '%s': decompression failed, method byte %d, compressed %d bytes\n", fi->name,
             fi->compressedSize > 0 ? (int)fi->compressedData[0] : -1, (int)fi->compressedSize);
        Free(a, uncompressed);
        return nullptr;
    }

    u32 realCrc = lzma_crc32(0, (const u8*)uncompressed, fi->uncompressedSize);
    if (realCrc != fi->uncompressedCrc32) {
        logf("lzma::GetFileDataByIdx: '%s': crc32 mismatch, got 0x%08x, expected 0x%08x\n", fi->name, realCrc,
             fi->uncompressedCrc32);
        Free(a, uncompressed);
        return nullptr;
    }

    return uncompressed;
}

} // namespace lzma
