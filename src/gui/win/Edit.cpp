/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/AutoWin.h"
#include "base/Win.h"
#include "base/UITask.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"

#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/GuiColors.h"
#include "gui/Gfx.h"
#include "gui/win/WinGui.h"

//--- Edit

// the base/Win.h edit helpers, taking the control instead of its HWND
static HWND HwndOf(Edit* e) {
    return e ? e->hwnd : nullptr;
}

void EditSelectAll(Edit* e) {
    EditSelectAll(HwndOf(e));
}

void EditSelectText(Edit* e, int start, int end) {
    EditSelectText(HwndOf(e), start, end);
}

void EditGetSelection(Edit* e, int& start, int& end) {
    EditGetSelection(HwndOf(e), start, end);
}

void EditSetCursorPos(Edit* e, int pos) {
    EditSetCursorPos(HwndOf(e), pos);
}

void EditSetCursorPosAtEnd(Edit* e) {
    EditSetCursorPosAtEnd(HwndOf(e));
}

int EditGetTextLen(Edit* e) {
    return EditGetTextLen(HwndOf(e));
}

void EditSetModified(Edit* e, bool on) {
    EditSetModified(HwndOf(e), on);
}

bool EditIsModified(Edit* e) {
    return EditIsModified(HwndOf(e));
}

void EditSetCueText(Edit* e, Str s) {
    EditSetCueText(HwndOf(e), s);
}

void EditSetMargins(Edit* e, int left, int right) {
    EditSetMargins(HwndOf(e), left, right);
}

void EditSetNumbersOnly(Edit* e, bool on) {
    EditSetNumbersOnly(HwndOf(e), on);
}

void EditSetPasswordVisible(Edit* e, bool show) {
    EditSetPasswordVisible(HwndOf(e), show);
}

void EditSetFocus(Edit* e) {
    HwndSetFocus(HwndOf(e));
}

// after the current mouse/focus message so the edit's default processing
// does not undo the selection
static void DelayedEditSelectAll(HWND hwnd) {
    if (hwnd && ::IsWindow(hwnd)) {
        EditSelectAll(hwnd);
    }
}

void PostDelayedEditSelectAll(HWND hwnd) {
    if (!hwnd) {
        return;
    }
    uitask::Post(MkFunc0(DelayedEditSelectAll, hwnd), "DelayedEditSelectAll");
}

// https://docs.microsoft.com/en-us/windows/win32/controls/edit-controls

// TODO:
// - expose EN_UPDATE
// https://docs.microsoft.com/en-us/windows/win32/controls/en-update
// - fuller border decorations via WM_NCCALCSIZE / WM_NCPAINT / WM_NCHITTEST
//   etc., http://www.catch22.net/tuts/insert-buttons-edit-control

static Kind kindEdit = "edit";

// 1px non-client underline for withBottomBorder (must not sit in the client
// area: edit client paint on typing would overwrite a WM_PAINT GetDC line)
static constexpr int kEditBottomBorderDy = 1;

static int EditWidthForChars(PlatformFont* font, int nChars) {
    if (nChars <= 0) {
        return 0;
    }
    return font->averageCharWidth * nChars;
}

Edit::Edit() {
    kind = kindEdit;
}

Edit::~Edit() {}

// null restores the edit's own cursor (I-beam). Must not be done with
// GCLP_HCURSOR: that is per window class (WC_EDIT), i.e. every edit in the
// process, so one edit would change the cursor of all the others
void Edit::SetCursorId(LPWSTR id) {
    cursorId = id;
}

// set preferred / max width to ~nChars average character widths (0 clears)
void Edit::SetIdealWidthChars(int nChars) {
    if (!hwnd || nChars <= 0) {
        idealDx = 0;
        return;
    }
    idealDx = EditWidthForChars(font, nChars);
}

// cap GetIdealSize width at ≈ nChars average character widths (0 clears)
void Edit::SetMaxWidthChars(int nChars) {
    if (!hwnd || nChars <= 0) {
        maxDx = 0;
        return;
    }
    maxDx = EditWidthForChars(font, nChars);
}

void Edit::SetIdealWidthFromText(Str s, int extraPx) {
    if (!hwnd || len(s) == 0) {
        return;
    }
    HDC dc = GetDC(hwnd);
    Size sz;
    {
        AutoRestoreFont selectFont(dc, GetHFont());
        // GetTextExtent, not HwndMeasureText: DT_EDITCONTROL underestimates digits
        sz = HdcGetTextExtentPoint32(dc, s);
    }
    ReleaseDC(hwnd, dc);
    idealDx = sz.dx + extraPx;
}

