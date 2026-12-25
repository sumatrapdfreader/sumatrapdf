/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"

#if OS_WIN
#include "base/CmdLineArgs.h"
#include "base/Pixmap.h"
#include "base/ScopedWin.h"
#include "base/Win.h"

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

// Round-trip QuoteCmdLineArgTemp through CommandLineToArgvW (ParseCmdLine).
// The GHSA-xvxg-cwmx-hr7j breakout payload must stay a single argv element.
static void QuoteCmdLineArgTest() {
    auto roundTripOne = [](Str input) {
        TempStr quoted = QuoteCmdLineArgTemp(input);
        utassert(quoted.s != nullptr);
        // ParseCmdLine uses CommandLineToArgvW; prefix a dummy argv[0].
        TempStr cmdLine = fmt("exe %s", quoted);
        StrNode* args = ParseCmdLine(cmdLine);
        AutoFreeStrNode freeArgs(args);
        utassert(args != nullptr);
        utassert(str::Eq(args->s, StrL("exe")));
        if (len(input) == 0) {
            // `exe ""` → only "exe" after empty-token skip in ParseCmdLine
            utassert(args->next == nullptr);
            return;
        }
        utassert(args->next != nullptr);
        utassert(args->next->next == nullptr);
        utassert(str::Eq(args->next->s, input));
    };

    roundTripOne(StrL("hello"));
    roundTripOne(StrL("hello world"));
    roundTripOne(StrL("say \"hi\""));
    roundTripOne(StrL("path\\with\\backslashes"));
    roundTripOne(StrL("trailing\\"));
    roundTripOne(StrL("trailing\\\\"));
    // PoC from the advisory: naive " -> \" turns this into a breakout.
    roundTripOne(StrL("X\\\" --always-approve "));
    roundTripOne(StrL("some text \\\" --dangerously-skip-permissions "));
    roundTripOne(StrL("Text: X\\\" --model evil"));
    roundTripOne(StrL(""));
    roundTripOne(StrL("a\\\"b\\\"c"));
    roundTripOne(StrL("ends with quote\""));
    roundTripOne(StrL("\\"));
    roundTripOne(StrL("\\\""));

    // Explicit expected encodings for the breakout cases
    utassert(str::Eq(QuoteCmdLineArgTemp(StrL("X\\\" --always-approve ")), StrL("\"X\\\\\\\" --always-approve \"")));
    utassert(str::Eq(QuoteCmdLineArgTemp(StrL("trailing\\")), StrL("\"trailing\\\\\"")));
    utassert(str::Eq(QuoteCmdLineArgTemp(StrL("a b")), StrL("\"a b\"")));
    utassert(str::Eq(QuoteCmdLineArgTemp(StrL("")), StrL("\"\"")));
    utassert(QuoteCmdLineArgTemp({}).s == nullptr);
}

static u8 RecolorLerp(u8 from, u8 to, int t) {
    int n = (t * ((int)to - from)) + 128;
    n += n >> 8;
    return (u8)(from + (n >> 8));
}

static void FillLinkAaPixels(u8* p, int bpp) {
    // paper
    p[0] = 255;
    p[1] = 255;
    p[2] = 255;
    // solid blue URL ink
    p[bpp] = 220;
    p[bpp + 1] = 0;
    p[bpp + 2] = 0;
    // ~50% coverage (R/G halfway to paper)
    p[2 * bpp] = 255;
    p[(2 * bpp) + 1] = 128;
    p[(2 * bpp) + 2] = 128;
}

static void CheckLinkAaPixels(u8* p, int bpp) {
    Color bg = MkRgb(0x1e, 0x1e, 0x1e);
    Color link = MkRgb(0x50, 0xa0, 0xff);

    u8 lr, lg, lb, br, bgc, bb;
    UnpackColor(link, lr, lg, lb);
    UnpackColor(bg, br, bgc, bb);

    // paper -> background
    utassert(p[0] == bb && p[1] == bgc && p[2] == br);
    // solid ink -> link color
    utassert(p[bpp] == lb && p[bpp + 1] == lg && p[bpp + 2] == lr);
    // fringe interpolates toward background, not snapped to link
    utassert(p[2 * bpp] == RecolorLerp(lb, bb, 128));
    utassert(p[(2 * bpp) + 1] == RecolorLerp(lg, bgc, 128));
    utassert(p[(2 * bpp) + 2] == RecolorLerp(lr, br, 128));
}

