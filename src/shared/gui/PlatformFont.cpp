/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"

#if OS_WIN
#include "base/GdiPlusUtil.h"
#include "base/ScopedWin.h"
#include "base/Win.h"
#include "gui/Dpi.h"
#endif

#include "gui/PlatformFont.h"

static PlatformFont* gPlatformFonts = nullptr;
// fonts are asked for from background threads (ebook formatting), so the list
// needs a lock. It is not re-entrant, so nothing called while holding it may
// ask for a font
static Mutex gPlatformFontsMutex;

static int CalculateAverageCharWidth(PlatformFont* font) {
    Size size = PlatformFontMeasureText(font, StrL("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"));
    int average = (size.dx + 25) / 52;
    if (average > 0) {
        return average;
    }
    return std::max((int)(font->sizePt * 0.55f), 1);
}

bool PlatformFont::SameAs(Str otherName, float otherSizePt, PlatformFontStyle otherStyle) const {
    return sizePt == otherSizePt && style == otherStyle && str::Eq(name, otherName);
}

static PlatformFont* GetPlatformFontInternal(Str name, float sizePt, PlatformFontStyle style, uintptr_t nativeId) {
    ScopedMutex lock(&gPlatformFontsMutex);

    for (PlatformFont* font = gPlatformFonts; font; font = font->next) {
        if (nativeId ? font->nativeId == nativeId : font->nativeId == 0 && font->SameAs(name, sizePt, style)) {
            return font;
        }
    }

    Arena* arena = GetPermArena();
    PlatformFont* font = New<PlatformFont>(arena);
    font->name = str::Dup(arena, name);
    font->sizePt = sizePt;
    font->style = style;
    font->nativeId = nativeId;
    if (!PlatformFontCreateNative(font)) {
        // no font could be created: hand out the last one that worked, like
        // the gdiplus font cache used to
        return gPlatformFonts;
    }
    font->averageCharWidth = CalculateAverageCharWidth(font);
    ListInsertFront(&gPlatformFonts, font);
    return font;
}

PlatformFont* GetPlatformFont(Str name, float sizePt, PlatformFontStyle style) {
    return GetPlatformFontInternal(name, sizePt, style, 0);
}

// the UI language: picks the "auto" font for CJK, see CjkGuiFont()
static Str gGuiFontLang;

void SetGuiFontLang(Str langCode) {
    str::ReplaceWithCopy(&gGuiFontLang, langCode);
}

#if OS_WIN
using Gdiplus::Font;
using Gdiplus::Ok;
using Gdiplus::Status;

// the Graphics used for font metrics doesn't draw anything, so its bitmap can
// be tiny
constexpr int kMeasureBmpDx = 32;
constexpr int kMeasureBmpDy = 4;

constexpr u16 kFontFlagItalic = 0x01;
constexpr u16 kFontFlagBold = 0x02;

struct CreatedFontInfo {
    CreatedFontInfo* next = nullptr;
    Str name;
    HFONT font = nullptr;
    u16 size = 0;
    u16 flags = 0;

    ~CreatedFontInfo() {
        str::Free(name);
        DeleteFont(font);
    }
};

static CreatedFontInfo* gFonts = nullptr;

static CreatedFontInfo* FindCreatedFont(Str name, int size, u16 flags) {
    for (CreatedFontInfo* font = gFonts; font; font = font->next) {
        if (font->size == (u16)size && font->flags == flags && str::Eq(font->name, name)) {
            return font;
        }
    }
    return nullptr;
}

static HFONT RememberCreatedFont(HFONT font, Str name, int size, u16 flags) {
    auto* created = new CreatedFontInfo();
    created->name = str::Dup(name);
    created->font = font;
    created->size = (u16)size;
    created->flags = flags;
    ListInsertFront(&gFonts, created);
    return font;
}

static PlatformFont* CreateGuiFont(LOGFONTW& lf, Str name, int size, u16 flags) {
    if (flags & kFontFlagBold) {
        lf.lfWeight = FW_BOLD;
    }
    if (flags & kFontFlagItalic) {
        lf.lfItalic = TRUE;
    }
    return GetPlatformFont(RememberCreatedFont(CreateFontIndirectW(&lf), name, size, flags));
}