// 0 shows the real text; the bullet matches the old password dialog.
HWND Edit::Create(const CreateArgs& args) {
    // https://docs.microsoft.com/en-us/windows/win32/controls/edit-control-styles
    onWndProc = MkMethod1<Edit, ControlBase::WndProcEvent*, &Edit::WndProc>(this);
    onCommand = MkMethod1<Edit, ControlBase::CommandEvent*, &Edit::OnCommand>(this);
    onMessageReflect = MkMethod1<Edit, ControlBase::MessageReflectEvent*, &Edit::OnMessageReflect>(this);
    CreateControlArgs cargs;
    cargs.className = WC_EDITW;
    cargs.parent = args.parent;
    cargs.font = args.font;
    cargs.isRtl = args.isRtl;
    cargs.visible = args.visible;
    cargs.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP;
    cargs.style |= args.alignRight ? ES_RIGHT : ES_LEFT;
    if (args.numbersOnly) {
        cargs.style |= ES_NUMBER;
    }
    if (args.isPassword) {
        cargs.style |= ES_PASSWORD;
    }
    if (args.withBorder) {
        createdWithBorder = true;
        // no WS_EX_CLIENTEDGE: a themed edit draws a blue bottom accent (Win11)
        createdWithFrame = true;
    }
    if (args.withFrame) {
        createdWithFrame = true;
    }
    createdWithBottomBorder = args.withBottomBorder && !createdWithFrame;
    centerTextVert = args.centerTextVert && !args.isMultiLine;
    selectAllOnFocus = args.selectAllOnFocus;
    if (args.isMultiLine) {
        cargs.style |= ES_MULTILINE | ES_WANTRETURN;
        cargs.style |= args.noScrollBars ? ES_AUTOVSCROLL : WS_VSCROLL;
        if (args.noWrap) {
            cargs.style |= ES_AUTOHSCROLL;
            if (!args.noScrollBars) {
                cargs.style |= WS_HSCROLL;
            }
        }
    } else {
        cargs.style |= ES_AUTOHSCROLL;
    }
    idealSizeLines = args.idealSizeLines;
    idealSizeLines = std::max(idealSizeLines, 1);
    ControlBase::CreateControl(cargs);
    if (!hwnd) {
        return nullptr;
    }
    // Windows 11 themes keep the scrollbar theme on scrollable multiline edits
    bool keepScrollTheme = gGuiRoundedPopups && (cargs.style & (WS_HSCROLL | WS_VSCROLL)) != 0;
    if (args.noTheme || (createdWithFrame && !keepScrollTheme)) {
        // strip the Win11 CFD/fluent style so it cannot draw a blue accent
        SetWindowTheme(hwnd, L"", L"");
    }
    // character-based ideal/max width (needs hwnd + font for measurement)
    if (args.idealWidthChars > 0) {
        SetIdealWidthChars(args.idealWidthChars);
    }
    if (args.maxWidthChars > 0) {
        SetMaxWidthChars(args.maxWidthChars);
    }
    if (args.textPadding > 0) {
        textPadding = DpiScale(args.textPadding);
    }
    if (args.marginLeft || args.marginRight) {
        EditSetMargins(hwnd, args.marginLeft, args.marginRight);
    }
    SizeToIdealSize(this);
    ApplyTextPadding();

    if (createdWithBottomBorder || createdWithFrame || centerTextVert) {
        // apply the NC strip from WM_NCCALCSIZE (frame and/or vertical centering)
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    if (args.cueText) {
        EditSetCueText(hwnd, args.cueText);
    }
    if (args.text) {
        SetText(args.text);
    }
    return hwnd;
}

// inset the text from the client edges by textPadding. The edit control resets
// its formatting rectangle to the full client area on every resize, so this has
// to be re-applied after each WM_SIZE. Ignored by single-line edit controls.
void Edit::ApplyTextPadding() {
    if (!hwnd) {
        return;
    }
    if (textPadding <= 0) {
        // a padding set before (by a Windows 11 theme) goes back to the edit's
        // default formatting rectangle, margins included
        if (textPaddingApplied) {
            textPaddingApplied = false;
            SendMessageW(hwnd, EM_SETRECTNP, 0, 0);
        }
        return;
    }
    RECT rc;
    GetClientRect(hwnd, &rc);
    InflateRect(&rc, -textPadding, -textPadding);
    if (rc.right <= rc.left || rc.bottom <= rc.top) {
        return;
    }
    SendMessageW(hwnd, EM_SETRECTNP, 0, (LPARAM)&rc);
    textPaddingApplied = true;
}

// A single-line edit scrolls horizontally to keep the caret visible but never
// scrolls back when it gets wider. Text set while the edit was still narrow (before
// layout) would otherwise stay cut off with the space after it empty (#6702).
// Re-scroll from the start and restore the selection; that scrolls only as much
// as the new width requires.
void Edit::ScrollToFitAfterResize() {
    if (!hwnd || bit::IsMaskSet(GetWindowLong(hwnd, GWL_STYLE), (long)ES_MULTILINE)) {
        return;
    }
    RECT rc;
    SendMessageW(hwnd, EM_GETRECT, 0, (LPARAM)&rc);
    LPARAM pt = MAKELPARAM(rc.left + 1, (rc.top + rc.bottom) / 2);
    int firstVisible = LOWORD(SendMessageW(hwnd, EM_CHARFROMPOS, 0, pt));
    if (firstVisible <= 0) {
        return;
    }
    DWORD selStart = 0, selEnd = 0;
    SendMessageW(hwnd, EM_GETSEL, (WPARAM)&selStart, (LPARAM)&selEnd);
    SendMessageW(hwnd, EM_SETSEL, 0, 0);
    SendMessageW(hwnd, EM_SETSEL, selStart, selEnd);
}

// the brush the control's client is painted with: whatever the parent answers
// to the control-color message (which our own OnMessageReflect answers when
// the colors were set), or the system default if it doesn't answer
HBRUSH Edit::CtlColorBrush(HDC hdc) {
    HWND parent = GetParent(hwnd);
    if (!parent || !hdc) {
        return nullptr;
    }
    // a read-only edit is coloured with WM_CTLCOLORSTATIC (see OnMessageReflect)
    bool readOnly = bit::IsMaskSet(GetWindowLong(hwnd, GWL_STYLE), (long)ES_READONLY);
    UINT msg = readOnly ? WM_CTLCOLORSTATIC : WM_CTLCOLOREDIT;
    auto br = (HBRUSH)SendMessageW(parent, msg, (WPARAM)hdc, (LPARAM)hwnd);
    if (!br) {
        br = (HBRUSH)DefWindowProcW(parent, msg, (WPARAM)hdc, (LPARAM)hwnd);
    }
    return br;
}

// Clipboard history and rdpclip open the clipboard the moment it changes, so
// OpenClipboard right after a copy often fails. Same pause as OpenClipboardForUpdate.
static bool OpenClipboardRetry(HWND hwnd) {
    constexpr int kTries = 10;
    constexpr int kPauseMs = 20;
    for (int i = 0; i < kTries; i++) {
        if (OpenClipboard(hwnd)) {
            return true;
        }
        Sleep(kPauseMs);
    }
    return false;
}

static WStr GetClipboardTextTemp(HWND hwnd) {
    if (!OpenClipboardRetry(hwnd)) {
        return {};
    }
    WStr res;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    WCHAR* s = h ? (WCHAR*)GlobalLock(h) : nullptr;
    if (s) {
        res = str::DupTemp(WStr(s));
        GlobalUnlock(h);
    }
    CloseClipboard();
    return res;
}

// A multi-line edit only breaks lines on CRLF. Browsers (e.g. GitHub's copy
// button) put LF-only text on the clipboard, which would paste as one line.
// Returns false to let the edit paste as usual.
static bool PasteWithCRLF(HWND hwnd) {
    DWORD style = GetWindowStyle(hwnd);
    if (!(style & ES_MULTILINE) || (style & ES_READONLY)) {
        return false;
    }
    TempStr text = ToUtf8Temp(GetClipboardTextTemp(hwnd));
    TempStr crlf = str::LFToCRLFTemp(text);
    if (len(crlf) == len(text)) {
        // no bare LF
        return false;
    }
    SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)ToWStrTemp(crlf).s);
    return true;
}

