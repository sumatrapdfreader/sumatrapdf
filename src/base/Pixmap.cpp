/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/ByteReaderWriter.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "base/Pixmap.h"

// mirrors the pixels left to right, in place (CmdToggleMirror, #6221)
void FlipPixmapHorizontally(Pixmap* p) {
    int bpp = p ? PixmapBytesPerPixel(p->format) : 0;
    if (!p || !p->data || bpp == 0) {
        return;
    }
    for (int y = 0; y < p->height; y++) {
        u8* row = p->data + ((size_t)y * p->stride);
        u8* l = row;
        u8* r = row + ((size_t)(p->width - 1) * bpp);
        while (l < r) {
            for (int b = 0; b < bpp; b++) {
                std::swap(l[b], r[b]);
            }
            l += bpp;
            r -= bpp;
        }
    }
}

void CopyPixmapRows(Pixmap* dst, const u8* src, int srcStride) {
    size_t rowBytes = (size_t)dst->width * PixmapBytesPerPixel(dst->format);
    for (int y = 0; y < dst->height; y++) {
        memcpy(dst->data + (size_t)y * dst->stride, src + (size_t)y * srcStride, rowBytes);
    }
}

// create data for a .bmp file from this pixmap. The output matches the classic BMP
// format accepted by Windows LoadImage(..., LD_LOADFROMFILE): BITMAPFILEHEADER +
// BITMAPINFOHEADER + bottom-up 24bpp BGR rows.
Str PixmapToBmpFormat(const Pixmap* pixmap) {
    if (!pixmap || !pixmap->data || pixmap->width <= 0 || pixmap->height <= 0) {
        return {};
    }
    if (pixmap->format != PixmapFormat::BGRA8 && pixmap->format != PixmapFormat::BGR8 &&
        pixmap->format != PixmapFormat::RGBA8) {
        return {};
    }

    size_t w = (size_t)pixmap->width;
    size_t h = (size_t)pixmap->height;
    size_t rowStride = ((w * 3) + 3) & ~(size_t)3;
    size_t headerLen = 14 + 40;
    size_t bmpBytes = (rowStride * h) + headerLen;
    if (rowStride > UINT32_MAX || bmpBytes > INT_MAX || bmpBytes > UINT32_MAX) {
        return {};
    }

    ByteWriterLE w2((int)bmpBytes);
    str::Builder& bmpData = w2.d;
    w2.Write16(0x4d42); // "BM"
    w2.Write32((u32)bmpBytes);
    w2.Write16(0);
    w2.Write16(0);
    w2.Write32((u32)headerLen);

    w2.Write32(40); // BITMAPINFOHEADER size
    w2.Write32((u32)w);
    w2.Write32((u32)h);
    w2.Write16(1);  // planes
    w2.Write16(24); // bit count
    w2.Write32(0);  // BI_RGB
    w2.Write32((u32)(rowStride * h));
    w2.Write32(0);
    w2.Write32(0);
    w2.Write32(0);
    w2.Write32(0);

    size_t pixelBytes = rowStride * h;
    if (!bmpData.Reserve((int)bmpBytes)) {
        return {};
    }
    u8* dst = (u8*)bmpData.els + bmpData.len;
    memset(dst, 0, pixelBytes);
    int bpp = PixmapBytesPerPixel(pixmap->format);
    bool isRgba = pixmap->format == PixmapFormat::RGBA8;
    for (int y = pixmap->height - 1; y >= 0; y--) {
        const u8* src = pixmap->data + ((size_t)y * pixmap->stride);
        if (bpp == 3) {
            memcpy(dst, src, w * 3);
        } else if (isRgba) {
            u8* d = dst;
            for (int x = 0; x < pixmap->width; x++, src += 4, d += 3) {
                d[0] = src[2];
                d[1] = src[1];
                d[2] = src[0];
            }
        } else {
            u8* d = dst;
            for (int x = 0; x < pixmap->width; x++, src += 4, d += 3) {
                d[0] = src[0];
                d[1] = src[1];
                d[2] = src[2];
            }
        }
        dst += rowStride;
    }
    bmpData.len = (int)bmpBytes;
    bmpData.els[bmpData.len] = 0;

    return bmpData.TakeStr();
}