static Str gPreferredAutoGuiFont;
static int gPreferredAutoGuiFontInstalled = -1;
static Str gLastSemiboldChecked;
static bool gLastSemiboldInstalled = false;

void DeleteCreatedFonts() {
    ListDelete(gFonts);
    gFonts = nullptr;
    str::Free(gPreferredAutoGuiFont);
    gPreferredAutoGuiFontInstalled = -1;
    str::Free(gLastSemiboldChecked);
    gLastSemiboldInstalled = false;
}

PlatformFont* HdcCreateSimpleFont(HDC hdc, Str fontName, int fontSizePt) {
    int realSize = MulDiv(fontSizePt, GetDeviceCaps(hdc, LOGPIXELSY), USER_DEFAULT_SCREEN_DPI);
    u16 flags = 0;
    auto* font = FindCreatedFont(fontName, realSize, flags);
    if (font) {
        return GetPlatformFont(font->font);
    }

    LOGFONTW lf{};
    lf.lfHeight = -realSize;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_TT_PRECIS;
    lf.lfQuality = DEFAULT_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH;
    wstr::BufSet(WStr(lf.lfFaceName, dimof(lf.lfFaceName)), ToWStrTemp(fontName));
    lf.lfWeight = FW_DONTCARE;
    lf.lfClipPrecision = CLIP_DEFAULT_PRECIS;
    return CreateGuiFont(lf, fontName, realSize, flags);
}

PlatformFont* GetUserGuiFont(Str fontName, int size) {
    return GetUserGuiFontEx(fontName, size, false, false);
}

static bool SystemGuiFontIsSegoeUI() {
    static int isSegoe = -1;
    if (isSegoe < 0) {
        NONCLIENTMETRICS ncm{};
        ncm.cbSize = sizeof(ncm);
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
        isSegoe = str::EqI(ToUtf8Temp(WStr(ncm.lfMessageFont.lfFaceName)), StrL("Segoe UI")) ? 1 : 0;
    }
    return isSegoe == 1;
}

// Segoe UI has no CJK glyphs; on a non-CJK Windows GDI falls back to a serif
// font (SimSun, MS Mincho), so a CJK UI language gets its script's UI font
static Str CjkGuiFont() {
    Str font;
    if (str::Eq(gGuiFontLang, StrL("cn"))) {
        font = StrL("Microsoft YaHei UI");
    } else if (str::Eq(gGuiFontLang, StrL("tw"))) {
        font = StrL("Microsoft JhengHei UI");
    } else if (str::Eq(gGuiFontLang, StrL("ja"))) {
        font = StrL("Yu Gothic UI");
    } else if (str::Eq(gGuiFontLang, StrL("kr"))) {
        font = StrL("Malgun Gothic");
    }
    if (len(font) == 0 || !SystemGuiFontIsSegoeUI()) {
        return {};
    }
    return font;
}

// the "auto" UI font a theme asks for instead of the system's Segoe UI
// (the Windows 11 themes: Segoe UI Variable Text); empty for the system font
void SetPreferredAutoGuiFont(Str fontName) {
    if (str::Eq(fontName, gPreferredAutoGuiFont)) {
        return;
    }
    str::ReplaceWithCopy(&gPreferredAutoGuiFont, fontName);
    gPreferredAutoGuiFontInstalled = -1;
}

static int CALLBACK FontFamilyFoundProc(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) {
    *(bool*)lp = true;
    return 0;
}

static bool IsFontFamilyInstalled(Str fontName) {
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wstr::BufSet(WStr(lf.lfFaceName, dimof(lf.lfFaceName)), ToWStrTemp(fontName));
    bool found = false;
    HDC hdc = GetDC(nullptr);
    if (!hdc) {
        return false;
    }
    EnumFontFamiliesExW(hdc, &lf, FontFamilyFoundProc, (LPARAM)&found, 0);
    ReleaseDC(nullptr, hdc);
    return found;
}

// a CJK UI language keeps its script's font; the preferred font only replaces
// Segoe UI, never a system font the user changed
static Str PreferredAutoGuiFont() {
    if (len(gPreferredAutoGuiFont) == 0 || !SystemGuiFontIsSegoeUI()) {
        return {};
    }
    if (gPreferredAutoGuiFontInstalled < 0) {
        gPreferredAutoGuiFontInstalled = IsFontFamilyInstalled(gPreferredAutoGuiFont) ? 1 : 0;
    }
    return gPreferredAutoGuiFontInstalled == 1 ? gPreferredAutoGuiFont : Str();
}

