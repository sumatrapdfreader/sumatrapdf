/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/Exif.h"
#include "base/Pixmap.h"

#if OS_WIN
#include "base/GdiPlusUtil.h"
#endif

#include "heic.h"

#include "AvifReader.h"

// Apply EXIF density so 100% zoom uses the photo's physical size.
static void ApplyExifDensity(Pixmap* px, const ExifParser& parser) {
    double dpiX = 0, dpiY = 0;
    if (!parser.GetFloatProp(ExifProp::XResolution, &dpiX) || !parser.GetFloatProp(ExifProp::YResolution, &dpiY) ||
        dpiX <= 0 || dpiY <= 0) {
        return;
    }
    // ResolutionUnit: 2 = inches (default), 3 = cm → convert to dpi.
    i64 unit = 2;
    parser.GetIntProp(ExifProp::ResolutionUnit, &unit);
    if (unit == 3) {
        dpiX *= 2.54;
        dpiY *= 2.54;
    }
    if (dpiX >= 1.0 && dpiX <= 10000.0) {
        px->xres = (float)dpiX;
    }
    if (dpiY >= 1.0 && dpiY <= 10000.0) {
        px->yres = (float)dpiY;
    }
}

Pixmap* PixmapFromAvifData(Str d) {
    heic_ctx* ctx = heic_ctx_new(nullptr, nullptr, nullptr, nullptr);
    if (!ctx) {
        return nullptr;
    }
    AutoCall freeCtx(heic_ctx_free, ctx);
    heic_doc* doc = heic_doc_open(ctx, (const u8*)d.s, (size_t)d.len);
    if (!doc) {
        return nullptr;
    }
    AutoCall closeDoc(heic_doc_close, doc);

    // Check decoder limits before allocating. Write into the final rows so
    // a large photo never needs a second full-size BGRA buffer.
    heic_image_info info{};
    if (heic_doc_output_size(doc, HEIC_FORMAT_BGRA) == 0 || heic_doc_info(doc, &info) != 0 || info.width > INT_MAX ||
        info.height > INT_MAX) {
        return nullptr;
    }
    Pixmap* px = AllocPixmap((int)info.width, (int)info.height, PixmapFormat::BGRA8);
    if (!px) {
        return nullptr;
    }
    size_t size = (size_t)px->stride * px->height;
    // A malformed container can report larger dimensions than its frame.
    // The decoder only writes the actual frame, including on success.
    memset(px->data, 0, size);
    if (heic_doc_decode_into(doc, HEIC_FORMAT_BGRA, px->data, size, px->stride) != 0) {
        FreePixmap(px);
        return nullptr;
    }

    // Match the EXIF density and orientation used by Windows image decoders.
    u8* exif = nullptr;
    size_t n = 0;
    if (heic_doc_exif(doc, &exif, &n) == 0 || !exif || n == 0) {
        return px;
    }

    ExifParser parser;
    if (parser.Parse(Str((const char*)exif, (int)n))) {
        ApplyExifDensity(px, parser);
#if OS_WIN
        i64 orient = 0;
        if (parser.GetIntProp(ExifProp::Orientation, &orient)) {
            px = PixmapApplyExifOrientation(px, (int)orient);
        }
#endif
    }
    heic_free(ctx, exif);
    return px;
}