#if OS_WIN
Pixmap* AllocPixmapDIB(int w, int h) {
    if (w <= 0 || h <= 0) {
        return nullptr;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    u64 nBytes = (u64)w * (u64)h * 4;
    if (nBytes >= kLargeAllocationSize && gTryFreeCachedObjects) {
        gTryFreeCachedObjects(nBytes);
    }
    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if ((!hbmp || !bits) && nBytes >= kLargeAllocationSize && gFreeCachedObjects && gFreeCachedObjects() > 0) {
        DeleteObject(hbmp);
        bits = nullptr;
        hbmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    }
    if (!hbmp || !bits) {
        DeleteObject(hbmp);
        return nullptr;
    }
    Pixmap* p = new Pixmap();
    p->width = w;
    p->height = h;
    p->stride = w * 4;
    p->format = PixmapFormat::BGRA8;
    p->data = (u8*)bits;
    p->hbmp = hbmp;
    return p;
}

// Adopt an existing HBITMAP (and optional file mapping) into a Pixmap that owns them.
// If it's a DIB section, expose its pixels through data/stride/format; otherwise only
// carry the blittable handle.
Pixmap* PixmapFromHBITMAP(HBITMAP hbmp, Size size, HANDLE hMap) {
    if (!hbmp) {
        return nullptr;
    }
    Pixmap* p = new Pixmap();
    p->width = size.dx;
    p->height = size.dy;
    p->hbmp = hbmp;
    p->hMap = hMap;
    DIBSECTION ds{};
    if (GetObject(hbmp, sizeof(ds), &ds) == sizeof(ds) && ds.dsBm.bmBits) {
        p->stride = ds.dsBm.bmWidthBytes;
        p->data = (u8*)ds.dsBm.bmBits;
        // stride is the DIB's real byte width either way, so the memory
        // accounting stays right even when the pixels aren't ours to read
        int bpp = ds.dsBm.bmBitsPixel;
        p->format = PixmapFormat::Native;
        if (bpp == 24) {
            p->format = PixmapFormat::BGR8;
        } else if (bpp == 32) {
            p->format = PixmapFormat::BGRA8;
        }
        // Orientation follows the DIB. Pixel readers that care about orientation should
        // prefer the HBITMAP-based helpers, which handle it.
    }
    return p;
}

// alpha = 0xff on every pixel of a 32-bit pixmap
static void SetOpaqueAlpha(Pixmap* p) {
    for (int y = 0; y < p->height; y++) {
        u8* d = p->data + ((size_t)y * p->stride);
        for (int x = 0; x < p->width; x++, d += 4) {
            d[3] = 0xff;
        }
    }
}

Pixmap* PixmapCopyAs32bppDIB(const Pixmap* p) {
    if (!p || !p->hbmp || p->width <= 0 || p->height <= 0) {
        return nullptr;
    }
    Pixmap* dst = AllocPixmapDIB(p->width, p->height);
    if (!dst) {
        return nullptr;
    }
    bool ok = false;
    HDC dstDC = CreateCompatibleDC(nullptr);
    HDC srcDC = CreateCompatibleDC(nullptr);
    if (dstDC && srcDC) {
        HGDIOBJ prevDst = SelectObject(dstDC, dst->hbmp);
        HGDIOBJ prevSrc = SelectObject(srcDC, p->hbmp);
        if (prevDst && prevSrc) {
            ok = BitBlt(dstDC, 0, 0, p->width, p->height, srcDC, 0, 0, SRCCOPY) != 0;
            GdiFlush();
        }
        if (prevDst) {
            SelectObject(dstDC, prevDst);
        }
        if (prevSrc) {
            SelectObject(srcDC, prevSrc);
        }
    }
    DeleteDC(dstDC);
    DeleteDC(srcDC);
    if (!ok) {
        FreePixmap(dst);
        return nullptr;
    }
    // BitBlt leaves the alpha channel alone (i.e. at the zero CreateDIBSection
    // gave us), which would make the copy fully transparent
    SetOpaqueAlpha(dst);
    dst->xres = p->xres;
    dst->yres = p->yres;
    return dst;
}

Pixmap* PixmapFromRenderedBitmap(RenderedBitmap* rb) {
    if (!rb) {
        return nullptr;
    }
    Pixmap* p = PixmapFromHBITMAP(rb->hbmp, rb->size, rb->hMap);
    rb->hbmp = nullptr;
    rb->hMap = nullptr;
    delete rb;
    return p;
}

// The alpha in a DIB section is straight, not premultiplied: that is what PNG,
// CF_DIBV5 and GDI+ all expect of a 32bpp bitmap, and mupdf hands us
// premultiplied pixels. Undoing it here keeps the invariant in one place.
#endif

static void UnpremultiplyBgra(u8* d) {
    u32 a = d[3];
    if (a == 0 || a == 255) {
        return;
    }
    d[0] = (u8)std::min<u32>(255, (((u32)d[0] * 255) + (a / 2)) / a);
    d[1] = (u8)std::min<u32>(255, (((u32)d[1] * 255) + (a / 2)) / a);
    d[2] = (u8)std::min<u32>(255, (((u32)d[2] * 255) + (a / 2)) / a);
}

// a 32bpp straight-alpha DIB copy of a heap-backed BGR8 / RGBA8 / BGRA8 pixmap
static Pixmap* CopyHeapPixmapAsBgraDib(const Pixmap* px) {
    if (!px->data || PixmapBytesPerPixel(px->format) == 0) {
        return nullptr;
    }
    Pixmap* dib = AllocPixmapDIB(px->width, px->height);
    if (!dib) {
        return nullptr;
    }
    for (int y = 0; y < px->height; y++) {
        const u8* src = px->data + ((size_t)y * px->stride);
        u8* dst = dib->data + ((size_t)y * dib->stride);
        for (int x = 0; x < px->width; x++) {
            if (px->format == PixmapFormat::BGR8) {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                dst[3] = 0xff;
                src += 3;
            } else if (px->format == PixmapFormat::RGBA8) {
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                dst[3] = src[3];
                src += 4;
            } else {
                memcpy(dst, src, 4);
                src += 4;
            }
            if (px->premultiplied) {
                UnpremultiplyBgra(dst);
            }
            dst += 4;
        }
    }
    dib->xres = px->xres;
    dib->yres = px->yres;
    dib->hasAlpha = px->hasAlpha;
    return dib;
}

// Takes p. Returns it when its pixels already read as BGRA8; otherwise a
// 32bpp DIB copy (the engine renders a page with few colors to an 8-bit
// palette DIB, image engines decode to 24bpp) and p is freed.
Pixmap* PixmapToBgra(Pixmap* p) {
    if (!p) {
        return nullptr;
    }
    if (p->format == PixmapFormat::BGRA8 && p->data) {
        return p;
    }
#if OS_WIN
    Pixmap* dib = p->hbmp ? PixmapCopyAs32bppDIB(p) : CopyHeapPixmapAsBgraDib(p);
#else
    Pixmap* dib = CopyHeapPixmapAsBgraDib(p);
#endif
    FreePixmap(p);
    return dib;
}

#if OS_WIN
RenderedBitmap* RenderedBitmapFromPixmap(Pixmap* px) {
    if (!px) {
        return nullptr;
    }
    if (!px->hbmp) {
        if (!px->data) {
            FreePixmap(px);
            return nullptr;
        }
        Pixmap* dib = CopyHeapPixmapAsBgraDib(px);
        FreePixmap(px);
        if (!dib) {
            return nullptr;
        }
        px = dib;
    }
    auto* rb = new RenderedBitmap(px->hbmp, Size(px->width, px->height), px->hMap);
    px->hbmp = nullptr;
    px->hMap = nullptr;
    px->data = nullptr;
    FreePixmap(px);
    return rb;
}

// DIB-section-backed: GDI owns the pixels, free via the native handles
// frees a DIB-section-backed Pixmap's native handles (and its pixels).
void FreePixmapNativeBitmap(Pixmap* p) {
    if (!p) {
        return;
    }
    if (p->hbmp) {
        DeleteObject(p->hbmp);
        p->hbmp = nullptr;
    }
    if (p->hMap) {
        CloseHandle(p->hMap);
        p->hMap = nullptr;
    }
    p->data = nullptr;
}

// Shell / association icons carry transparency in a 1-bit AND mask or a 32bpp
// alpha channel. Gdiplus::Bitmap(HICON) drops that and leaves transparent
// pixels as opaque black, which then shows as a black square on the home page.
Pixmap* PixmapFromHICON(HICON hicon) {
    if (!hicon) {
        return nullptr;
    }
    ICONINFO ii{};
    if (!GetIconInfo(hicon, &ii)) {
        return nullptr;
    }
    BITMAP bm{};
    HBITMAP srcBmp = ii.hbmColor ? ii.hbmColor : ii.hbmMask;
    if (!srcBmp || GetObjectW(srcBmp, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        DeleteObject(ii.hbmColor);
        DeleteObject(ii.hbmMask);
        return nullptr;
    }
    int w = bm.bmWidth;
    int h = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
    if (h <= 0) {
        DeleteObject(ii.hbmColor);
        DeleteObject(ii.hbmMask);
        return nullptr;
    }

    Pixmap* px = AllocPixmapDIB(w, h);
    if (!px) {
        DeleteObject(ii.hbmColor);
        DeleteObject(ii.hbmMask);
        return nullptr;
    }
    memset(px->data, 0, (size_t)px->stride * (size_t)h);
    px->hasAlpha = true;

    HDC hdc = CreateCompatibleDC(nullptr);
    if (!hdc) {
        FreePixmap(px);
        DeleteObject(ii.hbmColor);
        DeleteObject(ii.hbmMask);
        return nullptr;
    }
    HGDIOBJ old = SelectObject(hdc, px->hbmp);
    DrawIconEx(hdc, 0, 0, hicon, w, h, 0, nullptr, DI_NORMAL);
    if (old) {
        SelectObject(hdc, old);
    }

    bool anyAlpha = false;
    for (int y = 0; y < h && !anyAlpha; y++) {
        const u8* d = px->data + ((size_t)y * px->stride);
        for (int x = 0; x < w; x++, d += 4) {
            if (d[3] != 0) {
                anyAlpha = true;
                break;
            }
        }
    }

    if (!anyAlpha && ii.hbmMask) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        Pixmap* mask = AllocPixmap(w, h, PixmapFormat::BGRA8);
        if (mask && mask->data) {
            GetDIBits(hdc, ii.hbmMask, 0, (UINT)h, mask->data, &bmi, DIB_RGB_COLORS);
            for (int y = 0; y < h; y++) {
                u8* d = px->data + ((size_t)y * px->stride);
                const u8* m = mask->data + ((size_t)y * mask->stride);
                for (int x = 0; x < w; x++, d += 4, m += 4) {
                    if (m[0] || m[1] || m[2]) {
                        d[0] = d[1] = d[2] = d[3] = 0;
                    } else {
                        d[3] = 255;
                    }
                }
            }
        }
        FreePixmap(mask);
    }

    DeleteDC(hdc);
    DeleteObject(ii.hbmColor);
    DeleteObject(ii.hbmMask);
    return px;
}

static bool BlitPixmapRegionComposited(Pixmap* p, HDC hdc, Rect target, Rect source);

static void SetBlitStretchMode(HDC hdc) {
    if (IsPrinterDC(hdc)) {
        SetStretchBltMode(hdc, COLORONCOLOR);
        return;
    }
    SetStretchBltMode(hdc, HALFTONE);
    SetBrushOrgEx(hdc, 0, 0, nullptr);
}

// Fills bmi's color table from a palette DIB section. Returns its bit depth,
// 0 if hbmp isn't a <= 8bpp DIB.
static int GetDibPalette(HBITMAP hbmp, BITMAPINFO* bmi) {
    DIBSECTION ds{};
    if (!hbmp || GetObject(hbmp, sizeof(ds), &ds) != sizeof(ds) || ds.dsBm.bmBitsPixel > 8) {
        return 0;
    }
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        return 0;
    }
    HGDIOBJ old = SelectObject(dc, hbmp);
    int n = 0;
    if (old) {
        n = (int)GetDIBColorTable(dc, 0, 1 << ds.dsBm.bmBitsPixel, bmi->bmiColors);
        SelectObject(dc, old);
    }
    DeleteDC(dc);
    if (n <= 0) {
        return 0;
    }
    bmi->bmiHeader.biClrUsed = n;
    return ds.dsBm.bmBitsPixel;
}

