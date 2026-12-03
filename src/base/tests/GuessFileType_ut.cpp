/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/GuessFileType.h"
#include "base/TgaReader.h"

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

static FileTypeInfo infoFromBytes(const u8* d, int n) {
    return GuessFileInfoFromData(Str((char*)d, n));
}

static void pngTest() {
    // 1x2 PNG: signature + IHDR chunk
    static const u8 png[] = {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, // signature
        0,    0,   0,   13,  'I',  'H',  'D',  'R',  // IHDR chunk header
        0,    0,   0,   1,                           // width 1
        0,    0,   0,   2,                           // height 2
        8,    6,   0,   0,   0,                      // bit depth etc.
        0,    0,   0,   0,                           // crc (not validated)
    };
    FileTypeInfo fti = infoFromBytes(png, dimofi(png));
    utassert(fti.ft == FileType::Png);
    utassert(fti.imageDx == 1);
    utassert(fti.imageDy == 2);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);
    utassert(GuessFileTypeFromData(Str((char*)png, dimofi(png))) == FileType::Png);

    // APNG: same but with an acTL chunk (3 frames) after IHDR
    static const u8 apng[] = {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, // signature
        0,    0,   0,   13,  'I',  'H',  'D',  'R',  // IHDR chunk header
        0,    0,   0,   1,                           // width 1
        0,    0,   0,   2,                           // height 2
        8,    6,   0,   0,   0,                      // bit depth etc.
        0,    0,   0,   0,                           // crc
        0,    0,   0,   8,   'a',  'c',  'T',  'L',  // acTL chunk header
        0,    0,   0,   3,                           // num_frames 3
        0,    0,   0,   0,                           // num_plays
        0,    0,   0,   0,                           // crc
    };
    fti = infoFromBytes(apng, dimofi(apng));
    utassert(fti.ft == FileType::Png);
    utassert(fti.nImages == 3);
    utassert(fti.imageDx == 0 && fti.imageDy == 0);
    utassert(!fti.hasImageSize);
    // acTL declares 3 frames but there are no fcTL chunks, so no per-image sizes
    utassert(!fti.imageSizes);

    // APNG with 2 declared frames and an fcTL chunk (1x2 and 3x4) for each
    static const u8 apng2[] = {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, // signature
        0,    0,   0,   13,  'I',  'H',  'D',  'R',  // IHDR chunk header
        0,    0,   0,   1,                           // width 1
        0,    0,   0,   2,                           // height 2
        8,    6,   0,   0,   0,                      // bit depth etc.
        0,    0,   0,   0,                           // crc
        0,    0,   0,   8,   'a',  'c',  'T',  'L',  // acTL chunk header
        0,    0,   0,   2,                           // num_frames 2
        0,    0,   0,   0,                           // num_plays
        0,    0,   0,   0,                           // crc
        0,    0,   0,   12,  'f',  'c',  'T',  'L',  // first fcTL chunk
        0,    0,   0,   0,                           // sequence number
        0,    0,   0,   1,                           // width 1
        0,    0,   0,   2,                           // height 2
        0,    0,   0,   0,                           // crc
        0,    0,   0,   12,  'f',  'c',  'T',  'L',  // second fcTL chunk
        0,    0,   0,   1,                           // sequence number
        0,    0,   0,   3,                           // width 3
        0,    0,   0,   4,                           // height 4
        0,    0,   0,   0,                           // crc
    };
    FreeFileTypeInfo(&fti);
    fti = infoFromBytes(apng2, dimofi(apng2));
    utassert(fti.ft == FileType::Png);
    utassert(fti.nImages == 2);
    utassert(!fti.hasImageSize);
    utassert(fti.imageSizes);
    utassert(fti.imageSizes[0] == Size(1, 2));
    utassert(fti.imageSizes[1] == Size(3, 4));
    FreeFileTypeInfo(&fti);
}

static void gifTest() {
    // 3x2 GIF with a single frame
    static const u8 gif1[] = {
        'G',  'I', 'F',  '8', '9', 'a',             // signature
        3,    0,   2,    0,   0,   0,   0,          // logical screen descriptor
        0x2C, 0,   0,    0,   0,   3,   0, 2, 0, 0, // image descriptor 3x2
        0x02, 1,   0xAA, 0,                         // LZW min code size, 1 data sub-block, terminator
        0x3B,                                       // trailer
    };
    FileTypeInfo fti = infoFromBytes(gif1, dimofi(gif1));
    utassert(fti.ft == FileType::Gif);
    utassert(fti.imageDx == 3);
    utassert(fti.imageDy == 2);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);
    utassert(!fti.imageSizes);

    // same with two frames, the second 1x2
    static const u8 gif2[] = {
        'G',  'I', 'F',  '8', '9', 'a',             // signature
        3,    0,   2,    0,   0,   0,   0,          // logical screen descriptor
        0x2C, 0,   0,    0,   0,   3,   0, 2, 0, 0, // image descriptor 3x2
        0x02, 1,   0xAA, 0,                         // frame data
        0x2C, 0,   0,    0,   0,   1,   0, 2, 0, 0, // second image descriptor 1x2
        0x02, 1,   0xBB, 0,                         // frame data
        0x3B,                                       // trailer
    };
    fti = infoFromBytes(gif2, dimofi(gif2));
    utassert(fti.ft == FileType::Gif);
    utassert(fti.nImages == 2);
    utassert(fti.imageDx == 0 && fti.imageDy == 0);
    utassert(!fti.hasImageSize);
    utassert(fti.imageSizes);
    utassert(fti.imageSizes[0] == Size(3, 2));
    utassert(fti.imageSizes[1] == Size(1, 2));
    FreeFileTypeInfo(&fti);
}