static void RecolorLinkAaTest() {
    // blue-on-white AA must not snap to a solid link color (issue #5911)
    Color text = MkRgb(0xf0, 0xf0, 0xf0);
    Color bg = MkRgb(0x1e, 0x1e, 0x1e);
    Color link = MkRgb(0x50, 0xa0, 0xff);

    Pixmap* heap = AllocPixmap(3, 1, PixmapFormat::BGR8);
    utassert(heap && heap->data);
    FillLinkAaPixels(heap->data, 3);
    RecolorPixmap(heap, text, bg, link);
    CheckLinkAaPixels(heap->data, 3);
    FreePixmap(heap);

    // live page tiles are DIB-backed
    Pixmap* dib = AllocPixmapDIB(3, 1);
    utassert(dib && dib->data && dib->hbmp);
    FillLinkAaPixels(dib->data, 4);
    RecolorPixmap(dib, text, bg, link);
    CheckLinkAaPixels(dib->data, 4);
    FreePixmap(dib);
}

// a pale blue fill in a JPEG straddles the link threshold pixel by pixel,
// so neighbors one unit apart must recolor nearly alike (issue #6313)
static void RecolorLinkNoiseTest() {
    Color text = MkRgb(0xff, 0xff, 0xff);
    Color bg = MkRgb(0, 0, 0);
    Color link = MkRgb(0x50, 0xa0, 0xff);

    Pixmap* px = AllocPixmap(2, 1, PixmapFormat::BGR8);
    utassert(px && px->data);
    u8* p = px->data;
    // (173, 225, 249) and (173, 224, 250): B,G,R
    p[0] = 249;
    p[1] = 225;
    p[2] = 173;
    p[3] = 250;
    p[4] = 224;
    p[5] = 173;
    RecolorPixmap(px, text, bg, link);
    const int maxDiff = 8;
    for (int i = 0; i < 3; i++) {
        int diff = std::abs((int)p[i] - (int)p[i + 3]);
        utassert(diff <= maxDiff);
    }
    FreePixmap(px);
}

// 16x16 red square in the middle, transparent corners (AND mask).
static HICON MakeMaskedRedIcon() {
    const int n = 16;
    Pixmap* color = AllocPixmapDIB(n, n);
    if (!color || !color->data) {
        FreePixmap(color);
        return nullptr;
    }
    memset(color->data, 0, (size_t)color->stride * (size_t)n);
    for (int y = 4; y < 12; y++) {
        u8* d = color->data + ((size_t)y * color->stride) + (4 * 4);
        for (int x = 4; x < 12; x++, d += 4) {
            d[0] = 0;
            d[1] = 0;
            d[2] = 255;
            d[3] = 255;
        }
    }
    // 1-bit mask, MSB is leftmost. White (1) = transparent, black (0) = opaque.
    u8 maskBits[16 * 2];
    memset(maskBits, 0xFF, sizeof(maskBits));
    for (int y = 4; y < 12; y++) {
        maskBits[y * 2] = 0xF0;
        maskBits[(y * 2) + 1] = 0x0F;
    }
    HBITMAP hbmMask = CreateBitmap(n, n, 1, 1, maskBits);
    if (!hbmMask) {
        FreePixmap(color);
        return nullptr;
    }
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = hbmMask;
    ii.hbmColor = color->hbmp;
    HICON hicon = CreateIconIndirect(&ii);
    DeleteObject(hbmMask);
    FreePixmap(color);
    return hicon;
}

// Distinct per-row pattern so a 1:1 blit that smears scanlines (HALFTONE
// StretchBlt / StretchDIBits) fails instead of accidentally matching.
static void FillBlitPattern(Pixmap* p) {
    for (int y = 0; y < p->height; y++) {
        u8* d = p->data + ((size_t)y * p->stride);
        u8 v = (u8)(40 + ((y % 17) * 7));
        int bpp = PixmapBytesPerPixel(p->format);
        for (int x = 0; x < p->width; x++, d += bpp) {
            d[0] = v;
            d[1] = (u8)(v + (x % 3));
            d[2] = (u8)(200 - ((y % 17) * 5));
            if (bpp == 4) {
                d[3] = 255;
            }
        }
    }
}

