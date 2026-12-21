/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"

#include "gui/Layout.h"
#include "gui/GuiColors.h"
#include "gui/win/WinGui.h"

typedef HRESULT(WINAPI* DwmSetWindowAttributeProc)(HWND, DWORD, LPCVOID, DWORD);
typedef HRESULT(WINAPI* DwmExtendFrameIntoClientAreaProc)(HWND, const MARGINS*);

constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr int kDwmwcpDefault = 0;
constexpr int kDwmwcpRound = 2;
constexpr int kDwmwcpRoundSmall = 3;
constexpr COLORREF kDwmColorDefault = 0xFFFFFFFF;

// dwmapi.dll is loaded on demand because gui code also builds into DLLs that don't link it
static HMODULE GetDwmDll() {
    static HMODULE h = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        h = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    return h;
}

static DwmSetWindowAttributeProc GetDwmSetWindowAttribute() {
    static DwmSetWindowAttributeProc proc = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (HMODULE h = GetDwmDll()) {
            proc = (DwmSetWindowAttributeProc)GetProcAddress(h, "DwmSetWindowAttribute");
        }
    }
    return proc;
}

static DwmExtendFrameIntoClientAreaProc GetDwmExtendFrame() {
    static DwmExtendFrameIntoClientAreaProc proc = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (HMODULE h = GetDwmDll()) {
            proc = (DwmExtendFrameIntoClientAreaProc)GetProcAddress(h, "DwmExtendFrameIntoClientArea");
        }
    }
    return proc;
}

static void HwndToggleWsBorder(HWND hwnd, bool strip, const WCHAR* propHadBorder, bool wasRounded) {
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    LONG_PTR newStyle = style;
    if (strip) {
        if (!wasRounded) {
            if (style & WS_BORDER) {
                SetPropW(hwnd, propHadBorder, (HANDLE)1);
            } else {
                RemovePropW(hwnd, propHadBorder);
            }
        }
        newStyle = style & ~(LONG_PTR)WS_BORDER;
    } else {
        bool hadBorder = GetPropW(hwnd, propHadBorder) != nullptr;
        RemovePropW(hwnd, propHadBorder);
        if (hadBorder) {
            newStyle = style | WS_BORDER;
        }
    }
    if (newStyle != style) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, newStyle);
        uint flags = SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE;
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, flags);
    }
}