// Windows 11: the frame of a WinUI TextBox, with rounded corners. The ring
// outside the client area is 2px so that the corners' curve, which cuts across
// it, is never painted over by the edit
static bool EditRoundedFrame(Edit* e) {
    return e->createdWithFrame && gGuiRoundedPopups;
}

static int EditFrameDx(Edit* e) {
    if (!EditRoundedFrame(e)) {
        return 1;
    }
    int dpi = e->hwnd ? DpiGetForHwnd(e->hwnd) : DpiGet();
    return std::max(2, DpiScaleByDpi(dpi, 2));
}

static int EditFrameRadius(HWND hwnd) {
    return DpiScaleByDpi(DpiGetForHwnd(hwnd), 4);
}

// the color of the parent just outside `hwnd`, which a rounded control paints
// in its corners: a window region would cut them without anti-aliasing, and
// that is what made them look chopped off. The parent paints before its
// children, so its pixels on either side are already there; two sides have to
// agree (one of them may be a neighbor's edge). kColorUnset if they don't
Color HwndColorAroundChild(HWND hwnd) {
    HWND parent = hwnd ? GetParent(hwnd) : nullptr;
    if (!parent) {
        return kColorUnset;
    }
    RECT wr{};
    GetWindowRect(hwnd, &wr);
    MapWindowPoints(nullptr, parent, (POINT*)&wr, 2);
    if (wr.left > wr.right) {
        // a mirrored (RTL) parent swaps the sides
        std::swap(wr.left, wr.right);
    }
    RECT pr{};
    GetClientRect(parent, &pr);
    int midY = (wr.top + wr.bottom) / 2;
    int midX = (wr.left + wr.right) / 2;
    POINT pts[4] = {{wr.left - 1, midY}, {wr.right, midY}, {midX, wr.top - 1}, {midX, wr.bottom}};
    COLORREF seen[4];
    int n = 0;
    HDC dc = GetDC(parent);
    if (!dc) {
        return kColorUnset;
    }
    for (POINT pt : pts) {
        if (PtInRect(&pr, pt)) {
            COLORREF c = GetPixel(dc, pt.x, pt.y);
            if (c != CLR_INVALID) {
                seen[n++] = c;
            }
        }
    }
    ReleaseDC(parent, dc);
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            if (seen[i] == seen[j]) {
                return (Color)seen[i];
            }
        }
    }
    return n == 1 ? (Color)seen[0] : kColorUnset;
}