static void bmpTest() {
    // 7x5 top-down BMP (negative height)
    u8 bmp[54] = {'B', 'M'};
    bmp[14] = 40; // BITMAPINFOHEADER size
    bmp[18] = 7;  // width
    // height -5, little-endian
    bmp[22] = 0xFB;
    bmp[23] = 0xFF;
    bmp[24] = 0xFF;
    bmp[25] = 0xFF;
    FileTypeInfo fti = infoFromBytes(bmp, dimofi(bmp));
    utassert(fti.ft == FileType::Bmp);
    utassert(fti.imageDx == 7);
    utassert(fti.imageDy == 5);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);

    // OS/2 bitmap array: "BA" array header, then a regular "BM" bitmap
    u8 ba[68] = {'B', 'A'};
    ba[14] = 'B';
    ba[15] = 'M';
    ba[28] = 40; // BITMAPINFOHEADER size
    ba[32] = 9;  // width
    ba[36] = 3;  // height
    fti = infoFromBytes(ba, dimofi(ba));
    utassert(fti.ft == FileType::Bmp);
    utassert(fti.imageDx == 9);
    utassert(fti.imageDy == 3);
    utassert(fti.hasImageSize);

    // OS/2 BITMAPCOREHEADER with u16 dimensions
    u8 core[26] = {'B', 'M'};
    core[14] = 12; // BITMAPCOREHEADER size
    core[18] = 9;  // width
    core[20] = 4;  // height
    fti = infoFromBytes(core, dimofi(core));
    utassert(fti.ft == FileType::Bmp);
    utassert(fti.imageDx == 9);
    utassert(fti.imageDy == 4);
    utassert(fti.hasImageSize);
}

static void icoTest() {
    // ICONDIR + one 16x32 ICONDIRENTRY (no image payload needed for size parse)
    u8 ico[6 + 16] = {};
    ico[2] = 1;  // type = ICO
    ico[4] = 1;  // count = 1
    ico[6] = 16; // width
    ico[7] = 32; // height
    FileTypeInfo fti = infoFromBytes(ico, dimofi(ico));
    utassert(fti.ft == FileType::Ico);
    utassert(fti.nImages == 1);
    utassert(fti.imageDx == 16);
    utassert(fti.imageDy == 32);
    utassert(fti.hasImageSize);

    // two sizes; 0 in the directory means 256
    u8 icoTwo[6 + (16 * 2)] = {};
    icoTwo[2] = 1;
    icoTwo[4] = 2;
    icoTwo[6] = 16;
    icoTwo[7] = 16;
    icoTwo[22] = 0; // width 256
    icoTwo[23] = 0; // height 256
    fti = infoFromBytes(icoTwo, dimofi(icoTwo));
    utassert(fti.ft == FileType::Ico);
    utassert(fti.nImages == 2);
    utassert(!fti.hasImageSize);
    utassert(fti.imageSizes);
    utassert(fti.imageSizes[0] == Size(16, 16));
    utassert(fti.imageSizes[1] == Size(256, 256));
    FreeFileTypeInfo(&fti);

    // PNG-in-ICO: directory says 0 (=256) but IHDR is 64x48
    u8 icoPng[6 + 16 + 24] = {};
    icoPng[2] = 1;
    icoPng[4] = 1;
    icoPng[6] = 0;
    icoPng[7] = 0;
    icoPng[18] = 22; // dwImageOffset = 22
    int pngOff = 22;
    icoPng[pngOff + 0] = 0x89;
    icoPng[pngOff + 1] = 'P';
    icoPng[pngOff + 2] = 'N';
    icoPng[pngOff + 3] = 'G';
    icoPng[pngOff + 4] = 0x0D;
    icoPng[pngOff + 5] = 0x0A;
    icoPng[pngOff + 6] = 0x1A;
    icoPng[pngOff + 7] = 0x0A;
    icoPng[pngOff + 12] = 'I';
    icoPng[pngOff + 13] = 'H';
    icoPng[pngOff + 14] = 'D';
    icoPng[pngOff + 15] = 'R';
    icoPng[pngOff + 19] = 64; // width 64 BE
    icoPng[pngOff + 23] = 48; // height 48 BE
    fti = infoFromBytes(icoPng, dimofi(icoPng));
    utassert(fti.ft == FileType::Ico);
    utassert(fti.nImages == 1);
    utassert(fti.imageDx == 64);
    utassert(fti.imageDy == 48);
    utassert(fti.hasImageSize);
}