static Str ResolveGuiFontName(Str fontName) {
    if (len(gPreferredAutoGuiFont) == 0) {
        // classic themes: the system UI font (CJK aware)
        if (str::EqI(fontName, StrL("automatic")) || str::EqI(fontName, StrL("auto"))) {
            return CjkGuiFont();
        }
        return fontName;
    }
    if (len(fontName) == 0 || str::EqI(fontName, StrL("automatic")) || str::EqI(fontName, StrL("auto"))) {
        Str cjk = CjkGuiFont();
        return len(cjk) > 0 ? cjk : PreferredAutoGuiFont();
    }
    if (str::EqI(fontName, StrL("Segoe UI"))) {
        Str preferred = PreferredAutoGuiFont();
        if (len(preferred) > 0) {
            return preferred;
        }
    }
    return fontName;
}

PlatformFont* GetUserGuiFontEx(Str fontName, int size, bool bold, bool italic) {
    fontName = ResolveGuiFontName(fontName);
    u16 flags = (bold ? kFontFlagBold : 0) | (italic ? kFontFlagItalic : 0);
    auto* font = FindCreatedFont(fontName, size, flags);
    if (font) {
        return GetPlatformFont(font->font);
    }

    NONCLIENTMETRICS ncm{};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    if (len(fontName) > 0) {
        wstr::BufSet(WStr(ncm.lfMessageFont.lfFaceName, dimof(ncm.lfMessageFont.lfFaceName)), ToWStrTemp(fontName));
    }
    ncm.lfMessageFont.lfHeight = -size;
    return CreateGuiFont(ncm.lfMessageFont, fontName, size, flags);
}

// semibold is a separate family in GDI ("... Semibold"); fall back to bold if absent
PlatformFont* GetUserGuiFontSemibold(Str fontName, int size) {
    Str name = ResolveGuiFontName(fontName);
    TempStr face = len(name) > 0 ? str::DupTemp(name) : TempStr();
    if (len(face) == 0) {
        NONCLIENTMETRICS ncm{};
        ncm.cbSize = sizeof(ncm);
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
        face = ToUtf8Temp(WStr(ncm.lfMessageFont.lfFaceName));
    }
    TempStr semibold = str::JoinTemp(face, StrL(" Semibold"));
    // checked once per face: dialogs ask for it each time they open
    if (!str::Eq(gLastSemiboldChecked, semibold)) {
        str::ReplaceWithCopy(&gLastSemiboldChecked, semibold);
        gLastSemiboldInstalled = IsFontFamilyInstalled(semibold);
    }
    if (gLastSemiboldInstalled) {
        return GetUserGuiFontEx(semibold, size, false, false);
    }
    return GetUserGuiFontEx(name, size, true, false);
}

PlatformFont* GetDefaultGuiFont(bool bold, bool italic) {
    u16 flags = (bold ? kFontFlagBold : 0) | (italic ? kFontFlagItalic : 0);
    NONCLIENTMETRICS ncm{};
    if (!GetNonClientMetricsForDpi(DpiGet(), &ncm)) {
        ncm.cbSize = sizeof(ncm);
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    }
    int size = (int)std::abs(ncm.lfMessageFont.lfHeight);
    // classic themes (no preferred font): the system message font
    Str face;
    if (len(gPreferredAutoGuiFont) > 0) {
        face = CjkGuiFont();
        if (len(face) == 0) {
            face = PreferredAutoGuiFont();
        }
    }
    auto* font = FindCreatedFont(face, size, flags);
    if (font) {
        return GetPlatformFont(font->font);
    }
    if (len(face) > 0) {
        wstr::BufSet(WStr(ncm.lfMessageFont.lfFaceName, dimof(ncm.lfMessageFont.lfFaceName)), ToWStrTemp(face));
    }
    return CreateGuiFont(ncm.lfMessageFont, face, size, flags);
}