// windows 11 text box fill over `under` (resting, hovered, focused)
static Color EditWinUIFill(Color under, bool focused, bool hovered) {
    if (IsLightColor(under)) {
        if (focused) {
            return kColWhite;
        }
        return hovered ? BlendOver(MkGray(0xf9), under, 0x80) : BlendOver(kColWhite, under, 0xb3);
    }
    if (focused) {
        return BlendOver(MkRgb(0x1e, 0x1e, 0x1e), under, 0xb3);
    }
    return hovered ? BlendOver(kColWhite, under, 0x15) : BlendOver(kColWhite, under, 0x0f);
}

static bool EditHasWinUIFill(Edit* e) {
    if (!e->winuiFill || !EditRoundedFrame(e) || IsSpecialColor(e->bgColor) || !IsWindowEnabled(e->hwnd)) {
        return false;
    }
    return (GetWindowLongW(e->hwnd, GWL_STYLE) & ES_READONLY) == 0;
}

HBRUSH Edit::WinUIFillBrush(HDC hdc) {
    if (!hwnd || !hdc) {
        return nullptr;
    }
    bool enabled = IsWindowEnabled(hwnd) != FALSE;
    Color fill = kColorUnset;
    if (EditHasWinUIFill(this)) {
        bool focused = GetFocus() == hwnd;
        fill = EditWinUIFill(bgColor, focused, !focused && winuiHover);
    } else if (!enabled && winuiFill && EditRoundedFrame(this) && !IsSpecialColor(bgColor)) {
        bool light = IsLightColor(bgColor);
        fill = light ? BlendOver(MkGray(0xf9), bgColor, 0x4d) : BlendOver(kColWhite, bgColor, 0x0b);
    } else {
        return nullptr;
    }
    if (!IsSpecialColor(textColor)) {
        SetTextColor(hdc, textColor);
    }
    SetBkColor(hdc, fill);
    SetBkMode(hdc, OPAQUE);
    return BackgroundBrush(fill);
}

HBRUSH EditWinUIFillBrush(HWND hwndEdit, HDC hdc) {
    ControlBase* c = ControlFromHwnd(hwndEdit);
    if (!c || c->kind != kindEdit) {
        return nullptr;
    }
    return ((Edit*)c)->WinUIFillBrush(hdc);
}

