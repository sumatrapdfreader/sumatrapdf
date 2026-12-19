/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// Pixmap is a platform-independent, raw (uncompressed) in-memory bitmap: a tightly
// described pixel buffer with no dependency on any OS imaging API. It exists so image
// decoders can return decoded pixels without binding to Gdiplus::Bitmap, and so the
// pixels can be handed to the platform's imaging API with zero copies:
//  - Windows: Gdiplus::Bitmap(w, h, stride, format, scan0) borrows the buffer
//  - macOS:   CGBitmapContextCreate / CGImageCreate over the buffer
//  - Linux:   cairo_image_surface_create_for_data over the buffer
//
// BGRA8 (premultiplied) is the canonical layout because it is the natively zero-copy
// layout on all three platforms (Gdiplus 32bppPARGB, CoreGraphics
// PremultipliedFirst|ByteOrder32Little, cairo ARGB32). The Windows-specific zero-copy
// conversion helpers live in GdiPlusUtil.h (NewGdiplusBitmapFromPixmap / PixmapFromGdiplus).
//
// A Pixmap may additionally be backed by a platform "present" object so it can be blitted
// to the screen with no copy (a GDI DIB section on Windows; later a CGImage/cairo surface
// on mac/linux). That backing is described per-platform with #if rather than an opaque
// handle. When present (hbmp != null on Windows), `data` points into the present object's
// pixels and is owned by it (freed via FreePixmapNativeBitmap), not by malloc/free.
//
// On Windows this header uses HBITMAP/HANDLE directly; <windows.h> is assumed to have
// been included before it (it comes in via Base.h).

enum class PixmapFormat : u8 {
    // byte order in memory. BGRA8 is the zero-copy layout on all 3 platforms.
    BGRA8, // 32bpp B,G,R,A -> Gdiplus 32bppARGB/PARGB
    BGR8,  // 24bpp B,G,R    -> Gdiplus 24bppRGB (rows still padded to a multiple of 4)
    RGBA8, // 32bpp R,G,B,A  -> needs a swizzle for any platform API; for source data
    // the pixels are laid out in a way we can't describe (e.g. the 8-bit palette
    // DIBs the mupdf engine renders to when a page has few enough colors). Only
    // the platform bitmap (hbmp) knows how to read them: blit it, or copy it into
    // a Pixmap we can describe with PixmapCopyAs32bppDIB()
    Native,
};

struct Pixmap {
    int width = 0;
    int height = 0;
    int stride = 0; // bytes per row; top-down (row y starts at data + y*stride); multiple of 4
    PixmapFormat format = PixmapFormat::BGRA8;
    bool premultiplied = false; // alpha premultiplied into RGB
    // the alpha channel is meaningful, so drawing has to composite this pixmap
    // over whatever is already on the target instead of doing a plain SRCCOPY
    // (which paints the transparent parts black). Renderers that produce an
    // opaque result leave this false so the common case stays a straight blit.
    bool hasAlpha = false;
    float xres = 96.0f;
    float yres = 96.0f;
    u8* data = nullptr; // pixel buffer; owned by malloc, or by hbmp when DIB-section-backed

#if OS_WIN
    // When non-null, the Pixmap is backed by a GDI DIB section: `data` is its pixels and
    // the bitmap is directly blittable (BlitPixmap). Owns these handles.
    HBITMAP hbmp = nullptr;
    HANDLE hMap = nullptr; // optional file mapping backing hbmp
#endif
};

void CopyPixmapRows(Pixmap* dst, const u8* src, int srcStride);
void FlipPixmapHorizontally(Pixmap* p);
Str PixmapToBmpFormat(const Pixmap* pixmap);
Pixmap* GetClipboardImageAsPixmap();
Pixmap* PixmapToBgr(Pixmap* p);
Pixmap* PixmapToBgra(Pixmap* p);

// Gives a decoder an RGB24 or straight-alpha RGBA32 destination buffer.
typedef u8* (*DecodeDstAllocFn)(void* user, int dx, int dy, bool hasAlpha, int* stride);

#if OS_WIN
struct RenderedBitmap;