static bool PixmapRowsEqual(const Pixmap* a, const Pixmap* b) {
    if (!a || !b || a->width != b->width || a->height != b->height) {
        return false;
    }
    int bpp = PixmapBytesPerPixel(a->format);
    int rowBytes = a->width * bpp;
    for (int y = 0; y < a->height; y++) {
        if (memcmp(a->data + ((size_t)y * a->stride), b->data + ((size_t)y * b->stride), (size_t)rowBytes) != 0) {
            return false;
        }
    }
    return true;
}

static void BlitPixmapExactTest() {
    const int w = 48;
    const int h = 96;

    auto blitToDib = [](Pixmap* src, int dw, int dh) -> Pixmap* {
        Pixmap* dst = AllocPixmapDIB(dw, dh);
        if (!dst) {
            return nullptr;
        }
        memset(dst->data, 0x7f, (size_t)dst->stride * (size_t)dst->height);
        HDC hdc = CreateCompatibleDC(nullptr);
        if (!hdc) {
            FreePixmap(dst);
            return nullptr;
        }
        HGDIOBJ old = SelectObject(hdc, dst->hbmp);
        bool ok = old && BlitPixmap(src, hdc, Rect(0, 0, dw, dh));
        GdiFlush();
        if (old) {
            SelectObject(hdc, old);
        }
        DeleteDC(hdc);
        if (!ok) {
            FreePixmap(dst);
            return nullptr;
        }
        return dst;
    };

    // DIB-backed: EngineMupdf print path
    Pixmap* dib = AllocPixmapDIB(w, h);
    utassert(dib && dib->data && dib->hbmp);
    FillBlitPattern(dib);
    Pixmap* outDib = blitToDib(dib, w, h);
    utassert(outDib);
    utassert(PixmapRowsEqual(dib, outDib));
    FreePixmap(outDib);
    FreePixmap(dib);

    // heap pixmap: image-engine print path (StretchDIBits)
    Pixmap* heap = AllocPixmap(w, h, PixmapFormat::BGRA8);
    utassert(heap && heap->data && !heap->hbmp);
    FillBlitPattern(heap);
    Pixmap* outHeap = blitToDib(heap, w, h);
    utassert(outHeap);
    utassert(PixmapRowsEqual(heap, outHeap));
    FreePixmap(outHeap);
    FreePixmap(heap);
}