// A Native pixmap is a palette DIB (EngineMupdf renders low-color pages as
// 8bpp): send it at its own depth, or GDI reads 4x past its bits.
bool BlitPixmapDibBits(const Pixmap* p, HDC hdc, Rect target, Rect source) {
    auto* bmi = (BITMAPINFO*)AllocArrayTemp<u8>(sizeofi(BITMAPINFO) + (255 * sizeofi(RGBQUAD)));
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = p->width;
    bmi->bmiHeader.biHeight = -source.dy;
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biCompression = BI_RGB;
    int bpp = p->format == PixmapFormat::BGR8 ? 24 : 32;
    if (p->format == PixmapFormat::Native) {
        bpp = GetDibPalette(p->hbmp, bmi);
        if (bpp == 0) {
            return false;
        }
    }
    bmi->bmiHeader.biBitCount = (WORD)bpp;
    const u8* rows = p->data + ((size_t)source.y * p->stride);
    int n;
    // StretchDIBits even at 1:1 is what Xerox PCL turns into white stripes
    // (issue #919). SetDIBitsToDevice is a straight DIB transfer.
    if (target.dx == source.dx && target.dy == source.dy) {
        n = SetDIBitsToDevice(hdc, target.x, target.y, (DWORD)source.dx, (DWORD)source.dy, source.x, 0, 0,
                              (UINT)source.dy, rows, bmi, DIB_RGB_COLORS);
    } else {
        SetBlitStretchMode(hdc);
        n = StretchDIBits(hdc, target.x, target.y, target.dx, target.dy, source.x, 0, source.dx, source.dy, rows, bmi,
                          DIB_RGB_COLORS, SRCCOPY);
    }
    return n != GDI_ERROR && n != 0;
}