static void PaintEditRoundedFrame(Edit* e, HDC hdc, int w, int h, HBRUSH bgBr) {
    if (!e || !hdc || w <= 0 || h <= 0) {
        return;
    }
    HWND hwnd = e->hwnd;
    bool enabled = IsWindowEnabled(hwnd) != FALSE;
    Color fill = kColorUnset;
    if (EditHasWinUIFill(e)) {
        bool focused = GetFocus() == hwnd;
        fill = EditWinUIFill(e->bgColor, focused, !focused && e->winuiHover);
    } else if (!enabled && e->winuiFill && !IsSpecialColor(e->bgColor)) {
        bool light = IsLightColor(e->bgColor);
        fill = light ? BlendOver(MkGray(0xf9), e->bgColor, 0x4d) : BlendOver(kColWhite, e->bgColor, 0x0b);
    } else {
        LOGBRUSH lb{};
        if (bgBr && GetObjectW(bgBr, sizeof(lb), &lb) == sizeof(lb) && lb.lbStyle == BS_SOLID) {
            fill = lb.lbColor;
        }
        if (fill == kColorUnset) {
            fill = (Color)GetSysColor(COLOR_WINDOW);
        }
    }
    // card fill is known immediately; parent bgColor avoids sampling an
    // unpainted WHITE_BRUSH before the parent finishes its first erase/paint
    Color outer = HwndCardColorUnderChild(hwnd);
    if (outer == kColorUnset) {
        WindowBase* pw = hwnd ? WindowBaseFromHwnd(GetParent(hwnd)) : nullptr;
        if (pw && !IsSpecialColor(pw->bgColor)) {
            outer = pw->bgColor;
        }
    }
    if (outer == kColorUnset) {
        outer = HwndColorAroundChild(hwnd);
    }
    if (outer == kColorUnset) {
        outer = fill;
    }
    // render into a DoubleBuffer and exclude inner client and NC scrollbar so
    // the rounded border and focus line flush atomically without flickering
    int f = EditFrameDx(e);
    int radius = EditFrameRadius(hwnd);
    Rect box{0, 0, w, h};
    DoubleBuffer buffer(hwnd, box);
    {
        GfxHdc gfx(buffer.GetDC());
        if (outer != kColorUnset) {
            gfx.FillRect(box, outer);
        }
        // bottom edge darker at rest, 2 DIP accent while focused, flat when disabled
        bool focused = enabled && GetFocus() == hwnd && gColsEdit[kColEditFocusLine] != kColorUnset;
        Color bottom =
            !enabled ? kColorUnset : (focused ? gColsEdit[kColEditFocusLine] : gColsEdit[kColEditFrameBottom]);
        int dy = !enabled ? 0 : (focused ? std::max(2, DpiScaleByDpi(DpiGetForHwnd(hwnd), 2)) : 1);
        GfxPaintWinUIBox(&gfx, box, radius, fill, gColsEdit[kColEditBottomBorder], bottom, dy);
    }
    int saved = SaveDC(hdc);
    if (w > 2 * f && h > (2 * f) + e->ncCenterTop) {
        ExcludeClipRect(hdc, f, f + e->ncCenterTop, w - f, h - f);
    }
    buffer.Flush(hdc);
    RestoreDC(hdc, saved);
}