static void jpegTest() {
    // SOF0 with height 2, width 3
    static const u8 jpg[] = {
        0xFF, 0xD8,             // SOI
        0xFF, 0xC0, 0x00, 0x11, // SOF0, segment length
        0x08,                   // precision
        0x00, 0x02,             // height 2
        0x00, 0x03,             // width 3
        0x00, 0x00, 0x00, 0x00, // padding so the parser can read past the marker
    };
    FileTypeInfo fti = infoFromBytes(jpg, dimofi(jpg));
    utassert(fti.ft == FileType::Jpeg);
    utassert(fti.imageDx == 3);
    utassert(fti.imageDy == 2);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);
    utassert(fti.orientation == 0);

    // same but with an EXIF APP1 segment carrying orientation 6,
    // which swaps the reported width/height
    static const u8 jpgExif[] = {
        0xFF, 0xD8,                                     // SOI
        0xFF, 0xE1, 0x00, 0x22,                         // APP1, segment length 34
        'E',  'x',  'i',  'f',  0, 0,                   // Exif header
        'I',  'I',  0x2A, 0,                            // TIFF header, little-endian
        8,    0,    0,    0,                            // IFD0 offset
        1,    0,                                        // 1 entry
        0x12, 0x01, 3,    0,    1, 0, 0, 0, 6, 0, 0, 0, // Orientation (short) 6
        0,    0,    0,    0,                            // no next IFD
        0xFF, 0xC0, 0x00, 0x11,                         // SOF0, segment length
        0x08,                                           // precision
        0x00, 0x02,                                     // height 2
        0x00, 0x03,                                     // width 3
        0x00, 0x00, 0x00, 0x00,                         // padding
    };
    fti = infoFromBytes(jpgExif, dimofi(jpgExif));
    utassert(fti.ft == FileType::Jpeg);
    utassert(fti.orientation == 6);
    utassert(fti.imageDx == 2);
    utassert(fti.imageDy == 3);
    utassert(fti.hasImageSize);

    // 0xff fill bytes before the SOF marker are allowed
    static const u8 jpgFill[] = {
        0xFF, 0xD8,             // SOI
        0xFF, 0xFF, 0xFF, 0xC0, // fill bytes, then SOF0
        0x00, 0x11,             // segment length
        0x08,                   // precision
        0x00, 0x02,             // height 2
        0x00, 0x03,             // width 3
        0x00, 0x00, 0x00, 0x00, // padding
    };
    fti = infoFromBytes(jpgFill, dimofi(jpgFill));
    utassert(fti.ft == FileType::Jpeg);
    utassert(fti.imageDx == 3);
    utassert(fti.imageDy == 2);
    utassert(fti.hasImageSize);
}

static void webpTest() {
    // lossless 4x3 WebP: VP8L stores width-1/height-1 as 14-bit values
    static const u8 webp[] = {
        'R',  'I',  'F',  'F',  18, 0, 0, 0, // RIFF header
        'W',  'E',  'B',  'P',               //
        'V',  'P',  '8',  'L',  5,  0, 0, 0, // VP8L chunk, size 5
        0x2F,                                // VP8L signature
        0x03, 0x80, 0x00, 0x00,              // (4-1) | (3-1) << 14, little-endian
        0x00,                                // padding to even chunk size
    };
    FileTypeInfo fti = infoFromBytes(webp, dimofi(webp));
    utassert(fti.ft == FileType::Webp);
    utassert(fti.imageDx == 4);
    utassert(fti.imageDy == 3);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);

    // animated WebP: VP8X with a 4x3 canvas and two ANMF frames (2x1 and 4x3)
    static const u8 webpAnim[] = {
        'R',  'I', 'F', 'F', 70, 0, 0, 0, // RIFF header
        'W',  'E', 'B', 'P',              //
        'V',  'P', '8', 'X', 10, 0, 0, 0, // VP8X chunk, size 10
        0x02, 0,   0,   0,                // flags (animation)
        3,    0,   0,                     // canvas width - 1
        2,    0,   0,                     // canvas height - 1
        'A',  'N', 'M', 'F', 16, 0, 0, 0, // first ANMF chunk, size 16
        0,    0,   0,   0,   0,  0,       // frame x, y
        1,    0,   0,                     // frame width - 1
        0,    0,   0,                     // frame height - 1
        0,    0,   0,   0,                // duration, flags
        'A',  'N', 'M', 'F', 16, 0, 0, 0, // second ANMF chunk, size 16
        0,    0,   0,   0,   0,  0,       // frame x, y
        3,    0,   0,                     // frame width - 1
        2,    0,   0,                     // frame height - 1
        0,    0,   0,   0,                // duration, flags
    };
    fti = infoFromBytes(webpAnim, dimofi(webpAnim));
    utassert(fti.ft == FileType::Webp);
    utassert(fti.nImages == 2);
    utassert(fti.imageDx == 0 && fti.imageDy == 0);
    utassert(!fti.hasImageSize);
    utassert(fti.imageSizes);
    utassert(fti.imageSizes[0] == Size(2, 1));
    utassert(fti.imageSizes[1] == Size(4, 3));

    // RIFF walk: EXIF + ICCP chunks, no image data needed
    static const u8 webpChunks[] = {
        'R', 'I', 'F', 'F', 40, 0, 0, 0, 'W', 'E', 'B', 'P', 'E', 'X', 'I', 'F', 8,   0,   0,   0,
        'I', 'I', 42,  0,   8,  0, 0, 0, 'I', 'C', 'C', 'P', 4,   0,   0,   0,   'a', 'c', 's', 'p',
    };
    Str chunkFile = Str((char*)webpChunks, dimofi(webpChunks));
    Str payload;
    utassert(FindWebpChunk(chunkFile, "EXIF", payload));
    utassert(payload.len == 8 && payload.s[0] == 'I' && payload.s[1] == 'I');
    utassert(FindWebpChunk(chunkFile, "ICCP", payload));
    utassert(payload.len == 4 && MemEq(payload.s, "acsp", 4));
    utassert(!FindWebpChunk(chunkFile, "XMP ", payload));
    utassert(!FindWebpChunk(Str((char*)webp, dimofi(webp)), "ICCP", payload));

    // EXIF chunk with orientation 6: raw TIFF (per spec) and with the
    // "Exif\0\0" prefix libvips / sharp write
    static const u8 webpExif[] = {
        'R',  'I',  'F', 'F', 38, 0, 0,   0,   'W', 'E', 'B', 'P', 'E', 'X',
        'I',  'F',  26,  0,   0,  0, 'I', 'I', 42,  0,   8,   0,   0,   0, // TIFF header, IFD0 at 8
        1,    0,                                                           // 1 entry
        0x12, 0x01, 3,   0,   1,  0, 0,   0,   6,   0,   0,   0,           // Orientation (short) 6
        0,    0,    0,   0,                                                // no next IFD
    };
    utassert(WebpExifOrientation(Str((char*)webpExif, dimofi(webpExif))) == 6);
    static const u8 webpExifPrefixed[] = {
        'R',  'I',  'F', 'F', 44, 0, 0, 0,   'W', 'E', 'B', 'P', 'E',
        'X',  'I',  'F', 32,  0,  0, 0, 'E', 'x', 'i', 'f', 0,   0, // prefix
        'I',  'I',  42,  0,   8,  0, 0, 0,                          // TIFF header, IFD0 at 8
        1,    0,                                                    // 1 entry
        0x12, 0x01, 3,   0,   1,  0, 0, 0,   6,   0,   0,   0,      // Orientation (short) 6
        0,    0,    0,   0,                                         // no next IFD
    };
    utassert(WebpExifOrientation(Str((char*)webpExifPrefixed, dimofi(webpExifPrefixed))) == 6);
    FreeFileTypeInfo(&fti);
}