bool BlitPixmapRegion(Pixmap* p, HDC hdc, Rect target, Rect source) {
    if (!p || !p->data || target.IsEmpty() || source.IsEmpty()) {
        return false;
    }
    // a pixmap that carries real transparency (an image with an alpha channel,
    // or a PDF page rendered with a transparent backdrop) has to be blended
    // with what's underneath, or SRCCOPY paints its transparent parts black
    // (issues #5844, #1809). DIB-backed pages used to skip this and BitBlt.
    if (p->hasAlpha && p->format == PixmapFormat::BGRA8) {
        return BlitPixmapRegionComposited(p, hdc, target, source);
    }
    source = Rect(0, 0, p->width, p->height).Intersect(source);
    if (source.IsEmpty()) {
        return false;
    }
    bool sameSize = target.dx == source.dx && target.dy == source.dy;
    // printer: send DIB bits, not StretchBlt. screen DIB: BitBlt is faster
    if (p->hbmp && !(IsPrinterDC(hdc) && sameSize)) {
        HDC bmpDC = CreateCompatibleDC(hdc);
        if (!bmpDC) {
            return false;
        }
        HGDIOBJ oldBmp = SelectObject(bmpDC, p->hbmp);
        bool ok = false;
        if (oldBmp && sameSize) {
            ok = BitBlt(hdc, target.x, target.y, target.dx, target.dy, bmpDC, source.x, source.y, SRCCOPY) != 0;
        } else if (oldBmp) {
            SetBlitStretchMode(hdc);
            ok = StretchBlt(hdc, target.x, target.y, target.dx, target.dy, bmpDC, source.x, source.y, source.dx,
                            source.dy, SRCCOPY) != 0;
        }
        if (oldBmp) {
            SelectObject(bmpDC, oldBmp);
        }
        DeleteDC(bmpDC);
        return ok;
    }
    return BlitPixmapDibBits(p, hdc, target, source);
}

bool BlitPixmap(Pixmap* p, HDC hdc, Rect target) {
    if (!p || !p->data) {
        return false;
    }
    return BlitPixmapRegion(p, hdc, target, Rect(0, 0, p->width, p->height));
}

#endif

static inline u8 BlendOver(u8 src, u8 dst, u32 srcAlpha, bool premultiplied) {
    u32 inv = 255 - srcAlpha;
    u32 s = premultiplied ? src : (((u32)src * srcAlpha) + 127) / 255;
    return (u8)std::min<u32>(255, s + ((((u32)dst * inv) + 127) / 255));
}