void Edit::WndProc(ControlBase::WndProcEvent* ev) {
    HWND hwnd = ev->hwnd;
    UINT msg = ev->msg;
    WPARAM wp = ev->wparam;
    LPARAM lp = ev->lparam;
    switch (msg) {
        case WM_SIZE: {
            LRESULT res = WndProcDefault(hwnd, msg, wp, lp);
            ApplyTextPadding();
            ScrollToFitAfterResize();
            ev->result = res;
            ev->didHandle = true;
            return;
        }

        case WM_CHAR: {
            if (EditHandleCtrlBack(hwnd, wp)) {
                ev->result = 0;
                ev->didHandle = true;
                return;
            }
            if (onChar.IsValid()) {
                CharEvent ce;
                ce.c = (int)wp;
                onChar.Call(&ce);
                if (ce.didHandle) {
                    ev->result = 1;
                    ev->didHandle = true;
                    return;
                }
            }
            break;
        }

        case WM_SETCURSOR: {
            if (cursorId && (HWND)wp == hwnd) {
                SetCursor(GetCachedCursor(cursorId));
                ev->result = TRUE;
                ev->didHandle = true;
                return;
            }
            break;
        }

        case WM_LBUTTONDOWN: {
            if (selectAllOnFocus) {
                delaySelectAll = !HwndIsFocused(hwnd);
                if (delaySelectAll) {
                    HWND hwndFg = GetForegroundWindow();
                    DWORD fgTid = hwndFg ? GetWindowThreadProcessId(hwndFg, nullptr) : 0;
                    DWORD ourTid = GetCurrentThreadId();
                    bool attached = false;
                    if (fgTid && fgTid != ourTid) {
                        attached = AttachThreadInput(ourTid, fgTid, TRUE) != 0;
                    }
                    ::SetFocus(hwnd);
                    if (attached) {
                        AttachThreadInput(ourTid, fgTid, FALSE);
                    }
                }
            }
            break;
        }

        case WM_LBUTTONUP: {
            if (selectAllOnFocus && delaySelectAll) {
                int selStart = 0;
                int selEnd = 0;
                EditGetSelection(hwnd, selStart, selEnd);
                if (selStart == selEnd) {
                    PostDelayedEditSelectAll(hwnd);
                }
                delaySelectAll = false;
            }
            break;
        }

        case WM_MOUSEMOVE: {
            if (EditHasWinUIFill(this) && !winuiHover) {
                winuiHover = true;
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                if (GetFocus() != hwnd) {
                    RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
                }
            }
            break;
        }

        case WM_MOUSELEAVE: {
            if (winuiHover) {
                winuiHover = false;
                if (EditHasWinUIFill(this) && GetFocus() != hwnd) {
                    RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
                }
            }
            break;
        }

        case WM_SETFOCUS: {
            if (selectAllOnFocus && !delaySelectAll) {
                PostDelayedEditSelectAll(hwnd);
            }
            if (createdWithFrame && gColsEdit[kColEditFocusLine] != kColorUnset) {
                // the bottom side shows the focus (WM_NCPAINT)
                RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
            }
            break;
        }

        case WM_KILLFOCUS: {
            if (createdWithFrame && gColsEdit[kColEditFocusLine] != kColorUnset) {
                RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
            }
            break;
        }

        case WM_THEMECHANGED: {
            if (createdWithFrame) {
                SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }
            break;
        }

        case WM_PASTE: {
            if (PasteWithCRLF(hwnd)) {
                ev->result = 0;
                ev->didHandle = true;
                return;
            }
            break;
        }

        case WM_NCCALCSIZE: {
            if (!createdWithBottomBorder && !createdWithFrame && !centerTextVert) {
                break;
            }
            LRESULT res = WndProcDefault(hwnd, msg, wp, lp);
            RECT* rc = (wp == TRUE) ? &((NCCALCSIZE_PARAMS*)lp)->rgrc[0] : (RECT*)lp;
            if (createdWithFrame) {
                int f = EditFrameDx(this);
                if (rc->right - rc->left > 2 * f) {
                    rc->left += f;
                    rc->right -= f;
                }
                if (rc->bottom - rc->top > 2 * f) {
                    rc->top += f;
                    rc->bottom -= f;
                }
            } else if (createdWithBottomBorder && rc->bottom - rc->top > kEditBottomBorderDy) {
                // reserve a 1px strip under the client so typing never paints over the line
                rc->bottom -= kEditBottomBorderDy;
            }
            // a single-line edit puts its text at the top of the client area, so
            // the only way to move it down is to start the client area lower
            ncCenterTop = 0;
            if (centerTextVert) {
                int surplus = (int)(rc->bottom - rc->top) - LineDy();
                if (surplus > 1) {
                    ncCenterTop = surplus / 2;
                    rc->top += ncCenterTop;
                }
            }
            ev->result = res;
            ev->didHandle = true;
            return;
        }

        case WM_NCPAINT: {
            if (!createdWithBottomBorder && !createdWithFrame && ncCenterTop <= 0) {
                break;
            }
            // skip default NC paint for border-only Win11 rounded edits so the
            // sharp system border never flashes over the rounded frame; keep it
            // for scrollable multiline edits so Windows paints the NC scrollbar
            bool hasScrollBar = (GetWindowLongPtrW(hwnd, GWL_STYLE) & (WS_HSCROLL | WS_VSCROLL)) != 0;
            if (!EditRoundedFrame(this) || hasScrollBar) {
                WndProcDefault(hwnd, msg, wp, lp);
            }
            HDC hdc = GetWindowDC(hwnd);
            if (hdc) {
                RECT wr{};
                GetWindowRect(hwnd, &wr);
                int w = wr.right - wr.left;
                int h = wr.bottom - wr.top;
                // the strip WM_NCCALCSIZE took off the top is outside the client
                // area, so the edit never paints it: fill it like the client
                // SetColors() is optional, so BackgroundBrush() can be null - and
                // then the strip kept whatever pixels happened to be on screen
                // under the control. Nobody else ever paints them: they are
                // outside the client area the edit paints and inside the child
                // rect WS_CLIPCHILDREN keeps the parent out of. Restoring the
                // maximized Save Image window moves the path box onto where the
                // image was, so the image's checkered background stayed in the
                // strip, a few pixels inside the box's top edge.
                HBRUSH bgBr = BackgroundBrush();
                if (!bgBr && (ncCenterTop > 0 || EditRoundedFrame(this))) {
                    bgBr = CtlColorBrush(hdc);
                }
                if (EditRoundedFrame(this)) {
                    PaintEditRoundedFrame(this, hdc, w, h, bgBr);
                    ReleaseDC(hwnd, hdc);
                    ev->result = 0;
                    ev->didHandle = true;
                    return;
                }
                if (ncCenterTop > 0 && bgBr) {
                    int inset = createdWithFrame ? 1 : 0;
                    RECT tr{inset, inset, w - inset, inset + ncCenterTop};
                    FillRect(hdc, &tr, bgBr);
                }
                Color col = gColsEdit[kColEditBottomBorder];
                if (createdWithFrame) {
                    RECT fr{0, 0, w, h};
                    HBRUSH br = CreateSolidBrush(col);
                    FrameRect(hdc, &fr, br);
                    DeleteObject(br);
                    Color bottom = gColsEdit[kColEditFrameBottom];
                    if (GetFocus() == hwnd && gColsEdit[kColEditFocusLine] != kColorUnset) {
                        bottom = gColsEdit[kColEditFocusLine];
                    }
                    if (bottom != kColorUnset) {
                        RECT br2{0, h - 1, w, h};
                        HBRUSH bb = CreateSolidBrush(bottom);
                        FillRect(hdc, &br2, bb);
                        DeleteObject(bb);
                    }
                } else if (createdWithBottomBorder) {
                    HPEN pen = CreatePen(PS_SOLID, 1, col);
                    HGDIOBJ old = SelectObject(hdc, pen);
                    MoveToEx(hdc, 0, h - 1, nullptr);
                    LineTo(hdc, w, h - 1);
                    SelectObject(hdc, old);
                    DeleteObject(pen);
                }
                ReleaseDC(hwnd, hdc);
            }
            ev->result = 0;
            ev->didHandle = true;
            return;
        }
    }
}