// 8bpp palette DIB, what EngineMupdf renders low-color pages into. Color table:
// 0 = red, 1 = blue; pixel (x, y) is index (x + y) % 2.
static Pixmap* MakePaletteDib(int w, int h) {
    auto* bmi = (BITMAPINFO*)AllocArrayTemp<u8>(sizeofi(BITMAPINFO) + (255 * sizeofi(RGBQUAD)));
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = w;
    bmi->bmiHeader.biHeight = -h;
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = 8;
    bmi->bmiHeader.biCompression = BI_RGB;
    bmi->bmiHeader.biClrUsed = 2;
    bmi->bmiColors[0] = RGBQUAD{0, 0, 255, 0};
    bmi->bmiColors[1] = RGBQUAD{255, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(nullptr, bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbmp || !bits) {
        DeleteObject(hbmp);
        return nullptr;
    }
    Pixmap* p = PixmapFromHBITMAP(hbmp, Size(w, h));
    for (int y = 0; y < h; y++) {
        u8* d = p->data + ((size_t)y * p->stride);
        for (int x = 0; x < w; x++) {
            d[x] = (u8)((x + y) % 2);
        }
    }
    return p;
}

// printer 1:1 route: a palette DIB must be sent with its own depth and
// color table, not described as 32bpp (crash 2026-09-20-00-32-0ce1)
static void BlitPaletteDibTest() {
    const int w = 5;
    const int h = 3;
    Pixmap* src = MakePaletteDib(w, h);
    utassert(src && src->data && src->format == PixmapFormat::Native);

    Pixmap* dst = AllocPixmapDIB(w, h);
    utassert(dst);
    memset(dst->data, 0x7f, (size_t)dst->stride * (size_t)h);
    HDC hdc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(hdc, dst->hbmp);
    bool ok = BlitPixmapDibBits(src, hdc, Rect(0, 0, w, h), Rect(0, 0, w, h));
    GdiFlush();
    SelectObject(hdc, old);
    DeleteDC(hdc);
    utassert(ok);

    for (int y = 0; y < h; y++) {
        const u8* d = dst->data + ((size_t)y * dst->stride);
        for (int x = 0; x < w; x++, d += 4) {
            bool blue = ((x + y) % 2) == 1;
            utassert(d[0] == (blue ? 255 : 0));
            utassert(d[1] == 0);
            utassert(d[2] == (blue ? 0 : 255));
        }
    }
    FreePixmap(dst);
    FreePixmap(src);
}

static void PixmapFromHICONAlphaTest() {
    HICON hicon = MakeMaskedRedIcon();
    utassert(hicon);
    Pixmap* px = PixmapFromHICON(hicon);
    DestroyIcon(hicon);
    utassert(px && px->data && px->hasAlpha);
    utassert(px->width == 16 && px->height == 16);
    utassert(px->format == PixmapFormat::BGRA8);
    const u8* corner = px->data;
    utassert(corner[3] == 0);
    const u8* center = px->data + ((size_t)8 * px->stride) + (8 * 4);
    utassert(center[3] > 128);
    utassert(center[2] > 128);
    FreePixmap(px);
}

// PixmapToBgra: palette and 24bpp pixels come back as readable BGRA8,
// a BGRA8 pixmap is returned as is
static void PixmapToBgraTest() {
    const int w = 5;
    const int h = 3;
    Pixmap* got = PixmapToBgra(MakePaletteDib(w, h));
    utassert(got && got->data && got->format == PixmapFormat::BGRA8);
    utassert(got->width == w && got->height == h);
    for (int y = 0; y < h; y++) {
        const u8* d = got->data + ((size_t)y * got->stride);
        for (int x = 0; x < w; x++, d += 4) {
            bool blue = ((x + y) % 2) == 1;
            utassert(d[0] == (blue ? 255 : 0));
            utassert(d[1] == 0);
            utassert(d[2] == (blue ? 0 : 255));
        }
    }
    FreePixmap(got);

    Pixmap* bgr = AllocPixmap(w, h, PixmapFormat::BGR8);
    utassert(bgr);
    for (int y = 0; y < h; y++) {
        u8* d = bgr->data + ((size_t)y * bgr->stride);
        for (int x = 0; x < w; x++, d += 3) {
            d[0] = 10;
            d[1] = 20;
            d[2] = 30;
        }
    }
    got = PixmapToBgra(bgr);
    utassert(got && got->format == PixmapFormat::BGRA8 && got->stride == w * 4);
    for (int y = 0; y < h; y++) {
        const u8* d = got->data + ((size_t)y * got->stride);
        for (int x = 0; x < w; x++, d += 4) {
            utassert(d[0] == 10 && d[1] == 20 && d[2] == 30 && d[3] == 255);
        }
    }
    FreePixmap(got);

    Pixmap* bgra = AllocPixmap(w, h);
    utassert(PixmapToBgra(bgra) == bgra);
    FreePixmap(bgra);
    utassert(PixmapToBgra(nullptr) == nullptr);
}

static Pixmap* MakeFilledPixmap(int w, int h, PixmapFormat fmt, const u8 px[4]) {
    Pixmap* p = AllocPixmap(w, h, fmt);
    utassert(p);
    int bpp = PixmapBytesPerPixel(fmt);
    for (int y = 0; y < h; y++) {
        u8* d = p->data + ((size_t)y * p->stride);
        for (int x = 0; x < w; x++, d += bpp) {
            memcpy(d, px, bpp);
        }
    }
    return p;
}

static void AssertAllBgr(const Pixmap* p, u8 b, u8 g, u8 r) {
    utassert(p && p->data && p->format == PixmapFormat::BGR8);
    for (int y = 0; y < p->height; y++) {
        const u8* d = p->data + ((size_t)y * p->stride);
        for (int x = 0; x < p->width; x++, d += 3) {
            utassert(d[0] == b && d[1] == g && d[2] == r);
        }
    }
}

// PixmapToBgr: 32bpp pixels become opaque 24bpp (transparency over white);
// BGR8 and palette DIBs are returned as is
static void PixmapToBgrTest() {
    const int w = 5;
    const int h = 3;
    const u8 opaque[4] = {10, 20, 30, 0};
    Pixmap* got = PixmapToBgr(MakeFilledPixmap(w, h, PixmapFormat::BGRA8, opaque));
    AssertAllBgr(got, 10, 20, 30);
    utassert(got->width == w && got->height == h && got->stride == 16);
    FreePixmap(got);

    // straight alpha: red at half opacity over white
    const u8 halfRed[4] = {0, 0, 255, 128};
    Pixmap* src = MakeFilledPixmap(w, h, PixmapFormat::BGRA8, halfRed);
    src->hasAlpha = true;
    got = PixmapToBgr(src);
    AssertAllBgr(got, 127, 127, 255);
    FreePixmap(got);

    // premultiplied alpha: same color, already scaled by alpha
    const u8 halfRedPremul[4] = {0, 0, 128, 128};
    src = MakeFilledPixmap(w, h, PixmapFormat::BGRA8, halfRedPremul);
    src->hasAlpha = true;
    src->premultiplied = true;
    got = PixmapToBgr(src);
    AssertAllBgr(got, 127, 127, 255);
    FreePixmap(got);

    const u8 rgba[4] = {30, 20, 10, 255};
    got = PixmapToBgr(MakeFilledPixmap(w, h, PixmapFormat::RGBA8, rgba));
    AssertAllBgr(got, 10, 20, 30);
    FreePixmap(got);

    Pixmap* bgr = AllocPixmap(w, h, PixmapFormat::BGR8);
    utassert(PixmapToBgr(bgr) == bgr);
    FreePixmap(bgr);

    Pixmap* palette = MakePaletteDib(w, h);
    utassert(PixmapToBgr(palette) == palette);
    FreePixmap(palette);

    utassert(PixmapToBgr(nullptr) == nullptr);
}

// a DDE client's buffer may lack the terminating NUL
static void HGLOBALToStrTest() {
    constexpr int kLen = 37;
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, kLen);
    utassert(h);
    char* mem = (char*)GlobalLock(h);
    memset(mem, 'x', kLen);
    GlobalUnlock(h);
    TempStr s = HGLOBALToStrTemp(h, false);
    utassert(len(s) == kLen);
    GlobalFree(h);

    h = GlobalAlloc(GMEM_MOVEABLE, kLen * sizeof(WCHAR));
    utassert(h);
    WCHAR* wmem = (WCHAR*)GlobalLock(h);
    for (int i = 0; i < kLen; i++) {
        wmem[i] = L'y';
    }
    GlobalUnlock(h);
    s = HGLOBALToStrTemp(h, true);
    utassert(len(s) == kLen);
    GlobalFree(h);
}