static void tiffTest() {
    // little-endian TIFF, single 5x6 page
    static const u8 tif1[] = {
        'I',  'I',  0x2A, 0,                         // header
        8,    0,    0,    0,                         // first IFD offset
        2,    0,                                     // 2 entries
        0x00, 0x01, 3,    0, 1, 0, 0, 0, 5, 0, 0, 0, // ImageWidth (short) 5
        0x01, 0x01, 3,    0, 1, 0, 0, 0, 6, 0, 0, 0, // ImageLength (short) 6
        0,    0,    0,    0,                         // no next IFD
    };
    FileTypeInfo fti = infoFromBytes(tif1, dimofi(tif1));
    utassert(fti.ft == FileType::Tiff);
    utassert(fti.imageDx == 5);
    utassert(fti.imageDy == 6);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);

    // same with a second (empty) IFD chained at offset 38
    static const u8 tif2[] = {
        'I',  'I',  0x2A, 0,                         // header
        8,    0,    0,    0,                         // first IFD offset
        2,    0,                                     // 2 entries
        0x00, 0x01, 3,    0, 1, 0, 0, 0, 5, 0, 0, 0, // ImageWidth (short) 5
        0x01, 0x01, 3,    0, 1, 0, 0, 0, 6, 0, 0, 0, // ImageLength (short) 6
        38,   0,    0,    0,                         // next IFD at offset 38
        0,    0,                                     // second IFD: 0 entries
        0,    0,    0,    0,                         // no next IFD
    };
    fti = infoFromBytes(tif2, dimofi(tif2));
    utassert(fti.ft == FileType::Tiff);
    utassert(fti.nImages == 2);
    utassert(fti.imageDx == 0 && fti.imageDy == 0);
    utassert(!fti.hasImageSize);
    utassert(fti.imageSizes);
    utassert(fti.imageSizes[0] == Size(5, 6));
    utassert(fti.imageSizes[1] == Size(0, 0)); // second IFD has no dimension tags
    FreeFileTypeInfo(&fti);

    // a width entry whose values don't fit inline: the field holds the
    // offset of the values, the first of which is the width
    static const u8 tif3[] = {
        'I',  'I',  0x2A, 0,                          // header
        8,    0,    0,    0,                          // first IFD offset
        2,    0,                                      // 2 entries
        0x00, 0x01, 3,    0, 3, 0, 0, 0, 42, 0, 0, 0, // ImageWidth (short), 3 values at offset 42
        0x01, 0x01, 3,    0, 1, 0, 0, 0, 6,  0, 0, 0, // ImageLength (short) 6
        0,    0,    0,    0,                          // no next IFD
        0,    0,    0,    0,                          // padding
        5,    0,    7,    0, 9, 0,                    // width values at offset 42
    };
    fti = infoFromBytes(tif3, dimofi(tif3));
    utassert(fti.ft == FileType::Tiff);
    utassert(fti.imageDx == 5);
    utassert(fti.imageDy == 6);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);
}