// height of one line of text in the control's font
int Edit::LineDy() {
    return PlatformFontMeasureText(font, StrL("Minimal")).dy;
}

bool Edit::HasBorder() {
    // CreateArgs.withBorder, not window styles: we draw a 1px frame instead
    // of WS_EX_CLIENTEDGE (a themed client-edge is a blue bottom accent on Win11)
    return createdWithBorder;
}

void Edit::ApplyRoundedFrame() {
    if (!hwnd || !createdWithFrame) {
        return;
    }
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    bool hasScrollBar = (style & (WS_HSCROLL | WS_VSCROLL)) != 0;
    if (gGuiRoundedPopups) {
        // darkmodelib re-applies DarkMode_Explorer/CFD to edits without scrollbars;
        // keep scrollbar theme intact on scrollable multiline edits
        if (!hasScrollBar) {
            SetWindowTheme(hwnd, L"", L"");
        }
        win11FrameApplied = true;
    } else {
        // classic themes: leave the edit as Edit::Create made it, unless a
        // Windows 11 theme changed it; then go back to that state (this runs
        // before darkmodelib themes the window again)
        if (!win11FrameApplied) {
            return;
        }
        win11FrameApplied = false;
        SetWindowTheme(hwnd, L"", L"");
    }
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
}

static BOOL CALLBACK StripRoundedEditThemeProc(HWND hwnd, LPARAM) {
    ControlBase* c = ControlFromHwnd(hwnd);
    if (c && c->kind == kindEdit && ((Edit*)c)->createdWithFrame) {
        ((Edit*)c)->ApplyRoundedFrame();
    }
    return TRUE;
}

// darkmodelib re-themes edits without scrollbars; strip the visual style back
// off Win11 rounded edits (skipping scrollable multiline edits) and restore
// classic frame/theme when switching back from Win11
void EditsRaiseRoundedFrames(HWND parent) {
    if (!parent) {
        return;
    }
    EnumChildWindows(parent, StripRoundedEditThemeProc, 0);
}