// A DoubleBuffer whose rect doesn't start at 0,0 draws in the target's
// coordinates (its DC has an offsetting world transform); Flush must copy
// what was drawn, not the area left of / above it.
static void DoubleBufferOffsetFlushTest() {
    const COLORREF red = RGB(255, 0, 0);
    const COLORREF white = RGB(255, 255, 255);
    Rect rc(10, 20, 30, 40);
    DoubleBuffer buf(GetDesktopWindow(), rc);
    HDC hdcBuf = buf.GetDC();
    utassert(hdcBuf != nullptr);
    RECT drawRc = ToRECT(rc);
    HBRUSH redBrush = CreateSolidBrush(red);
    FillRect(hdcBuf, &drawRc, redBrush);

    HDC hdcScreen = GetDC(nullptr);
    HDC hdcTarget = CreateCompatibleDC(hdcScreen);
    HBITMAP bmp = CreateCompatibleBitmap(hdcScreen, 64, 64);
    ReleaseDC(nullptr, hdcScreen);
    HGDIOBJ prevBmp = SelectObject(hdcTarget, bmp);
    RECT all = {0, 0, 64, 64};
    HBRUSH whiteBrush = CreateSolidBrush(white);
    FillRect(hdcTarget, &all, whiteBrush);

    buf.Flush(hdcTarget);
    utassert(GetPixel(hdcTarget, 10, 20) == red);
    utassert(GetPixel(hdcTarget, 39, 59) == red);
    utassert(GetPixel(hdcTarget, 9, 20) == white);
    utassert(GetPixel(hdcTarget, 40, 59) == white);

    SelectObject(hdcTarget, prevBmp);
    DeleteObject(bmp);
    DeleteDC(hdcTarget);
    DeleteObject(whiteBrush);
    DeleteObject(redBrush);
}