static void jp2Test() {
    // raw JPEG 2000 codestream: SOC then SIZ with grid size minus offset
    static const u8 j2k[] = {
        0xFF, 0x4F, 0xFF, 0x51, // SOC + SIZ markers
        0x00, 0x29,             // Lsiz
        0x00, 0x00,             // Rsiz
        0,    0,    0,    5,    // Xsiz
        0,    0,    0,    7,    // Ysiz
        0,    0,    0,    1,    // XOsiz
        0,    0,    0,    2,    // YOsiz
    };
    FileTypeInfo fti = infoFromBytes(j2k, dimofi(j2k));
    utassert(fti.ft == FileType::Jp2);
    utassert(fti.imageDx == 4);
    utassert(fti.imageDy == 5);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);

    // JP2 container: signature box, ftyp, then jp2h > ihdr with height/width
    static const u8 jp2[] = {
        0,   0,   0,   12,   'j', 'P', ' ', ' ', 0x0D, 0x0A, 0x87, 0x0A,             // signature box
        0,   0,   0,   20,   'f', 't', 'y', 'p', 'j',  'p',  '2',  ' ',  0, 0, 0, 0, // ftyp
        'j', 'p', '2', ' ',                                                          //
        0,   0,   0,   30,   'j', 'p', '2', 'h',                                     // jp2h
        0,   0,   0,   22,   'i', 'h', 'd', 'r',                                     // ihdr
        0,   0,   0,   7,                                                            // height 7
        0,   0,   0,   5,                                                            // width 5
        0,   3,   7,   0x07, 0,   0,                                                 // nc, bpc, C, UnkC, IPR
    };
    fti = infoFromBytes(jp2, dimofi(jp2));
    utassert(fti.ft == FileType::Jp2);
    utassert(fti.imageDx == 5);
    utassert(fti.imageDy == 7);
    utassert(fti.hasImageSize);
}

static void heifTest() {
    // minimal 5x7 AVIF: ftyp, then meta > iprp > ipco > ispe
    static const u8 avif[] = {
        0, 0, 0, 16, 'f', 't', 'y', 'p', 'a', 'v', 'i', 'f', 0, 0, 0, 0, // ftyp
        0, 0, 0, 48, 'm', 'e', 't', 'a', 0,   0,   0,   0,               // meta (FullBox)
        0, 0, 0, 36, 'i', 'p', 'r', 'p',                                 // iprp
        0, 0, 0, 28, 'i', 'p', 'c', 'o',                                 // ipco
        0, 0, 0, 20, 'i', 's', 'p', 'e', 0,   0,   0,   0,               // ispe (FullBox)
        0, 0, 0, 5,                                                      // width 5
        0, 0, 0, 7,                                                      // height 7
    };
    FileTypeInfo fti = infoFromBytes(avif, dimofi(avif));
    utassert(fti.ft == FileType::Avif);
    utassert(fti.imageDx == 5);
    utassert(fti.imageDy == 7);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);

    // HEIC with a thumbnail ispe (2x3), the full-image ispe (5x7) and a
    // 90-degree irot, which swaps the reported width/height
    static const u8 heic[] = {
        0, 0, 0, 16, 'f', 't', 'y', 'p', 'h', 'e', 'i', 'c', 0, 0, 0, 0, // ftyp
        0, 0, 0, 77, 'm', 'e', 't', 'a', 0,   0,   0,   0,               // meta (FullBox)
        0, 0, 0, 65, 'i', 'p', 'r', 'p',                                 // iprp
        0, 0, 0, 57, 'i', 'p', 'c', 'o',                                 // ipco
        0, 0, 0, 20, 'i', 's', 'p', 'e', 0,   0,   0,   0,               // thumbnail ispe
        0, 0, 0, 2,                                                      // width 2
        0, 0, 0, 3,                                                      // height 3
        0, 0, 0, 20, 'i', 's', 'p', 'e', 0,   0,   0,   0,               // full-image ispe
        0, 0, 0, 5,                                                      // width 5
        0, 0, 0, 7,                                                      // height 7
        0, 0, 0, 9,  'i', 'r', 'o', 't', 1,                              // rotation: 90 degrees ccw
    };
    fti = infoFromBytes(heic, dimofi(heic));
    utassert(fti.ft == FileType::Heic);
    utassert(fti.imageDx == 7);
    utassert(fti.imageDy == 5);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);

    // the type from the ftyp brands: major brand, then the compatible ones
    // (each ftyp is size, "ftyp", major brand, minor version, compatible brands)
    struct {
        Str ftyp;
        FileType want;
    } brands[] = {
        // animated AVIF, as ffmpeg writes it
        {StrL("\0\0\0\x2c"
              "ftypavis\0\0\0\0avisavifmsf1iso8mif1miafMA1A"),
         FileType::Avif},
        {StrL("\0\0\0\x18"
              "ftypavio\0\0\0\0avifmif1"),
         FileType::Avif},
        // HEIF structure brand first, the codec among the compatible brands
        {StrL("\0\0\0\x18"
              "ftypmif1\0\0\0\0mif1avif"),
         FileType::Avif},
        {StrL("\0\0\0\x18"
              "ftypmif1\0\0\0\0mif1heic"),
         FileType::Heic},
        {StrL("\0\0\0\x18"
              "ftypmsf1\0\0\0\0msf1hevc"),
         FileType::Heic},
        {StrL("\0\0\0\x1c"
              "ftypmiaf\0\0\0\0mif1heicavif"),
         FileType::Avif},
        {StrL("\0\0\0\x14"
              "ftypmif1\0\0\0\0mif1"),
         FileType::Heic},
        // HEIC image sequence
        {StrL("\0\0\0\x18"
              "ftyphevc\0\0\0\0msf1hevc"),
         FileType::Heic},
        // MP4 videos, including AV1 ("av01"), aren't images
        {StrL("\0\0\0\x20"
              "ftypisom\0\0\x02\0isomiso2avc1mp41"),
         FileType::Unknown},
        {StrL("\0\0\0\x1c"
              "ftypiso6\0\0\0\0iso6av01mp41"),
         FileType::Unknown},
        // a brand past the box's end isn't one of its brands
        {StrL("\0\0\0\x14"
              "ftypiso6\0\0\0\0iso6"
              "avif"),
         FileType::Unknown},
    };
    for (auto& b : brands) {
        // followed by a free box, as a box after the ftyp
        char data[128]{};
        memcpy(data, b.ftyp.s, (size_t)b.ftyp.len);
        memcpy(data + b.ftyp.len,
               "\0\0\0\x08"
               "free",
               8);
        utassert(GuessFileTypeFromData(Str(data, b.ftyp.len + 8)) == b.want);
    }
}