// floating WS_POPUP panels (find bar, command palette) in windows 11: DWM rounded corners,
// border and shadow instead of the classic WS_BORDER
void HwndSetRoundedPopup(HWND hwnd, bool rounded, COLORREF border) {
    const WCHAR* kPropRounded = L"SumatraPopupRounded";
    const WCHAR* kPropHadBorder = L"SumatraPopupHadBorder";
    DwmSetWindowAttributeProc setAttr = GetDwmSetWindowAttribute();
    if (!hwnd || !setAttr) {
        return;
    }
    bool wasRounded = GetPropW(hwnd, kPropRounded) != nullptr;
    if (!rounded && !wasRounded) {
        return;
    }
    HwndToggleWsBorder(hwnd, rounded, kPropHadBorder, wasRounded);
    if (rounded) {
        SetPropW(hwnd, kPropRounded, (HANDLE)1);
    } else {
        RemovePropW(hwnd, kPropRounded);
    }
    int corner = rounded ? kDwmwcpRound : kDwmwcpDefault;
    setAttr(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    COLORREF col = rounded ? border : kDwmColorDefault;
    setAttr(hwnd, kDwmwaBorderColor, &col, sizeof(col));
    // extending the frame by 1px makes DWM give a borderless popup its shadow
    if (DwmExtendFrameIntoClientAreaProc extend = GetDwmExtendFrame()) {
        int m = rounded ? 1 : 0;
        MARGINS margins{m, m, m, m};
        extend(hwnd, &margins);
    }
}

// WS_EX_TOOLWINDOW windows are not rounded by default on windows 11
void HwndSetRoundCorners(HWND hwnd, bool rounded) {
    DwmSetWindowAttributeProc setAttr = GetDwmSetWindowAttribute();
    if (!hwnd || !setAttr) {
        return;
    }
    int corner = rounded ? kDwmwcpRound : kDwmwcpDefault;
    setAttr(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
}

// rounded corners + DWM border color for a system popup that keeps its own WS_BORDER (ComboLBox / menus)
void HwndSetPopupCornersAndBorder(HWND hwnd, bool rounded, COLORREF border, bool smallCorners) {
    const WCHAR* kPropRounded = L"SumatraSysPopupRounded";
    DwmSetWindowAttributeProc setAttr = GetDwmSetWindowAttribute();
    if (!hwnd || !setAttr) {
        return;
    }
    bool wasRounded = GetPropW(hwnd, kPropRounded) != nullptr;
    if (!rounded && !wasRounded) {
        return;
    }
    if (rounded) {
        SetPropW(hwnd, kPropRounded, (HANDLE)1);
    } else {
        RemovePropW(hwnd, kPropRounded);
    }
    int corner = rounded ? (smallCorners ? kDwmwcpRoundSmall : kDwmwcpRound) : kDwmwcpDefault;
    setAttr(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    COLORREF col = rounded ? border : kDwmColorDefault;
    setAttr(hwnd, kDwmwaBorderColor, &col, sizeof(col));
}

static int TooltipDpi(HWND hwnd) {
    HWND refHwnd = GetParent(hwnd);
    if (!refHwnd) {
        refHwnd = GetWindow(hwnd, GW_OWNER);
    }
    return DpiGetForHwnd(refHwnd ? refHwnd : hwnd);
}

// gGuiRoundedPopups: DWM rounded corners and subtle border instead of the classic 1px black frame
static void TooltipApplyCorners(HWND hwnd) {
    const WCHAR* kPropRounded = L"SumatraTooltipRounded";
    const WCHAR* kPropHadBorder = L"SumatraTooltipHadBorder";
    DwmSetWindowAttributeProc setAttr = GetDwmSetWindowAttribute();
    if (!setAttr) {
        return;
    }
    bool rounded = gGuiRoundedPopups;
    bool wasRounded = GetPropW(hwnd, kPropRounded) != nullptr;
    if (!rounded && !wasRounded) {
        return;
    }
    HwndToggleWsBorder(hwnd, rounded, kPropHadBorder, wasRounded);
    if (rounded) {
        SetPropW(hwnd, kPropRounded, (HANDLE)1);
    } else {
        RemovePropW(hwnd, kPropRounded);
    }
    int corner = rounded ? kDwmwcpRoundSmall : kDwmwcpDefault;
    setAttr(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    bool light = IsLightColor(gColsWin[kColWinBg]);
    Color bg = light ? MkGray(0xf9) : MkGray(0x2c);
    COLORREF border =
        rounded ? (COLORREF)BlendOver(light ? kColBlack : kColWhite, bg, light ? 0x20 : 0x1c) : kDwmColorDefault;
    setAttr(hwnd, kDwmwaBorderColor, &border, sizeof(border));
    if (DwmExtendFrameIntoClientAreaProc extend = GetDwmExtendFrame()) {
        // Keep 0 glass margins so DWM never turns client pixels transparent;
        // DWMWCP_ROUND_SMALL + DWMWA_BORDER_COLOR still round and border the popup.
        MARGINS margins{0, 0, 0, 0};
        extend(hwnd, &margins);
    }
    int dpi = TooltipDpi(hwnd);
    RECT margin{rounded ? DpiScaleByDpi(dpi, 9) : 0, rounded ? DpiScaleByDpi(dpi, 6) : 0,
                rounded ? DpiScaleByDpi(dpi, 9) : 0, rounded ? DpiScaleByDpi(dpi, 8) : 0};
    SendMessageW(hwnd, TTM_SETMARGIN, 0, (LPARAM)&margin);
}

static Color TooltipBgColor() {
    GuiColorsInitIfNeeded();
    return gGuiRoundedPopups ? (IsLightColor(gColsWin[kColWinBg]) ? MkGray(0xf9) : MkGray(0x2c)) : gColsWin[kColWinBg];
}

static void TooltipSendColors(HWND hwnd) {
    Color bg = TooltipBgColor();
    SendMessageW(hwnd, TTM_SETTIPBKCOLOR, (WPARAM)bg, 0);
    SendMessageW(hwnd, TTM_SETTIPTEXTCOLOR, (WPARAM)gColsWin[kColWinText], 0);
}

static int TooltipGetDisplayText(HWND hwnd, WCHAR* stackBuf, int stackCap, WCHAR** outBuf) {
    *outBuf = stackBuf;
    int n = GetWindowTextLengthW(hwnd);
    if (n > 0) {
        WCHAR* buf = stackBuf;
        if (n >= stackCap) {
            buf = (WCHAR*)malloc((size_t)(n + 1) * sizeof(WCHAR));
            if (!buf) {
                return 0;
            }
            *outBuf = buf;
        }
        return GetWindowTextW(hwnd, buf, n + 1);
    }
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.lpszText = stackBuf;
    if (SendMessageW(hwnd, TTM_GETCURRENTTOOLW, 0, (LPARAM)&ti) && ti.hwnd) {
        stackBuf[0] = 0;
        ti.lpszText = stackBuf;
        SendMessageW(hwnd, TTM_GETTEXTW, (WPARAM)stackCap, (LPARAM)&ti);
        return (int)wcslen(stackBuf);
    }
    return 0;
}

static void TooltipGetPadding(HWND hwnd, int& padL, int& padT, int& padR, int& padB) {
    int dpi = TooltipDpi(hwnd);
    padL = DpiScaleByDpi(dpi, 9);
    padT = DpiScaleByDpi(dpi, 6);
    padR = DpiScaleByDpi(dpi, 9);
    padB = DpiScaleByDpi(dpi, 8);
}

static void TooltipPaintToDc(HWND hwnd, HDC hdc) {
    if (!hdc) {
        return;
    }
    RECT rc{};
    if (!GetClientRect(hwnd, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) {
        return;
    }
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    // Use an opaque compatible DDB (not a 32-bit DIB with alpha=0) so DWM
    // never treats tooltip pixels as transparent.
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = dc ? CreateCompatibleBitmap(hdc, w, h) : nullptr;
    HGDIOBJ oldBmp = (dc && bmp) ? SelectObject(dc, bmp) : nullptr;
    HDC drawDc = (dc && bmp) ? dc : hdc;

    Color bg = TooltipBgColor();
    HBRUSH br = CreateSolidBrush(bg);
    FillRect(drawDc, &rc, br);
    DeleteObject(br);

    WCHAR stackBuf[512]{};
    WCHAR* text = nullptr;
    int textLen = TooltipGetDisplayText(hwnd, stackBuf, dimof(stackBuf), &text);
    if (textLen > 0) {
        int padL = 0, padT = 0, padR = 0, padB = 0;
        TooltipGetPadding(hwnd, padL, padT, padR, padB);
        RECT trc{rc.left + padL, rc.top + padT, std::max(rc.left + padL, rc.right - padR),
                 std::max(rc.top + padT, rc.bottom - padB)};
        HFONT font = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
        HGDIOBJ prevFont = font ? SelectObject(drawDc, font) : nullptr;
        SetBkMode(drawDc, TRANSPARENT);
        SetTextColor(drawDc, (COLORREF)gColsWin[kColWinText]);
        UINT fmt = DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX;
        if (HwndIsRtl(hwnd)) {
            fmt |= DT_RIGHT | DT_RTLREADING;
        }
        DrawTextW(drawDc, text, textLen, &trc, fmt);
        if (prevFont) {
            SelectObject(drawDc, prevFont);
        }
    }
    if (text && text != stackBuf) {
        free(text);
    }
    if (dc && bmp) {
        BitBlt(hdc, rc.left, rc.top, w, h, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
    }
    if (bmp) {
        DeleteObject(bmp);
    }
    if (dc) {
        DeleteDC(dc);
    }
}

static Size TooltipMeasureWin11(HWND hwnd) {
    WCHAR stackBuf[512]{};
    WCHAR* text = nullptr;
    int textLen = TooltipGetDisplayText(hwnd, stackBuf, dimof(stackBuf), &text);
    if (textLen <= 0) {
        if (text && text != stackBuf) {
            free(text);
        }
        return {};
    }
    int dpi = TooltipDpi(hwnd);
    int padL = 0, padT = 0, padR = 0, padB = 0;
    TooltipGetPadding(hwnd, padL, padT, padR, padB);
    int maxTextW = std::max(32, DpiScaleByDpi(dpi, 320) - padL - padR);
    HDC hdc = GetDC(hwnd);
    HFONT font = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
    HGDIOBJ prevFont = font ? SelectObject(hdc, font) : nullptr;
    RECT calc{0, 0, maxTextW, 0};
    DrawTextW(hdc, text, textLen, &calc, DT_CALCRECT | DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    if (prevFont) {
        SelectObject(hdc, prevFont);
    }
    ReleaseDC(hwnd, hdc);
    if (text != stackBuf) {
        free(text);
    }
    // Small width slack prevents ClearType overhang from wrapping the last word.
    return {(calc.right - calc.left) + padL + padR + DpiScaleByDpi(dpi, 4), (calc.bottom - calc.top) + padT + padB};
}

constexpr UINT_PTR kTooltipThemeSubclassId = 0x700171b0;
constexpr const WCHAR* kPropTooltipNoTheme = L"SumatraTooltipNoTheme";

static LRESULT CALLBACK TooltipThemeSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, TooltipThemeSubclass, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (msg == WM_ERASEBKGND && wp) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH br = CreateSolidBrush(TooltipBgColor());
        FillRect((HDC)wp, &rc, br);
        DeleteObject(br);
        return 1;
    }
    if (gGuiRoundedPopups && msg == WM_PRINTCLIENT && wp) {
        TooltipPaintToDc(hwnd, (HDC)wp);
        return 0;
    }
    if (gGuiRoundedPopups && msg == WM_PAINT && wp == 0) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc) {
            TooltipPaintToDc(hwnd, hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (gGuiRoundedPopups && msg == WM_SIZE) {
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (msg == WM_THEMECHANGED || msg == WM_SYSCOLORCHANGE || msg == WM_STYLECHANGED) {
        LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
        TooltipSendColors(hwnd);
        return res;
    }
    if (msg == WM_SHOWWINDOW && wp) {
        TooltipSendColors(hwnd);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void TooltipApplyColors(HWND hwnd) {
    if (!hwnd) {
        return;
    }
    GuiColorsInitIfNeeded();
    // TOOLTIPS_CLASS ships with a visual style; TTM_SETTIP* colors are
    // ignored until the style is stripped (issue #6000). Strip only once so
    // repeated Add() calls don't emit WM_THEMECHANGED and reset colors.
    if (!GetPropW(hwnd, kPropTooltipNoTheme)) {
        SetWindowTheme(hwnd, L"", L"");
        SetPropW(hwnd, kPropTooltipNoTheme, (HANDLE)1);
    }
    // Apply corners/style changes BEFORE TTM_SETTIP* because SWP_FRAMECHANGED
    // inside HwndToggleWsBorder can reset comctl32 tooltip colors to COLOR_INFOBK.
    TooltipApplyCorners(hwnd);
    TooltipSendColors(hwnd);
    SetWindowSubclass(hwnd, TooltipThemeSubclass, kTooltipThemeSubclassId, 0);
}

void TooltipApplyTheme(HWND hwnd) {
    TooltipApplyColors(hwnd);
}

//--- Tooltip

// https://docs.microsoft.com/en-us/windows/win32/controls/tooltip-control-reference

static Kind kindTooltip = "tooltip";

static AtomicInt gTolltipID = 0;

// Canvas infotips (home thumbnails, page elements) are shown from WM_SETCURSOR
// via SetSingle. TTF_SUBCLASS on the canvas breaks after open→close→home
// (tooltip control subclasses the canvas; document UI / UIA / child edit
// churn leaves mouse tracking dead). Track mode shows/hides under our control
// and never subclasses the canvas.
static constexpr UINT kTrackToolFlags = TTF_TRACK | TTF_ABSOLUTE | TTF_TRANSPARENT;

static int GetNextTooltipID() {
    return AtomicIntInc(&gTolltipID);
}

int TooltipGetCount(HWND hwnd) {
    int n = (int)SendMessageW(hwnd, TTM_GETTOOLCOUNT, 0, 0);
    return n;
}

void TooltipRemoveAll(HWND hwnd) {
    if (!hwnd) {
        return;
    }
    int n = TooltipGetCount(hwnd);
    for (int i = n - 1; i >= 0; i--) {
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        BOOL ok = (BOOL)SendMessageW(hwnd, TTM_ENUMTOOLSW, i, (LPARAM)&ti);
        if (ok) {
            SendMessageW(hwnd, TTM_DELTOOLW, 0, (LPARAM)&ti);
        }
    }
}

static TempStr TooltipGetTextTemp(HWND hwnd, HWND owner, int id) {
    WCHAR buf[512] = {};
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = owner;
    ti.uId = (UINT_PTR)id;
    ti.lpszText = buf;
    SendMessageW(hwnd, TTM_GETTEXT, 512, (LPARAM)&ti);
    return ToUtf8Temp(buf);
}

constexpr int kMultilineInfotipWidthPx = 500;

static void SetMaxWidthForText(HWND hwnd, Str s, bool multiline) {
    int dx = -1;
    if (gGuiRoundedPopups) {
        dx = DpiScaleByDpi(TooltipDpi(hwnd), 320);
    } else if (multiline || str::ContainsChar(s, '\n')) {
        // TODO: dpi scale
        dx = kMultilineInfotipWidthPx;
    }
    SendMessageW(hwnd, TTM_SETMAXTIPWIDTH, 0, dx);
}

static bool TooltipUpdateText(HWND hwnd, HWND owner, int id, Str s, bool multiline) {
    // avoid flickering
    TempStr s2 = TooltipGetTextTemp(hwnd, owner, id);
    if (str::Eq(s, s2)) {
        return false;
    }

    SetMaxWidthForText(hwnd, s, multiline);
    TempWStr ws = ToWStrTemp(s);
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = owner;
    ti.uId = (UINT_PTR)id;
    ti.lpszText = (WCHAR*)ws.s;
    ti.uFlags = kTrackToolFlags;
    SendMessageW(hwnd, TTM_UPDATETIPTEXT, 0, (LPARAM)&ti);
    bool isRtl = IsTextRtl(ws);
    HwndSetRtl(hwnd, isRtl);
    return true;
}

static void TooltipUpdateRect(HWND hwnd, HWND owner, int id, const Rect& rc) {
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = owner;
    ti.uId = (UINT_PTR)id;
    ti.rect = ToRECT(rc);
    SendMessageW(hwnd, TTM_NEWTOOLRECT, 0, (LPARAM)&ti);
}

static void TooltipTrackDeactivate(HWND hwndTT, HWND owner, int id) {
    if (!hwndTT || !owner || id == 0) {
        return;
    }
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = owner;
    ti.uId = (UINT_PTR)id;
    ti.uFlags = kTrackToolFlags;
    SendMessageW(hwndTT, TTM_TRACKACTIVATE, FALSE, (LPARAM)&ti);
}

// Tip bubble size after the tool exists (for placement under a keyboard selection).
static Size TooltipGetBubbleSize(HWND hwndTT, HWND owner, int id) {
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = owner;
    ti.uId = (UINT_PTR)id;
    ti.uFlags = kTrackToolFlags;
    LRESULT lr = SendMessageW(hwndTT, TTM_GETBUBBLESIZE, 0, (LPARAM)&ti);
    if (!lr) {
        return {};
    }
    return {LOWORD(lr), HIWORD(lr)};
}

// TTF_ABSOLUTE disables the tooltip control's own edge-flip, so a wide
// annotation / link tip at the right (or bottom) of the screen was clipped
// (issue #6002). Shift (x,y) so a tip of size tipSz stays in the work area.
static void ClampTipPosToWorkArea(int& x, int& y, Size tipSz) {
    if (tipSz.dx <= 0 || tipSz.dy <= 0) {
        return;
    }
    HMONITOR mon = MonitorFromPoint(POINT{x, y}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) {
        return;
    }
    RECT wa = mi.rcWork;
    if (x + tipSz.dx > wa.right) {
        x = wa.right - tipSz.dx;
    }
    x = std::max<LONG>(x, wa.left);
    if (y + tipSz.dy > wa.bottom) {
        y = wa.bottom - tipSz.dy;
    }
    y = std::max<LONG>(y, wa.top);
}

static void TooltipMoveOntoWorkArea(HWND hwndTT) {
    if (!hwndTT) {
        return;
    }
    RECT wr;
    if (!GetWindowRect(hwndTT, &wr)) {
        return;
    }
    int x = wr.left;
    int y = wr.top;
    Size sz{wr.right - wr.left, wr.bottom - wr.top};
    ClampTipPosToWorkArea(x, y, sz);
    if (x != wr.left || y != wr.top) {
        SetWindowPos(hwndTT, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static void TooltipTrackActivateAtScreen(HWND hwndTT, HWND owner, int id, int screenX, int screenY) {
    if (!hwndTT || !owner || id == 0) {
        return;
    }
    SendMessageW(hwndTT, TTM_TRACKPOSITION, 0, MAKELPARAM(screenX, screenY));
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = owner;
    ti.uId = (UINT_PTR)id;
    ti.uFlags = kTrackToolFlags;
    SendMessageW(hwndTT, TTM_TRACKACTIVATE, TRUE, (LPARAM)&ti);
    if (gGuiRoundedPopups) {
        Size sz = TooltipMeasureWin11(hwndTT);
        if (sz.dx > 0 && sz.dy > 0) {
            int x = screenX;
            int y = screenY;
            ClampTipPosToWorkArea(x, y, sz);
            SetWindowPos(hwndTT, nullptr, x, y, sz.dx, sz.dy, SWP_NOZORDER | SWP_NOACTIVATE);
            RedrawWindow(hwndTT, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            return;
        }
    }
    // TTM_GETBUBBLESIZE can be 0 before the first show; use the real window.
    TooltipMoveOntoWorkArea(hwndTT);
}

static void TooltipTrackActivateAtCursor(HWND hwndTT, HWND owner, int id) {
    if (!hwndTT || !owner || id == 0) {
        return;
    }
    POINT pt;
    if (!GetCursorPos(&pt)) {
        return;
    }
    // Slight offset so the tip is not under the cursor hot-spot.
    int x = pt.x + 12;
    int y = pt.y + 18;
    ClampTipPosToWorkArea(x, y, TooltipGetBubbleSize(hwndTT, owner, id));
    TooltipTrackActivateAtScreen(hwndTT, owner, id, x, y);
}

constexpr const WCHAR* kWin11TooltipClass = L"SUMATRA_WIN11_TOOLTIP";
static bool gWin11TooltipClassRegistered = false;

struct Win11TipState {
    Win11TipState* next = nullptr;
    Tooltip* owner = nullptr;
    HWND hwnd = nullptr;
    HWND parent = nullptr;
    Str text;
    bool isRtl = false;
    bool visible = false;

    ~Win11TipState() {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        str::Free(text);
    }
};

static Win11TipState* gWin11Tips = nullptr;

static Win11TipState* FindWin11Tip(Tooltip* owner) {
    for (Win11TipState* st = gWin11Tips; st; st = st->next) {
        if (st->owner == owner) {
            return st;
        }
    }
    return nullptr;
}

static Win11TipState* EnsureWin11Tip(Tooltip* owner) {
    Win11TipState* st = FindWin11Tip(owner);
    if (!st) {
        st = new Win11TipState();
        st->owner = owner;
        st->parent = owner->parent;
        ListInsertFront(&gWin11Tips, st);
    }
    st->parent = owner->parent;
    return st;
}

static void RemoveWin11Tip(Tooltip* owner) {
    Win11TipState** pp = &gWin11Tips;
    while (*pp) {
        if ((*pp)->owner == owner) {
            Win11TipState* cur = *pp;
            *pp = cur->next;
            delete cur;
            return;
        }
        pp = &(*pp)->next;
    }
}

static void PaintWin11TipWindow(Win11TipState* st, HDC hdc) {
    if (!st || !st->hwnd || !hdc) {
        return;
    }
    RECT rc{};
    if (!GetClientRect(st->hwnd, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) {
        return;
    }
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = dc ? CreateCompatibleBitmap(hdc, w, h) : nullptr;
    HGDIOBJ oldBmp = (dc && bmp) ? SelectObject(dc, bmp) : nullptr;
    HDC drawDc = (dc && bmp) ? dc : hdc;

    Color bg = TooltipBgColor();
    HBRUSH br = CreateSolidBrush(bg);
    FillRect(drawDc, &rc, br);
    DeleteObject(br);

    if (st->text && len(st->text) > 0) {
        int padL = 0, padT = 0, padR = 0, padB = 0;
        TooltipGetPadding(st->hwnd, padL, padT, padR, padB);
        RECT trc{rc.left + padL, rc.top + padT, std::max(rc.left + padL, rc.right - padR),
                 std::max(rc.top + padT, rc.bottom - padB)};
        HFONT font = st->owner ? st->owner->GetHFont() : nullptr;
        HGDIOBJ prevFont = font ? SelectObject(drawDc, font) : nullptr;
        TempWStr ws = ToWStrTemp(st->text);
        SetBkMode(drawDc, TRANSPARENT);
        SetTextColor(drawDc, (COLORREF)gColsWin[kColWinText]);
        UINT fmt = DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX;
        if (st->isRtl) {
            fmt |= DT_RIGHT | DT_RTLREADING;
        }
        DrawTextW(drawDc, ws.s, ws.len, &trc, fmt);
        if (prevFont) {
            SelectObject(drawDc, prevFont);
        }
    }
    if (dc && bmp) {
        BitBlt(hdc, rc.left, rc.top, w, h, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
    }
    if (bmp) {
        DeleteObject(bmp);
    }
    if (dc) {
        DeleteDC(dc);
    }
}

static LRESULT CALLBACK Win11TooltipWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = (Win11TipState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PRINTCLIENT && wp) {
        PaintWin11TipWindow(st, (HDC)wp);
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc) {
            PaintWin11TipWindow(st, hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND EnsureWin11TipHwnd(Win11TipState* st) {
    if (st->hwnd) {
        return st->hwnd;
    }
    if (!gWin11TooltipClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = Win11TooltipWndProc;
        wc.hInstance = GetInstance();
        wc.lpszClassName = kWin11TooltipClass;
        RegisterClassExW(&wc);
        gWin11TooltipClassRegistered = true;
    }
    DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    HWND owner = st->parent ? GetAncestor(st->parent, GA_ROOT) : nullptr;
    st->hwnd =
        CreateWindowExW(exStyle, kWin11TooltipClass, L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr, GetInstance(), st);
    return st->hwnd;
}

static void HideWin11Tip(Tooltip* owner) {
    Win11TipState* st = FindWin11Tip(owner);
    if (!st || !st->hwnd || !st->visible) {
        return;
    }
    st->visible = false;
    ShowWindow(st->hwnd, SW_HIDE);
}

static int ShowWin11TipAt(Tooltip* owner, Str s, int screenX, int screenY, int maxRightScreen) {
    Win11TipState* st = EnsureWin11Tip(owner);
    HWND hwnd = EnsureWin11TipHwnd(st);
    if (!hwnd) {
        return -1;
    }
    str::ReplaceWithCopy(&st->text, s);
    TempWStr ws = ToWStrTemp(s);
    st->isRtl = IsTextRtl(ws);

    GuiColorsInitIfNeeded();
    Color bg = TooltipBgColor();
    bool light = IsLightColor(bg);
    if (DwmSetWindowAttributeProc setAttr = GetDwmSetWindowAttribute()) {
        int corner = kDwmwcpRoundSmall;
        setAttr(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
        COLORREF border = (COLORREF)BlendOver(light ? kColBlack : kColWhite, bg, light ? 0x20 : 0x1c);
        setAttr(hwnd, kDwmwaBorderColor, &border, sizeof(border));
    }

    int dpi = DpiGetForHwnd(st->parent ? st->parent : hwnd);
    int padL = DpiScaleByDpi(dpi, 9);
    int padT = DpiScaleByDpi(dpi, 6);
    int padR = DpiScaleByDpi(dpi, 9);
    int padB = DpiScaleByDpi(dpi, 8);
    int maxTextW = std::max(32, DpiScaleByDpi(dpi, 320) - padL - padR);

    HDC hdc = GetDC(hwnd);
    HFONT font = owner ? owner->GetHFont() : nullptr;
    HGDIOBJ prevFont = font ? SelectObject(hdc, font) : nullptr;
    RECT calc{0, 0, maxTextW, 0};
    DrawTextW(hdc, ws.s, ws.len, &calc, DT_CALCRECT | DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    if (prevFont) {
        SelectObject(hdc, prevFont);
    }
    ReleaseDC(hwnd, hdc);

    Size tipSz{(calc.right - calc.left) + padL + padR + DpiScaleByDpi(dpi, 4), (calc.bottom - calc.top) + padT + padB};
    int x = screenX;
    int y = screenY;
    if (maxRightScreen > 0 && x + tipSz.dx > maxRightScreen) {
        x = maxRightScreen - tipSz.dx;
    }
    ClampTipPosToWorkArea(x, y, tipSz);

    SetWindowPos(hwnd, HWND_TOPMOST, x, y, tipSz.dx, tipSz.dy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    st->visible = true;
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    return 1;
}

Tooltip::Tooltip() {
    kind = kindTooltip;
}

Tooltip::~Tooltip() {
    RemoveWin11Tip(this);
    str::Free(lastText);
}

HWND Tooltip::Create(const CreateArgs& args) {
    CreateControlArgs cargs;
    cargs.className = TOOLTIPS_CLASS;
    cargs.font = args.font;
    cargs.isRtl = args.isRtl;
    // Popup tip window; do not set cargs.parent (that would force WS_CHILD).
    cargs.style = WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP;
    cargs.exStyle = WS_EX_TOPMOST;
    cargs.visible = false;

    parent = args.parent;

    ControlBase::CreateControl(cargs);
    SetDelayTime(TTDT_AUTOPOP, 32767);
    TooltipApplyColors(hwnd);
    return hwnd;
}
Size Tooltip::GetIdealSize() {
    // not used as this is top-level window
    return {100, 32};
}

int Tooltip::Add(Str s, const Rect& rc, bool multiline) {
    TooltipApplyColors(hwnd);
    int id = GetNextTooltipID();
    SetMaxWidthForText(hwnd, s, multiline);
    TempWStr ws = ToWStrTemp(s);
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = parent;
    ti.uId = (UINT_PTR)id;
    ti.uFlags = kTrackToolFlags;
    ti.rect = ToRECT(rc);
    ti.lpszText = (WCHAR*)ws.s;
    BOOL ok = (BOOL)SendMessageW(hwnd, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    if (!ok) {
        logf("Tooltip::Add: TTM_ADDTOOLW failed\n");
        return -1;
    }
    bool isRtl = IsTextRtl(ws);
    HwndSetRtl(hwnd, isRtl);
    VecAppend(tooltipIds, id);
    return id;
}

TempStr Tooltip::GetTextTemp(int id) {
    return TooltipGetTextTemp(hwnd, parent, id);
}

void Tooltip::Update(int id, Str s, const Rect& rc, bool multiline) {
    TooltipUpdateText(hwnd, parent, id, s, multiline);
    TooltipUpdateRect(hwnd, parent, id, rc);
}

// this assumes we only have at most one tool per this tooltip
int Tooltip::SetSingle(Str s, const Rect& rc, bool multiline) {
    if (!hwnd || !parent) {
        return -1;
    }
    if (len(s) > 256) {
        // pathological cases make for tooltips that take too long to display
        // https://github.com/sumatrapdfreader/sumatrapdf/issues/2814
        s = Str(ShortenStringUtf8InTheMiddleTemp(s, 250));
    }

    // Same tip text: keep the tool and leave it where it first appeared.
    // Re-tracking to the cursor made the bubble follow the mouse inside the
    // same control (home-page buttons, rich-text links, canvas infotips).
    // Compare against lastText, not TTM_GETTEXT: the latter can fail to echo
    // the string back and would then re-create the tip on every WM_SETCURSOR.
    if (gGuiRoundedPopups) {
        if (str::Eq(s, lastText)) {
            if (Win11TipState* st = FindWin11Tip(this); st && st->visible) {
                return 1;
            }
        }
        Delete();
        POINT pt{};
        if (!GetCursorPos(&pt)) {
            return -1;
        }
        str::ReplaceWithCopy(&lastText, s);
        return ShowWin11TipAt(this, s, pt.x + 12, pt.y + 18, 0);
    }

    if (len(tooltipIds) == 1 && str::Eq(s, lastText)) {
        TooltipUpdateRect(hwnd, parent, tooltipIds[0], rc);
        return tooltipIds[0];
    }

    // Different text or no tool: replace.
    Delete();
    int id = Add(s, rc, multiline);
    if (id < 0) {
        return -1;
    }
    str::ReplaceWithCopy(&lastText, s);
    TooltipTrackActivateAtCursor(hwnd, parent, id);
    return id;
}

// Like SetSingle, but pins the tip at screenPos. If maxRightScreen > 0, shifts
// left so the bubble's right edge does not pass that x (e.g. last thumbnail).
// Also keeps the bubble inside the monitor work area when size is known.
int Tooltip::SetSingleAt(Str s, const Rect& rc, Point screenPos, bool multiline, int maxRightScreen, int maxLen) {
    if (!hwnd || !parent) {
        return -1;
    }
    if (len(s) > maxLen) {
        s = Str(ShortenStringUtf8InTheMiddleTemp(s, maxLen - 6));
    }

    if (gGuiRoundedPopups) {
        if (str::Eq(s, lastText)) {
            if (Win11TipState* st = FindWin11Tip(this); st && st->visible) {
                return 1;
            }
        }
        Delete();
        str::ReplaceWithCopy(&lastText, s);
        return ShowWin11TipAt(this, s, screenPos.x, screenPos.y, maxRightScreen);
    }

    int id = -1;
    if (len(tooltipIds) == 1 && str::Eq(s, lastText)) {
        id = tooltipIds[0];
        TooltipUpdateRect(hwnd, parent, id, rc);
    }
    if (id < 0) {
        Delete();
        id = Add(s, rc, multiline);
        if (id < 0) {
            return -1;
        }
    }
    str::ReplaceWithCopy(&lastText, s);

    Size tipSz = TooltipGetBubbleSize(hwnd, parent, id);
    int x = screenPos.x;
    int y = screenPos.y;
    if (tipSz.dx > 0) {
        if (maxRightScreen > 0 && x + tipSz.dx > maxRightScreen) {
            x = maxRightScreen - tipSz.dx;
        }
    }
    ClampTipPosToWorkArea(x, y, tipSz);
    TooltipTrackActivateAtScreen(hwnd, parent, id, x, y);
    return id;
}

int Tooltip::Count() {
    if (gGuiRoundedPopups) {
        Win11TipState* st = FindWin11Tip(this);
        return (st && st->visible) ? 1 : 0;
    }
    if (!hwnd) {
        return 0;
    }
    return TooltipGetCount(hwnd);
}

HWND Tooltip::VisibleHwnd() {
    if (gGuiRoundedPopups) {
        Win11TipState* st = FindWin11Tip(this);
        return (st && st->visible && st->hwnd) ? st->hwnd : nullptr;
    }
    return hwnd;
}

void Tooltip::Delete(int id) {
    (void)id;
    HideWin11Tip(this);
    str::Free(lastText);
    lastText = {};
    if (!hwnd) {
        VecReset(tooltipIds);
        return;
    }
    if (len(tooltipIds) > 0) {
        TooltipTrackDeactivate(hwnd, parent, tooltipIds[0]);
    }
    SendMessageW(hwnd, TTM_POP, 0, 0);
    TooltipRemoveAll(hwnd);
    VecReset(tooltipIds);
}

// https://docs.microsoft.com/en-us/windows/win32/controls/ttm-setdelaytime
// type is: TTDT_AUTOPOP, TTDT_INITIAL, TTDT_RESHOW, TTDT_AUTOMATIC
// timeInMs is max 32767 (~32 secs)
void Tooltip::SetDelayTime(int type, int timeInMs) {
    ReportIf(!IsValidDelayType(type));
    ReportIf(timeInMs < 0);
    ReportIf(timeInMs > 32767);
    SendMessageW(hwnd, TTM_SETDELAYTIME, type, (LPARAM)timeInMs);
}