Size Edit::GetIdealSize() {
    Size s1 = PlatformFontMeasureText(font, StrL("Minimal"));
    // logf("Edit::GetIdealSize: s1.dx=%d, s2.dy=%d\n", (int)s1.cx, (int)s1.cy);
    TempStr txt = HwndGetTextTemp(hwnd);
    Size s2 = PlatformFontMeasureText(font, txt);
    // logf("Edit::GetIdealSize: s2.dx=%d, s2.dy=%d\n", (int)s2.cx, (int)s2.cy);

    int dx = std::max(s1.dx, s2.dx);
    // preferred width in characters (or pixels via idealDx)
    if (idealDx > 0 && dx < idealDx) {
        dx = idealDx;
    }
    // max width in characters (or pixels via maxDx)
    if (maxDx > 0 && dx > maxDx) {
        dx = maxDx;
    }
    // for multi-line text, this measures multiple line.
    // TODO: maybe figure out better protocol
    int dy = std::min(s1.dy, s2.dy);
    if (dy == 0) {
        dy = std::max(s1.dy, s2.dy);
    }
    dy = dy * idealSizeLines;
    if (idealDy > 0 && dy < idealDy) {
        dy = idealDy;
    }
    // logf("Edit::GetIdealSize: dx=%d, dy=%d\n", (int)dx, (int)dy);

    LRESULT margins = SendMessageW(hwnd, EM_GETMARGINS, 0, 0);
    int lm = (int)LOWORD(margins);
    int rm = (int)HIWORD(margins);
    dx += lm + rm;

    if (HasBorder()) {
        // room for the 1px frame plus a bit of padding, so a dialog edit is
        // not just text-height + 1px (withFrame-only callers set their own size)
        dx += DpiScale(4);
        dy += DpiScale(8);
    } else if (createdWithFrame) {
        int f = EditFrameDx(this);
        dx += 2 * f;
        dy += 2 * f;
    } else if (createdWithBottomBorder) {
        dy += kEditBottomBorderDy;
    }
    // the text is inset on all 4 sides, so the client area has to grow to still
    // show idealSizeLines lines
    dx += textPadding * 2;
    dy += textPadding * 2;
    // logf("Edit::GetIdealSize(): dx=%d, dy=%d\n", int(res.cx), int(res.cy));
    return {dx, dy};
}

// horizontal offset of the text from the control's left (window) edge: the
// border (WS_EX_CLIENTEDGE) plus the internal left margin. Useful to align a
// borderless Static label's text with this edit's text.
// horizontal offset of the text from the control's left edge (border +
// internal margin); used to align a borderless label with the edit's text
int Edit::GetLeftTextMargin() {
    int border = 0;
    if (HasBorder()) {
        Point clientOrigin = HwndClientToScreen(hwnd, Point());
        Rect wr = HwndWindowRect(hwnd);
        border = clientOrigin.x - wr.x;
    }
    DWORD margins = (DWORD)SendMessageW(hwnd, EM_GETMARGINS, 0, 0);
    int leftMargin = (int)LOWORD(margins);
    return border + leftMargin;
}

// https://docs.microsoft.com/en-us/windows/win32/controls/en-change
// EN_CHANGE → onTextChanged; EN_KILLFOCUS → onKillFocus (separate, so a
// filter field that only sets onTextChanged is not re-entered when focus
// moves to an in-place editor — that UAF'd Advanced Settings enum drop-downs).
void Edit::OnCommand(ControlBase::CommandEvent* ev) {
    auto code = HIWORD(ev->wparam);
    if (code == EN_CHANGE && onTextChanged.IsValid()) {
        onTextChanged.Call();
        ev->didHandle = true;
        return;
    }
    if (code == EN_KILLFOCUS && onKillFocus.IsValid()) {
        onKillFocus.Call();
        ev->didHandle = true;
        return;
    }
    if (code == EN_SETFOCUS && onFocus.IsValid()) {
        onFocus.Call();
        ev->didHandle = true;
    }
}

void Edit::OnMessageReflect(ControlBase::MessageReflectEvent* ev) {
    // a read-only edit is coloured with WM_CTLCOLORSTATIC, not WM_CTLCOLOREDIT,
    // so handling only the latter left read-only edits with the default white
    // background whatever SetColors() said - like the advanced settings dialog's
    // description field on a dark theme (issue #5895)
    if (ev->msg == WM_CTLCOLOREDIT || ev->msg == WM_CTLCOLORSTATIC) {
        HBRUSH br = WinUIFillBrush((HDC)ev->wparam);
        if (br) {
            ev->result = (LRESULT)br;
            return;
        }
    }
    if (ev->msg == WM_CTLCOLOREDIT || ev->msg == WM_CTLCOLORSTATIC) {
        HDC hdc = (HDC)ev->wparam;
        if (!IsSpecialColor(textColor)) {
            SetTextColor(hdc, textColor);
        }
        if (!IsSpecialColor(bgColor)) {
            SetBkColor(hdc, bgColor);
            // OPAQUE so character cells are filled before ClearType glyphs.
            // TRANSPARENT left trails / harsh-soft flicker when inserting text
            // (e.g. at the start of the translate dialog source box, issue #5935).
            SetBkMode(hdc, OPAQUE);
        }
        ev->result = (LRESULT)BackgroundBrush();
    }
}