static void jxlTest() {
    // raw codestream, small size header: ysize = (7+1)*8 = 64, ratio 1:1
    static const u8 jxl1[] = {0xFF, 0x0A, 0x4F, 0x02};
    FileTypeInfo fti = infoFromBytes(jxl1, dimofi(jxl1));
    utassert(fti.ft == FileType::Jxl);
    utassert(fti.imageDx == 64);
    utassert(fti.imageDy == 64);
    utassert(fti.hasImageSize);
    utassert(fti.nImages == 1);
    utassert(fti.orientation == 1);

    // ratio 2:1 (xsize 128, ysize 64) with orientation 6, which swaps
    // the reported width/height
    static const u8 jxl2[] = {0xFF, 0x0A, 0xCF, 0x2D};
    fti = infoFromBytes(jxl2, dimofi(jxl2));
    utassert(fti.ft == FileType::Jxl);
    utassert(fti.orientation == 6);
    utassert(fti.imageDx == 64);
    utassert(fti.imageDy == 128);
    utassert(fti.hasImageSize);

    // same 64x64 codestream in the ISO BMFF container (jxlc box)
    static const u8 jxlBmff[] = {
        0,   0,   0,   12,  'J', 'X', 'L', ' ', 0x0D, 0x0A, 0x87, 0x0A,             // signature box
        0,   0,   0,   20,  'f', 't', 'y', 'p', 'j',  'x',  'l',  ' ',  0, 0, 0, 0, // ftyp
        'j', 'x', 'l', ' ',                                                         //
        0,   0,   0,   12,  'j', 'x', 'l', 'c', 0xFF, 0x0A, 0x4F, 0x02,             // jxlc + codestream
    };
    fti = infoFromBytes(jxlBmff, dimofi(jxlBmff));
    utassert(fti.ft == FileType::Jxl);
    utassert(fti.imageDx == 64);
    utassert(fti.imageDy == 64);
    utassert(fti.hasImageSize);
}

static void tgaTest() {
    // header alone: 24-bit truecolor 64x32
    u8 tga[18 + 26] = {};
    tga[2] = 2;   // imageType: truecolor
    tga[12] = 64; // width
    tga[14] = 32; // height
    tga[16] = 24; // bitDepth
    FileTypeInfo fti = infoFromBytes(tga, 18);
    utassert(fti.ft == FileType::Tga);
    utassert(fti.imageDx == 64);
    utassert(fti.imageDy == 32);

    // an image type we don't support isn't sniffed as tga
    tga[2] = 5;
    utassert(infoFromBytes(tga, 18).ft == FileType::Unknown);

    // ... unless it has a v2 footer. Its signature is a fixed 18-byte field
    // holding the 17-char string plus a NUL, so it must be compared by
    // length, not strlen()'d
    memcpy(tga + 18 + 8, "TRUEVISION-XFILE.", 18);
    fti = infoFromBytes(tga, dimofi(tga));
    utassert(fti.ft == FileType::Tga);
    utassert(fti.imageDx == 64);
    utassert(fti.imageDy == 32);

    // a footer that isn't NUL-terminated is still a valid signature
    tga[18 + 8 + 17] = 0x8d;
    utassert(infoFromBytes(tga, dimofi(tga)).ft == FileType::Tga);

    tga[18 + 8] = 'X';
    utassert(infoFromBytes(tga, dimofi(tga)).ft == FileType::Unknown);

    // TgaReader has its own copy of the footer check, with the same pitfalls
    tga[18 + 8] = 'T';
    utassert(tga::HasSignature(Str((char*)tga, dimofi(tga))));
    tga[18 + 8] = 'X';
    utassert(!tga::HasSignature(Str((char*)tga, dimofi(tga))));
}