PlatformFont* GetScaledPlatformFont(PlatformFont* font, int percent) {
    if (!font || percent <= 0) {
        return nullptr;
    }
    HFONT hfont = font->GetHFont();
    LOGFONTW lf{};
    if (!hfont || GetObjectW(hfont, sizeof(lf), &lf) == 0) {
        return font;
    }
    lf.lfHeight = MulDiv(lf.lfHeight, percent, 100);
    Str name = ToUtf8Temp(WStr(lf.lfFaceName));
    u16 flags = (lf.lfWeight >= FW_BOLD ? kFontFlagBold : 0) | (lf.lfItalic ? kFontFlagItalic : 0);
    auto* cached = FindCreatedFont(name, std::abs(lf.lfHeight), flags);
    if (cached) {
        return GetPlatformFont(cached->font);
    }
    HFONT scaled = CreateFontIndirectW(&lf);
    if (!scaled) {
        return font;
    }
    return GetPlatformFont(RememberCreatedFont(scaled, name, std::abs(lf.lfHeight), flags));
}

static Gdiplus::FontStyle ToGdiPlusFontStyle(PlatformFontStyle style) {
    return (Gdiplus::FontStyle)(int)style;
}

// Gdiplus::Font(HDC, HFONT) matches the HFONT by enumerating every installed
// font, which dominates tab-bar startup when the catalog is large. Build from
// the realized family name instead (once, cached on PlatformFont).
static Font* GdiplusFontFromHfont(HFONT hf, float sizePt, PlatformFontStyle style) {
    if (!hf || sizePt <= 0) {
        return nullptr;
    }
    LOGFONTW lf{};
    if (GetObjectW(hf, sizeof(lf), &lf) == 0) {
        return nullptr;
    }
    WCHAR family[LF_FACESIZE]{};
    wstr::BufSet(WStr(family, dimof(family)), WStr(lf.lfFaceName));
    HDC dc = CreateCompatibleDC(nullptr);
    if (dc) {
        HGDIOBJ prev = SelectObject(dc, hf);
        UINT cb = GetOutlineTextMetricsW(dc, 0, nullptr);
        if (cb >= sizeof(OUTLINETEXTMETRICW)) {
            auto* otm = (OUTLINETEXTMETRICW*)AllocArrayTemp<u8>((int)cb);
            otm->otmSize = cb;
            if (GetOutlineTextMetricsW(dc, cb, otm) && otm->otmpFamilyName) {
                const WCHAR* name = (const WCHAR*)((const u8*)otm + (uintptr_t)otm->otmpFamilyName);
                if (name[0]) {
                    wstr::BufSet(WStr(family, dimof(family)), WStr(name));
                }
            }
        }
        SelectObject(dc, prev);
        DeleteDC(dc);
    }
    Gdiplus::FontStyle gpStyle = ToGdiPlusFontStyle(style);
    Font* font = new Font(family, sizePt, gpStyle);
    if (font->GetLastStatus() != Ok) {
        delete font;
        return nullptr;
    }
    return font;
}

// gdiplus is what lays out and draws our ebook text, so the font is created
// there and the HFONT (needed by the gdi text renderers) is derived from it
bool PlatformFontCreateNative(PlatformFont* f) {
    if (f->nativeId) {
        f->hfont = (HFONT)f->nativeId;
        f->gdiFont = GdiplusFontFromHfont(f->hfont, f->sizePt, f->style);
        return true;
    }
    Gdiplus::FontStyle style = ToGdiPlusFontStyle(f->style);
    // gdiplus wants a NUL-terminated WCHAR*
    TempWStr nameW = ToWStrTemp(f->name);
    Font* font = new Font(nameW.s, f->sizePt, style);
    if (font->GetLastStatus() != Ok) {
        delete font;
        font = new Font(L"Times New Roman", f->sizePt, style);
        if (font->GetLastStatus() != Ok) {
            delete font;
            return false;
        }
    }
    f->gdiFont = font;
    return true;
}