#if OS_WIN
static bool IsPaletteDib(HBITMAP hbmp) {
    DIBSECTION ds{};
    return hbmp && GetObject(hbmp, sizeof(ds), &ds) == sizeof(ds) && ds.dsBm.bmBitsPixel <= 8;
}

// Takes p. Returns an opaque 24bpp BGR8 copy, transparency composited over white:
// 3/4 the memory of 32bpp, for cached thumbnails and print bands. BGR8, and
// palette DIBs (smaller still), are returned as is; so is p when the copy can't
// be allocated.
#endif

Pixmap* PixmapToBgr(Pixmap* p) {
    if (!p || p->format == PixmapFormat::BGR8) {
        return p;
    }
    if (p->format == PixmapFormat::Native || !p->data) {
#if OS_WIN
        if (IsPaletteDib(p->hbmp)) {
            return p;
        }
        Pixmap* bgra = PixmapCopyAs32bppDIB(p);
        FreePixmap(p);
        if (!bgra) {
            return nullptr;
        }
        p = bgra;
#else
        return p;
#endif
    }

    Pixmap* res = AllocPixmap(p->width, p->height, PixmapFormat::BGR8);
    if (!res) {
        return p;
    }
    bool isRgba = p->format == PixmapFormat::RGBA8;
    for (int y = 0; y < p->height; y++) {
        const u8* s = p->data + ((size_t)y * p->stride);
        u8* d = res->data + ((size_t)y * res->stride);
        for (int x = 0; x < p->width; x++, s += 4, d += 3) {
            u8 b = isRgba ? s[2] : s[0];
            u8 g = s[1];
            u8 r = isRgba ? s[0] : s[2];
            if (p->hasAlpha) {
                b = BlendOver(b, 255, s[3], p->premultiplied);
                g = BlendOver(g, 255, s[3], p->premultiplied);
                r = BlendOver(r, 255, s[3], p->premultiplied);
            }
            d[0] = b;
            d[1] = g;
            d[2] = r;
        }
    }
    res->xres = p->xres;
    res->yres = p->yres;
    FreePixmap(p);
    return res;
}

// Like BlitPixmap(), but honours the source alpha. BlitPixmap() is a straight
// SRCCOPY, which paints the transparent parts of an icon black; anything drawn
// over an arbitrary background (toolbar icons on the home page) needs this.
//
// The compositing is done by hand rather than with AlphaBlend() or GDI+:
// msimg32 and GdiPlusUtil are linked into SumatraPDF.exe but not into the other
// consumers of base (PdfFilter, PdfPreview, ...). Reading the destination back
// costs a BitBlt, which is nothing at icon sizes.
//
// Only 1:1 blits are composited; a scaling blit falls back to the opaque path.
#if OS_WIN
bool BlitPixmapAlpha(Pixmap* p, HDC hdc, Rect target) {
    if (!p || !p->data || target.IsEmpty()) {
        return false;
    }
    bool sameSize = (target.dx == p->width) && (target.dy == p->height);
    if (p->format != PixmapFormat::BGRA8 || !sameSize) {
        return BlitPixmap(p, hdc, target);
    }
    return BlitPixmapRegionComposited(p, hdc, target, Rect(0, 0, p->width, p->height));
}

// Draw a region of an alpha-carrying pixmap, blending over what's already on
// the target so the document background - a solid colour, or the checkered
// pattern - shows through the transparent parts (issue #5844).
//
// Hand-rolled for the same reason as BlitPixmapAlpha: msimg32's AlphaBlend()
// isn't linked into every consumer of base. Unlike that one this has to handle
// a scaling blit, because a stale tile is stretched while the new one renders.
// The sampling is nearest-neighbour, which is all a stretched stale tile is.
static bool BlitPixmapRegionComposited(Pixmap* p, HDC hdc, Rect target, Rect source) {
    source = Rect(0, 0, p->width, p->height).Intersect(source);
    if (source.IsEmpty()) {
        return false;
    }
    int dx = target.dx;
    int dy = target.dy;
    Pixmap* dst = AllocPixmapDIB(dx, dy);
    if (!dst) {
        return false;
    }
    bool ok = false;
    HDC memDC = CreateCompatibleDC(hdc);
    if (memDC) {
        HGDIOBJ prev = SelectObject(memDC, dst->hbmp);
        if (prev) {
            // read the background, blend the source over it, put it back
            BitBlt(memDC, 0, 0, dx, dy, hdc, target.x, target.y, SRCCOPY);
            GdiFlush();
            for (int y = 0; y < dy; y++) {
                int sy = (dy == source.dy) ? y : (int)(((i64)y * source.dy) / dy);
                const u8* srcRow = p->data + ((size_t)(source.y + sy) * p->stride);
                u8* d = dst->data + ((size_t)y * dst->stride);
                for (int x = 0; x < dx; x++, d += 4) {
                    int sx = (dx == source.dx) ? x : (int)(((i64)x * source.dx) / dx);
                    const u8* s = srcRow + ((size_t)(source.x + sx) * 4);
                    u32 a = s[3];
                    if (a == 0) {
                        continue;
                    }
                    if (a == 255) {
                        d[0] = s[0];
                        d[1] = s[1];
                        d[2] = s[2];
                        continue;
                    }
                    d[0] = BlendOver(s[0], d[0], a, p->premultiplied);
                    d[1] = BlendOver(s[1], d[1], a, p->premultiplied);
                    d[2] = BlendOver(s[2], d[2], a, p->premultiplied);
                }
            }
            GdiFlush();
            ok = BitBlt(hdc, target.x, target.y, dx, dy, memDC, 0, 0, SRCCOPY) != 0;
            SelectObject(memDC, prev);
        }
        DeleteDC(memDC);
    }
    FreePixmap(dst);
    return ok;
}