// DIB-section-backed 32bpp BGRA8. Use only when this pixmap must be SelectObject'd
// or must adopt a GDI HBITMAP / Native DIB. Heap pixels blit via StretchDIBits
// with no extra copy (BlitPixmap / BlitPixmapAlpha).
Pixmap* AllocPixmapDIB(int w, int h);
Pixmap* PixmapFromHICON(HICON);
bool BlitPixmap(Pixmap* p, HDC hdc, Rect target);
bool BlitPixmapAlpha(Pixmap* p, HDC hdc, Rect target);
bool BlitPixmapRegion(Pixmap* p, HDC hdc, Rect target, Rect source);
bool BlitPixmapDibBits(const Pixmap* p, HDC hdc, Rect target, Rect source);
Pixmap* PixmapFromHBITMAP(HBITMAP hbmp, Size size, HANDLE hMap = nullptr);
// an opaque 32bpp copy of a DIB-backed Pixmap, for code that needs to read pixels
// out of one whose format is Native. Returns null if there's nothing to copy
Pixmap* PixmapCopyAs32bppDIB(const Pixmap* p);
Pixmap* PixmapFromRenderedBitmap(RenderedBitmap* rb);
RenderedBitmap* RenderedBitmapFromPixmap(Pixmap* px);

void FreePixmapNativeBitmap(Pixmap* p);
#endif

// remaps a rendered page bitmap onto a text / background / link color ramp
// (dark mode). ng: portable, orig declares it in the win32 half
void RecolorPixmap(Pixmap* px, Color textColor, Color bgColor, Color linkColor = 0, Vec<Rect>* skipRects = nullptr);
// the night light: less blue and a little less green, strength 0 (none) to 100
void WarmPixmap(Pixmap* px, int strength);

// 0 for Native: those pixels can only be read through GDI
inline int PixmapBytesPerPixel(PixmapFormat fmt) {
    if (fmt == PixmapFormat::Native) {
        return 0;
    }
    return fmt == PixmapFormat::BGR8 ? 3 : 4;
}

// approximate memory footprint (4 bytes/pixel, ignoring stride). 0 for null.
inline i64 PixmapByteSize(const Pixmap* p) {
    return p ? (i64)p->width * (i64)p->height * 4 : 0;
}

// allocate a top-down Pixmap; data is uninitialized. returns nullptr on bad args / OOM.
// Default for decode / generate / cache. On Windows, AllocPixmapDIB only when the
// pixmap must be SelectObject'd or must adopt a GDI HBITMAP / Native DIB.
inline Pixmap* AllocPixmap(int w, int h, PixmapFormat fmt = PixmapFormat::BGRA8, bool premultiplied = false) {
    if (w <= 0 || h <= 0) {
        return nullptr;
    }
    size_t bpp = (size_t)PixmapBytesPerPixel(fmt);
    if (bpp == 0) {
        return nullptr;
    }
    size_t stride = (((size_t)w * bpp) + 3) & ~(size_t)3;
    size_t nBytes = stride * (size_t)h;
    // guard against overflow on absurd dimensions
    if (stride > INT_MAX || nBytes / stride != (size_t)h) {
        return nullptr;
    }
    u8* data = (u8*)Alloc(nullptr, nBytes);
    if (!data) {
        return nullptr;
    }
    Pixmap* p = new Pixmap();
    p->width = w;
    p->height = h;
    p->stride = (int)stride;
    p->format = fmt;
    p->premultiplied = premultiplied;
    p->data = data;
    return p;
}

#if !OS_WIN
// No GDI DIB section off Windows; same heap buffer as AllocPixmap.
inline Pixmap* AllocPixmapDIB(int w, int h) {
    return AllocPixmap(w, h);
}

// ng: the Windows half is GDI+ (GdiPlusUtil.h); off Windows it moves pixels.
// Applies an EXIF orientation (2..8) and frees the input; anything else
// returns px unchanged.
Pixmap* PixmapApplyExifOrientation(Pixmap* px, int orientation);
#endif

inline void FreePixmap(Pixmap* p) {
    if (!p) {
        return;
    }
#if OS_WIN
    if (p->hbmp) {
        FreePixmapNativeBitmap(p);
        delete p;
        return;
    }
#endif
    free(p->data);
    delete p;
}

// deep copy (own pixels). returns nullptr on bad input / OOM.
inline Pixmap* ClonePixmap(const Pixmap* src) {
    if (!src) {
        return nullptr;
    }
#if OS_WIN
    // ng: Native pixels have no layout to copy; the clone is a 32bpp DIB
    if (src->format == PixmapFormat::Native) {
        return PixmapCopyAs32bppDIB(src);
    }
#endif
    if (!src->data) {
        return nullptr;
    }
    Pixmap* p = AllocPixmap(src->width, src->height, src->format, src->premultiplied);
    if (!p) {
        return nullptr;
    }
    p->xres = src->xres;
    p->yres = src->yres;
    p->hasAlpha = src->hasAlpha;
    size_t rowBytes = (size_t)src->width * (size_t)PixmapBytesPerPixel(src->format);
    for (int y = 0; y < src->height; y++) {
        memcpy(p->data + ((size_t)y * p->stride), src->data + ((size_t)y * src->stride), rowBytes);
    }
    return p;
}