// issue 6159 / crash 2026-09-09-19-32-4dfd: a Windows EPS header whose 32-bit
static void svgTest() {
    Str svgs[] = {
        StrL("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\"/>"),
        StrL("\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<svg>\n</svg>"),
        // Inkscape
        StrL("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"no\"?>\n<!-- Created with Inkscape "
             "(http://www.inkscape.org/) -->\n\n<svg\n   width=\"210mm\"></svg>"),
        // a comment with '>' in it
        StrL("<!-- a > b -->\r\n<svg viewBox=\"0 0 1 1\"></svg>"),
        // Adobe Illustrator: a DOCTYPE declaring entities
        StrL("<?xml version=\"1.0\"?>\n<!-- Generator: Adobe Illustrator 10.0 -->\n<!DOCTYPE svg PUBLIC "
             "\"-//W3C//DTD SVG 1.0//EN\" \"http://www.w3.org/TR/2001/REC-SVG-20010904/DTD/svg10.dtd\" [\n"
             "\t<!ENTITY ns_svg \"http://www.w3.org/2000/svg\">\n]>\n<svg xmlns=\"&ns_svg;\"></svg>"),
        // a DOCTYPE with an internal subset, not naming svg
        StrL("<!DOCTYPE x [ <!ENTITY a \"b>\"> ]>\n<svg>"),
    };
    for (Str s : svgs) {
        utassert(GuessFileTypeFromData(s) == FileType::Svg);
    }
    Str notSvgs[] = {
        StrL("<html><body><svg></svg></body></html>"),
        StrL("<!DOCTYPE html>\n<svg></svg>"),
        StrL("<svgfoo></svgfoo>"),
        StrL("<?xml version=\"1.0\"?><root/>"),
        StrL("<!-- never closed <svg>"),
        StrL("<?xml version=\"1.0\"?>"),
        StrL("text <svg>"),
    };
    for (Str s : notSvgs) {
        utassert(GuessFileTypeFromData(s) != FileType::Svg);
    }
}

// psStart offset has the high bit set passed the "past the end" check as a
// negative int, then was indexed with as unsigned -> wild pointer read
static void epsTest() {
    u8 eps[128];
    memset(eps, 0x8d, sizeof(eps));
    eps[0] = 0xC5;
    eps[1] = 0xD0;
    eps[2] = 0xD3;
    eps[3] = 0xC6;
    // psStart = 0x8d8d8d1a: past the end, so unverifiable and assumed EPS.
    // used to be read back as a negative int and indexed with as unsigned
    utassert(infoFromBytes(eps, dimofi(eps)).ft == FileType::PS);
    // the repro file is 64 bytes, the smallest we sniff at all
    utassert(infoFromBytes(eps, 64).ft == FileType::PS);
    utassert(infoFromBytes(eps, 63).ft == FileType::Unknown);

    // psStart pointing at the postscript header
    static const char kPS[] = "%!PS-Adobe-3.0";
    int psStart = 64;
    memcpy(eps + psStart, kPS, dimofi(kPS) - 1);
    eps[4] = (u8)psStart;
    eps[5] = 0;
    eps[6] = 0;
    eps[7] = 0;
    utassert(infoFromBytes(eps, dimofi(eps)).ft == FileType::PS);

    // ... but not at something else
    eps[psStart] = 'x';
    utassert(infoFromBytes(eps, dimofi(eps)).ft == FileType::Unknown);
}

static void nonImageTest() {
    static const char pdf[] = "%PDF-1.4\nhello";
    FileTypeInfo fti = GuessFileInfoFromData(StrL(pdf));
    utassert(fti.ft == FileType::PDF);
    utassert(fti.imageDx == 0 && fti.imageDy == 0);
    utassert(!fti.hasImageSize);
    utassert(fti.nImages == 0);

    fti = GuessFileInfoFromData(StrL("no signature here at all"));
    utassert(fti.ft == FileType::Unknown);
    utassert(fti.nImages == 0);
}