#endif

static bool SkipRecolorPixel(int x, int y, Vec<Rect>* skipRects) {
    if (skipRects) {
        for (Rect& r : *skipRects) {
            if (r.Contains(x, y)) {
                return true;
            }
        }
    }
    return false;
}

static int Mul255(int a, int b) {
    int n = (a * b) + 128;
    n += n >> 8;
    return n >> 8;
}

// 0 up to `from`, 255 from `to` on, linear in between
static int Ramp255(int v, int from, int to) {
    if (v <= from) {
        return 0;
    }
    if (v >= to) {
        return 255;
    }
    return ((v - from) * 255) / (to - from);
}

// link ink is blue (a pale blue fill is not), not too dark, not near paper
constexpr int kLinkBlueFrom = 32;
constexpr int kLinkBlueTo = 64;
constexpr int kLinkDarkFrom = 64;
constexpr int kLinkDarkTo = 96;
constexpr int kLinkLightFrom = 224;
constexpr int kLinkLightTo = 240;

// How much of a pixel (B,G,R) is link ink, 0..255. Ramps, not cutoffs: JPEG
// noise in a pale blue fill straddled a cutoff pixel by pixel, which turned
// the fill into a checkerboard of link and page colors (#6313)
static int LinkWeight(const u8* pixel) {
    int maxRG = pixel[2] > pixel[1] ? pixel[2] : pixel[1];
    int lum = (pixel[0] + pixel[1] + pixel[2]) / 3;
    int w = Ramp255(pixel[0] - maxRG, kLinkBlueFrom, kLinkBlueTo);
    w = Mul255(w, Ramp255(pixel[0], kLinkDarkFrom, kLinkDarkTo));
    w = Mul255(w, 255 - Ramp255(lum, kLinkLightFrom, kLinkLightTo));
    return w;
}

// Maps black-on-white pixels to textColor-on-bgColor (interpolating the rest),
// turns blue-ish "link" pixels into linkColor, and leaves skipRects alone.
// Pixel bytes are B,G,R[,A]; rows are stride bytes apart.
static void RecolorPixels(u8* data, int w, int h, size_t stride, int bpp, Color textColor, Color bgColor,
                          Color linkColor, Vec<Rect>* skipRects) {
    byte linkR = 0, linkG = 0, linkB = 0;
    UnpackColor(linkColor, linkR, linkG, linkB);
    byte textR, textG, textB, bgR, bgG, bgB;
    UnpackColor(textColor, textR, textG, textB);
    UnpackColor(bgColor, bgR, bgG, bgB);
    const int base[4] = {textB, textG, textR, 0};
    const int diff[4] = {(int)bgB - textB, (int)bgG - textG, (int)bgR - textR, 255};
    const int linkBase[3] = {linkB, linkG, linkR};
    const int linkDiff[3] = {(int)bgB - linkB, (int)bgG - linkG, (int)bgR - linkR};
    int nChannels = std::min(bpp, 4);
    for (int y = 0; y < h; y++) {
        u8* pixel = data + ((size_t)y * stride);
        for (int x = 0; x < w; x++, pixel += bpp) {
            if (SkipRecolorPixel(x, y, skipRects)) {
                continue;
            }
            int linkW = linkColor ? LinkWeight(pixel) : 0;
            // link ink fades to bg by its R/G coverage, like text does
            int rg = ((int)pixel[1] + pixel[2]) / 2;
            for (int i = 0; i < nChannels; i++) {
                int page = base[i] + Mul255(pixel[i], diff[i]);
                if (linkW > 0 && i < 3) {
                    int link = linkBase[i] + Mul255(rg, linkDiff[i]);
                    page += Mul255(linkW, link - page);
                }
                pixel[i] = (u8)page;
            }
        }
    }
}