HFONT PlatformFont::GetHFont() {
    if (hfont) {
        return hfont;
    }
    if (!gdiFont) {
        return nullptr;
    }
    // TODO: Graphics is probably only used for metrics, so this might not be
    // 100% correct (e.g. 2 monitors with different DPIs?) but the previous code
    // wasn't much better
    // a bitmap-backed Graphics, like the one text is measured with. This runs
    // once per font and can run on any thread, so it isn't worth caching
    u8 data[kMeasureBmpDx * kMeasureBmpDy * 4]{};
    Gdiplus::Bitmap bmp(kMeasureBmpDx, kMeasureBmpDy, kMeasureBmpDx * 4, PixelFormat32bppARGB, data);
    Gdiplus::Graphics gfx((Gdiplus::Image*)&bmp);
    InitGraphicsMode(&gfx);
    LOGFONTW lf;
    Status status = gdiFont->GetLogFontW(&gfx, &lf);
    ReportIf(status != Ok);
    hfont = CreateFontIndirectW(&lf);
    ReportIf(!hfont);
    return hfont;
}

// the app's UI fonts are HFONTs created from system metrics rather than from a
// (name, size, style) description. They live until the process exits, so they
// can be interned the same way
PlatformFont* GetPlatformFont(HFONT hfont) {
    if (!hfont) {
        return nullptr;
    }
    LOGFONTW lf{};
    if (GetObjectW(hfont, sizeof(lf), &lf) == 0) {
        return nullptr;
    }
    PlatformFontStyle style = PlatformFontStyle::Regular;
    if (lf.lfWeight >= FW_BOLD) {
        style = style | PlatformFontStyle::Bold;
    }
    if (lf.lfItalic) {
        style = style | PlatformFontStyle::Italic;
    }
    if (lf.lfUnderline) {
        style = style | PlatformFontStyle::Underline;
    }
    if (lf.lfStrikeOut) {
        style = style | PlatformFontStyle::Strikeout;
    }
    // lfHeight is in pixels (negative = character height); gdiplus sizes are in
    // points at 96 dpi, which is what the rest of the font cache is keyed on
    int dyPx = lf.lfHeight < 0 ? -lf.lfHeight : lf.lfHeight;
    float sizePt = (float)dyPx * 72.f / 96.f;
    return GetPlatformFontInternal(ToUtf8Temp(WStr(lf.lfFaceName)), sizePt, style, (uintptr_t)hfont);
}

// derived from the font's own HFONT rather than from (name, size, Bold): an
// adopted UI font's point size is reconstructed from its LOGFONT, so going
// through gdiplus again could land on slightly different metrics
static PlatformFont* CreateBoldVariant(PlatformFont* f) {
    if ((int)f->style & (int)PlatformFontStyle::Bold) {
        return f;
    }
    HFONT hf = f->GetHFont();
    if (!hf) {
        return f;
    }
    LOGFONTW lf{};
    if (GetObjectW(hf, sizeof(lf), &lf) == 0) {
        return f;
    }
    lf.lfWeight = FW_BOLD;
    HFONT bold = CreateFontIndirectW(&lf);
    if (!bold) {
        return f;
    }
    PlatformFont* res = GetPlatformFont(bold);
    if (!res) {
        DeleteObject(bold);
        return f;
    }
    return res;
}

// boldVariant is read and set under the lock, but created outside it:
// GetPlatformFont() takes the lock too
PlatformFont* GetBoldPlatformFont(PlatformFont* f) {
    if (!f) {
        return nullptr;
    }
    {
        ScopedMutex lock(&gPlatformFontsMutex);
        if (f->boldVariant) {
            return f->boldVariant;
        }
    }
    PlatformFont* res = CreateBoldVariant(f);
    ScopedMutex lock(&gPlatformFontsMutex);
    if (!f->boldVariant) {
        f->boldVariant = res;
    }
    return f->boldVariant;
}

Size PlatformFontMeasureText(PlatformFont* font, Str s, int maxDx) {
    if (len(s) == 0) {
        return {};
    }
    HFONT hf = font ? font->GetHFont() : nullptr;
    AutoReleaseDC dc(nullptr);
    uint fmt = DT_LEFT | DT_NOPREFIX;
    if (maxDx < 0) {
        maxDx = 4096;
        fmt |= DT_NOCLIP;
    } else {
        fmt |= DT_WORDBREAK;
    }
    return HdcMeasureText(dc, s, maxDx, fmt, hf);
}

int PlatformFontLineHeight(PlatformFont* font) {
    HFONT hf = font ? font->GetHFont() : nullptr;
    AutoReleaseDC dc(nullptr);
    ScopedSelectFont prev(dc, hf);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    return (int)(tm.tmHeight + tm.tmExternalLeading);
}

#endif