static void extMapTest() {
    utassert(GuessFileTypeFromName(StrL("foo.pdf")) == FileType::PDF);
    utassert(GuessFileTypeFromName(StrL("foo.JP2")) == FileType::Jp2); // case-insensitive
    utassert(GuessFileTypeFromName(StrL("foo.epub")) == FileType::Epub);
    utassert(GuessFileTypeFromName(StrL("foo.tar")) == FileType::Tar);
    utassert(GuessFileTypeFromName(StrL("foo.ico")) == FileType::Ico);
    utassert(GuessFileTypeFromName(StrL("paper.dvi")) == FileType::Dvi);
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Dvi), StrL(".dvi")));
    static const u8 dvi[] = {247, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    utassert(GuessFileTypeFromData(Str((char*)dvi, dimofi(dvi))) == FileType::Dvi);
    static const u8 notDvi[] = {247, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    utassert(GuessFileTypeFromData(Str((char*)notDvi, dimofi(notDvi))) == FileType::Unknown);
    // CNKI formats, signatures per caj2pdf-rust
    utassert(GuessFileTypeFromName(StrL("paper.caj")) == FileType::Caj);
    utassert(GuessFileTypeFromName(StrL("paper.kdh")) == FileType::Caj);
    utassert(GuessFileTypeFromName(StrL("invoice.ofd")) == FileType::Ofd);
    utassert(GuessFileTypeFromData(StrL("CAJ\0\x01\x02")) == FileType::Caj);
    utassert(GuessFileTypeFromData(StrL("KDH 2.00 Copyright")) == FileType::Caj);
    utassert(GuessFileTypeFromData(StrL("HN\0\0\x90\x01")) == FileType::Caj);
    utassert(GuessFileTypeFromData(StrL("\xc8\0\0\0\x01")) == FileType::Caj);
    utassert(GuessFileTypeFromData(StrL("TEB\0\x01")) == FileType::Caj);
    utassert(GuessFileTypeFromData(StrL("HNxx text")) == FileType::Unknown);
    utassert(GuessFileTypeFromName(StrL("foo.unknown-ext")) == FileType::Unknown);
    // aliases of other formats (#1678)
    utassert(GuessFileTypeFromName(StrL("sample.ai")) == FileType::PDF);
    utassert(GuessFileTypeFromName(StrL("archive.ora")) == FileType::Cbz);
    utassert(GuessFileTypeFromName(StrL("doc.xod")) == FileType::Xps);
    utassert(GuessFileTypeFromName(StrL("scan.djv")) == FileType::DjVu);
    utassert(GuessFileTypeFromName(StrL("drawing.dwfx")) == FileType::Xps);
    // multi-dot / FB2 zip containers: longest registered suffix wins over bare .zip
    utassert(GuessFileTypeFromName(StrL("book.fb2.zip")) == FileType::Fb2z);
    utassert(GuessFileTypeFromName(StrL("book.fbz")) == FileType::Fb2z);
    utassert(GuessFileTypeFromName(StrL("book.fb2")) == FileType::Fb2);
    // the canonical extension is the first one registered for the type
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Jpeg), StrL(".jpg")));
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Mobi), StrL(".mobi")));
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Epub), StrL(".epub")));
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Fb2), StrL(".fb2")));
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Fb2z), StrL(".fb2z")));
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Docx), StrL(".docx")));
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Xlsx), StrL(".xlsx")));
    utassert(str::Eq(GetExtForFileTypeTemp(FileType::Pptx), StrL(".pptx")));
    utassert(IsOfficeFileType(FileType::Docx));
    utassert(IsOfficeFileType(FileType::Xlsx));
    utassert(IsOfficeFileType(FileType::Pptx));
    utassert(IsOfficeFileType(FileType::Hwpx));
    utassert(GuessFileTypeFromName(StrL("Report.DOCX")) == FileType::Docx);
    utassert(GuessFileTypeFromName(StrL("Presentation.ppt")) == FileType::Ppt);
    utassert(GuessFileTypeFromName(StrL("Document.wps")) == FileType::Wps);
    utassert(GuessFileTypeFromName(StrL("Document.hwpx")) == FileType::Hwpx);
    utassert(IsLegacyOfficeType(FileType::Doc));
    utassert(IsLegacyOfficeType(FileType::Dps));
    utassert(!IsOfficeFileType(FileType::Doc));
    utassert(!IsOfficeFileType(FileType::Xps));
    utassert(len(GetExtForFileTypeTemp(FileType::Unknown)) == 0);
}

static void hugeOffsetTest() {
    // fuzzed files whose offsets are near INT_MAX: bounds checks that compute
    // off + n overflow and let the read through (issue #6161)
    static const u8 tiffHugeIfdOff[] = {
        'M',  'M',  0,    0x2A, // header
        0x7F, 0xFF, 0xFF, 0xFF, // first IFD offset
        0,    0,
    };
    utassert(infoFromBytes(tiffHugeIfdOff, dimofi(tiffHugeIfdOff)).ft == FileType::Tiff);

    static const u8 tiffHugeValOff[] = {
        'M',  'M',  0,    0x2A,             // header
        0,    0,    0,    8,                // first IFD offset
        0,    1,                            // 1 entry
        0x01, 0x00, 0,    4,    0, 0, 0, 5, // ImageWidth (long), 5 values at...
        0x7F, 0xFF, 0xFF, 0xFF,             // ... offset 0x7FFFFFFF
    };
    utassert(infoFromBytes(tiffHugeValOff, dimofi(tiffHugeValOff)).ft == FileType::Tiff);

    static const u8 jxrHugeIfdOff[] = {
        'I',  'I',  0xBC, 0,    // header
        0xFF, 0xFF, 0xFF, 0x7F, // first IFD offset
        0,    0,
    };
    utassert(infoFromBytes(jxrHugeIfdOff, dimofi(jxrHugeIfdOff)).ft == FileType::Jxr);

    static const u8 icoHugeImgOff[] = {
        0,    0,    1,    0, // ICONDIR
        0xFF, 0xFF,          // 65535 entries
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, // entry 0, image data at 0x7FFFFFFF
    };
    FileTypeInfo fti = infoFromBytes(icoHugeImgOff, dimofi(icoHugeImgOff));
    utassert(fti.ft == FileType::Ico);
    FreeFileTypeInfo(&fti);
}

void GuessFileTypeTest() {
    extMapTest();
    pngTest();
    gifTest();
    bmpTest();
    icoTest();
    jpegTest();
    webpTest();
    tiffTest();
    jp2Test();
    heifTest();
    jxlTest();
    svgTest();
    nonImageTest();
    tgaTest();
    epsTest();
    hugeOffsetTest();
}