// a dropped file's path can be longer than MAX_PATH
static void DragQueryFileTest() {
    WCHAR longPath[600]{};
    for (int i = 0; i < dimofi(longPath) - 1; i++) {
        longPath[i] = i % 50 == 0 ? L'\\' : L'a';
    }
    const WCHAR* shortPath = L"c:\\b.pdf";
    size_t nLong = dimof(longPath);
    size_t nShort = wcslen(shortPath) + 1;
    // DROPFILES, the zero-terminated paths and one more zero
    size_t size = sizeof(DROPFILES) + ((nLong + nShort + 1) * sizeof(WCHAR));
    HGLOBAL mem = GlobalAlloc(GHND, size);
    utassert(mem);
    auto* df = (DROPFILES*)GlobalLock(mem);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    WCHAR* s = (WCHAR*)(df + 1);
    memcpy(s, longPath, nLong * sizeof(WCHAR));
    memcpy(s + nLong, shortPath, nShort * sizeof(WCHAR));
    GlobalUnlock(mem);

    HDROP hDrop = (HDROP)mem;
    utassert(str::Eq(DragQueryFileTemp(hDrop, 0), ToUtf8Temp(longPath)));
    utassert(str::Eq(DragQueryFileTemp(hDrop, 1), StrL("c:\\b.pdf")));
    utassert(len(DragQueryFileTemp(hDrop, 2)) == 0);
    GlobalFree(mem);
}

void WinUtilTest() {
    ScopedCom comScope;

    DragQueryFileTest();

    DoubleBufferOffsetFlushTest();

    HGLOBALToStrTest();

    QuoteCmdLineArgTest();
    RecolorLinkAaTest();
    RecolorLinkNoiseTest();
    PixmapFromHICONAlphaTest();
    BlitPixmapExactTest();
    BlitPaletteDibTest();
    PixmapToBgraTest();
    PixmapToBgrTest();

    {
        Str string = StrL("abcde");
        auto strm = CreateStreamFromData(string);
        ScopedComPtr<IStream> stream(strm);
        utassert(stream);
        Str data = ReadIStream(stream);
        utassert((u8*)data.s);
        utassert(string.len == data.len);
        utassert(data.s[data.len] == 0);
        utassert(data.s[data.len + 1] == 0);
        Str s = data;
        utassert(str::Eq(s, string));
        str::Free(data);
    }

    {
        WStr string = L"abcde";
        size_t stringSize = string.len * sizeof(WCHAR);
        auto strm = CreateStreamFromData(Str((char*)string.s, (int)stringSize));
        ScopedComPtr<IStream> stream(strm);
        utassert(stream);
        Str dataTmp = ReadIStream(stream);
        WStr data = WStr((WCHAR*)(u8*)dataTmp.s, (int)((size_t)dataTmp.len / sizeof(WCHAR)));
        utassert(data && stringSize == (size_t)dataTmp.len && wstr::Eq(data, string));
        utassert(dataTmp.s[dataTmp.len] == 0);
        utassert(dataTmp.s[dataTmp.len + 1] == 0);
        str::Free(dataTmp);
    }

    {
        Rect oneScreen = HwndGetFullscreenRect(nullptr);
        Rect allScreens = GetVirtualScreenRect();
        utassert(allScreens.Intersect(oneScreen) == oneScreen);
    }
}

#endif // OS_WIN