// same, for an HBITMAP: in place for mapped 24/32-bit DIBs, via the palette
// for 8-bit ones, else through GetDIBits/SetDIBits
#if OS_WIN
static void RecolorHbitmap(HBITMAP hbmp, Color textColor, Color bgColor, Color linkColor, Vec<Rect>* skipRects) {
    DIBSECTION info{};
    int ret = GetObject(hbmp, sizeof(info), &info);
    ReportIf(ret < sizeof(info.dsBm));
    int w = info.dsBm.bmWidth;
    int h = info.dsBm.bmHeight;
    u8* bits = (u8*)info.dsBm.bmBits;
    int bitsPixel = info.dsBm.bmBitsPixel;

    if (ret >= sizeof(info.dsBm) && bits && (bitsPixel == 32 || bitsPixel == 24) &&
        info.dsBm.bmWidthBytes >= w * bitsPixel / 8) {
        RecolorPixels(bits, w, h, info.dsBm.bmWidthBytes, bitsPixel / 8, textColor, bgColor, linkColor, skipRects);
        return;
    }

    if (sizeof(info) == ret && info.dsBmih.biBitCount && info.dsBmih.biBitCount <= 8) {
        ReportIf(info.dsBmih.biBitCount != 8);
        RGBQUAD palette[256];
        HDC hDC = CreateCompatibleDC(nullptr);
        if (!hDC) {
            return;
        }
        HGDIOBJ oldBmp = SelectObject(hDC, hbmp);
        uint num = GetDIBColorTable(hDC, 0, dimof(palette), palette);
        // RGBQUAD is B,G,R,reserved: the same layout a 32-bit pixel has
        RecolorPixels((u8*)palette, (int)num, 1, sizeof(palette), 4, textColor, bgColor, linkColor, nullptr);
        if (num > 0) {
            SetDIBColorTable(hDC, 0, num, palette);
        }
        SelectObject(hDC, oldBmp);
        DeleteDC(hDC);
        return;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC hDC = CreateCompatibleDC(nullptr);
    if (!hDC) {
        return;
    }
    size_t stride = (size_t)w * 4;
    AutoFree<u8> bmpData((u8*)malloc(stride * h));
    if (!bmpData) {
        ReportIf(true);
        DeleteDC(hDC);
        return;
    }
    if (GetDIBits(hDC, hbmp, 0, h, bmpData, &bmi, DIB_RGB_COLORS)) {
        RecolorPixels(bmpData, w, h, stride, 4, textColor, bgColor, linkColor, skipRects);
        SetDIBits(hDC, hbmp, 0, h, bmpData, &bmi, DIB_RGB_COLORS);
    }
    DeleteDC(hDC);
}

#endif

// The night light's multipliers, in 1/256ths: at full strength white becomes
// (255, 205, 115), candle-like; halfway a soft cream. From the SumatraPDF+
// fork (tinypocket).
static void WarmFactors(int strength, int& g, int& b) {
    strength = std::clamp(strength, 0, 100);
    g = 256 - strength * 51 / 100;
    b = 256 - strength * 140 / 100;
}

// pixel bytes are B,G,R[,A], or R,G,B,A when rgba
static void WarmPixels(u8* data, int w, int h, size_t stride, int bpp, bool rgba, int g, int b) {
    int bi = rgba ? 2 : 0;
    for (int y = 0; y < h; y++) {
        u8* pixel = data + ((size_t)y * stride);
        for (int x = 0; x < w; x++, pixel += bpp) {
            pixel[bi] = (u8)((pixel[bi] * b) >> 8);
            pixel[1] = (u8)((pixel[1] * g) >> 8);
        }
    }
}

#if OS_WIN
// in place for mapped 24/32-bit DIBs, via the palette for 8-bit ones (a page
// with few colors), else through GetDIBits/SetDIBits
static void WarmHbitmap(HBITMAP hbmp, int g, int b) {
    DIBSECTION info{};
    int ret = GetObject(hbmp, sizeof(info), &info);
    if (ret < (int)sizeof(info.dsBm)) {
        return;
    }
    int w = info.dsBm.bmWidth;
    int h = abs(info.dsBm.bmHeight);
    u8* bits = (u8*)info.dsBm.bmBits;
    int bitsPixel = info.dsBm.bmBitsPixel;
    if (bits && (bitsPixel == 32 || bitsPixel == 24) && info.dsBm.bmWidthBytes >= w * bitsPixel / 8) {
        WarmPixels(bits, w, h, info.dsBm.bmWidthBytes, bitsPixel / 8, false, g, b);
        return;
    }
    HDC hDC = CreateCompatibleDC(nullptr);
    if (!hDC) {
        return;
    }
    if (sizeof(info) == ret && info.dsBmih.biBitCount && info.dsBmih.biBitCount <= 8) {
        RGBQUAD palette[256];
        HGDIOBJ oldBmp = SelectObject(hDC, hbmp);
        uint num = GetDIBColorTable(hDC, 0, dimof(palette), palette);
        // RGBQUAD is B,G,R,reserved: the same layout a 32-bit pixel has
        WarmPixels((u8*)palette, (int)num, 1, sizeof(palette), 4, false, g, b);
        if (num > 0) {
            SetDIBColorTable(hDC, 0, num, palette);
        }
        SelectObject(hDC, oldBmp);
        DeleteDC(hDC);
        return;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    size_t stride = (size_t)w * 4;
    AutoFree<u8> bmpData((u8*)malloc(stride * h));
    if (bmpData && GetDIBits(hDC, hbmp, 0, h, bmpData, &bmi, DIB_RGB_COLORS)) {
        WarmPixels(bmpData, w, h, stride, 4, false, g, b);
        SetDIBits(hDC, hbmp, 0, h, bmpData, &bmi, DIB_RGB_COLORS);
    }
    DeleteDC(hDC);
}
#endif

void WarmPixmap(Pixmap* px, int strength) {
    if (!px || strength <= 0) {
        return;
    }
    int g, b;
    WarmFactors(strength, g, b);
#if OS_WIN
    if (px->hbmp) {
        WarmHbitmap(px->hbmp, g, b);
        return;
    }
#endif
    if (!px->data || px->width <= 0 || px->height <= 0) {
        return;
    }
    WarmPixels(px->data, px->width, px->height, px->stride, PixmapBytesPerPixel(px->format),
               px->format == PixmapFormat::RGBA8, g, b);
}

void RecolorPixmap(Pixmap* px, Color textColor, Color bgColor, Color linkColor, Vec<Rect>* skipRects) {
    if (!px) {
        return;
    }
    if ((textColor & 0xffffff) == kColBlack && (bgColor & 0xffffff) == kColWhite && !linkColor) {
        return;
    }
#if OS_WIN
    if (px->hbmp) {
        RecolorHbitmap(px->hbmp, textColor, bgColor, linkColor, skipRects);
        return;
    }
#endif
    if (!px->data || px->width <= 0 || px->height <= 0 || px->format == PixmapFormat::RGBA8) {
        return;
    }
    RecolorPixels(px->data, px->width, px->height, px->stride, PixmapBytesPerPixel(px->format), textColor, bgColor,
                  linkColor, skipRects);
}

// Copy an HBITMAP into a top-down 32bpp BGRA pixmap. Reading the clipboard as
// 24bpp GetDIBits sheared paste-as-stamp (issue #6059): area-copy puts a
// 32-bpp CF_BITMAP on the clipboard, and converting that to DWORD-padded 24bpp
// rows does not land on the stride the stamp path uses. 32bpp BI_RGB rows are
// always width*4, the same as AllocPixmap(BGRA8).
#if OS_WIN
static Pixmap* PixmapFromHBITMAPPixels(HBITMAP hbmp) {
    BITMAP bmp{};
    if (!GetObject(hbmp, sizeof(bmp), &bmp) || bmp.bmWidth <= 0 || bmp.bmHeight <= 0) {
        return nullptr;
    }
    int w = bmp.bmWidth;
    int h = bmp.bmHeight;
    Pixmap* pixmap = AllocPixmap(w, h, PixmapFormat::BGRA8);
    if (!pixmap) {
        return nullptr;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC hdc = GetDC(nullptr);
    int n = hdc ? GetDIBits(hdc, hbmp, 0, (UINT)h, pixmap->data, &bmi, DIB_RGB_COLORS) : 0;
    if (hdc) {
        ReleaseDC(nullptr, hdc);
    }
    if (!n) {
        FreePixmap(pixmap);
        return nullptr;
    }
    // CF_BITMAP has no alpha; GetDIBits leaves it 0, which would make a stamp
    // fully transparent.
    SetOpaqueAlpha(pixmap);
    return pixmap;
}

// Returns a copy of the clipboard bitmap as a platform-independent Pixmap.
// Clipboard history opens the clipboard the moment it changes, so a single
// OpenClipboard after a copy often fails. Same pause as OpenClipboardForUpdate.
// An open clipboard with no bitmap is a real miss and returns immediately.
Pixmap* GetClipboardImageAsPixmap() {
    constexpr int kTries = 10;
    constexpr int kPauseMs = 20;
    for (int i = 0; i < kTries; i++) {
        if (!OpenClipboard(nullptr)) {
            Sleep(kPauseMs);
            continue;
        }
        // CF_BITMAP is synthesized from CF_DIB and vice versa. The HBITMAP stays
        // owned by the clipboard.
        HBITMAP hbmp = (HBITMAP)GetClipboardData(CF_BITMAP);
        Pixmap* pixmap = hbmp ? PixmapFromHBITMAPPixels(hbmp) : nullptr;
        CloseClipboard();
        if (pixmap || !hbmp) {
            return pixmap;
        }
        Sleep(kPauseMs);
    }
    return nullptr;
}
#endif

#if !OS_WIN
Pixmap* PixmapApplyExifOrientation(Pixmap* px, int orientation) {
    if (!px || !px->data || orientation < 2 || orientation > 8) {
        return px;
    }
    int w = px->width;
    int h = px->height;
    bool transposed = orientation >= 5;
    Pixmap* out = AllocPixmap(transposed ? h : w, transposed ? w : h, px->format, px->premultiplied);
    if (!out) {
        return px;
    }
    out->xres = px->xres;
    out->yres = px->yres;
    out->hasAlpha = px->hasAlpha;

    int bpp = PixmapBytesPerPixel(px->format);
    for (int sy = 0; sy < h; sy++) {
        const u8* src = px->data + ((size_t)sy * (size_t)px->stride);
        for (int sx = 0; sx < w; sx++, src += bpp) {
            int dx = sx;
            int dy = sy;
            switch (orientation) {
                case 2:
                    dx = w - 1 - sx;
                    break;
                case 3:
                    dx = w - 1 - sx;
                    dy = h - 1 - sy;
                    break;
                case 4:
                    dy = h - 1 - sy;
                    break;
                case 5:
                    dx = sy;
                    dy = sx;
                    break;
                case 6:
                    dx = h - 1 - sy;
                    dy = sx;
                    break;
                case 7:
                    dx = h - 1 - sy;
                    dy = w - 1 - sx;
                    break;
                case 8:
                    dx = sy;
                    dy = w - 1 - sx;
                    break;
            }
            u8* dst = out->data + ((size_t)dy * (size_t)out->stride) + ((size_t)dx * (size_t)bpp);
            memcpy(dst, src, (size_t)bpp);
        }
    }
    FreePixmap(px);
    return out;
}
#endif
