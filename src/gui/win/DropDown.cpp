/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"

#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/win/WinGui.h"

//- DropDown

// https://docs.microsoft.com/en-us/windows/win32/controls/combo-boxes

static Kind kindDropDown = "dropdown";

DropDown::DropDown() {
    kind = kindDropDown;
}

static void SetDropDownItems(HWND hwnd, StrVec& items) {
    CbResetContent(hwnd);
    int n = len(items);
    for (int i = 0; i < n; i++) {
        CbAddString(hwnd, items[i]);
    }
}

// Same result as SetDropDownItems() but without CB_RESETCONTENT, which on an
// editable combo also empties the edit control. Deleting an item the list has
// selected empties it too, so let go of the selection first - that way exactly
// one step here can disturb the edit, and the caller undoes it.
static void ReplaceDropDownItems(HWND hwnd, StrVec& items) {
    CbSetCurrentSelection(hwnd, -1);
    for (int i = CbGetItemsCount(hwnd) - 1; i >= 0; i--) {
        CbDeleteString(hwnd, i);
    }
    int n = len(items);
    for (int i = 0; i < n; i++) {
        CbInsertString(hwnd, i, items[i]);
    }
}

// Windows 11: a combo framed like a WinUI ComboBox, over the frame the system
constexpr int kDropDownTextDx = 12;

static int DropDownRadius(HWND hwnd) {
    return DpiScaleByDpi(DpiGetForHwnd(hwnd), 4);
}

// centered down chevron for combo arrow buttons
static void PaintDropDownChevron(Gfx* gfx, HWND hwnd, const RECT& button, Color col) {
    int dpi = DpiGetForHwnd(hwnd);
    int half = std::max(DpiScaleByDpi(dpi, 3), 3);
    int cx = (button.left + button.right) / 2;
    int cy = (button.top + button.bottom) / 2;
    int top = cy - (half / 2);
    float w = std::max(1.f, 1.25f * (float)dpi / 96.f);
    gfx->DrawLineAA({cx - half, top}, {cx, top + half}, col, w);
    gfx->DrawLineAA({cx, top + half}, {cx + half, top}, col, w);
}

static Color DropDownEditableFill(DropDown* dd, HWND hwnd) {
    Color base = HwndCardColorUnderChild(hwnd);
    if (base == kColorUnset) {
        WindowBase* pw = hwnd ? WindowBaseFromHwnd(GetParent(hwnd)) : nullptr;
        if (pw && !IsSpecialColor(pw->bgColor)) {
            base = pw->bgColor;
        }
    }
    if (base == kColorUnset) {
        base = HwndColorAroundChild(hwnd);
    }
    if (base == kColorUnset) {
        base = IsSpecialColor(dd->bgColor) ? gColsWin[kColWinBg] : dd->bgColor;
    }
    if (base == kColorUnset) {
        base = GetSysColor(COLOR_WINDOW);
    }
    bool light = IsLightColor(base);
    if (!IsWindowEnabled(hwnd)) {
        return light ? BlendOver(MkGray(0xf9), base, 0x4d) : BlendOver(kColWhite, base, 0x0b);
    }
    HWND edit = CbEditHwnd(hwnd);
    bool focused = edit && GetFocus() == edit;
    if (focused) {
        return light ? kColWhite : BlendOver(MkRgb(0x1e, 0x1e, 0x1e), base, 0xb3);
    }
    if (dd && dd->winuiHover) {
        return light ? BlendOver(MkGray(0xf9), base, 0x80) : BlendOver(kColWhite, base, 0x15);
    }
    return BlendOver(kColWhite, base, light ? 0xb3 : 0x0f);
}

// editable combo: paint everything except the child edit (frame, corners, chevron)
// rendered into a DoubleBuffer so the outer fill, rounded frame, focus line, and
// chevron reach the screen in one atomic BitBlt without flickering
static void PaintDropDownFrameToDc(DropDown* dd, HWND hwnd, HDC hdc) {
    if (!dd || !hdc) {
        return;
    }
    Rect r = HwndClientRect(hwnd);
    if (r.IsEmpty()) {
        return;
    }
    int radius = DropDownRadius(hwnd);
    bool enabled = IsWindowEnabled(hwnd) != FALSE;
    HWND edit = CbEditHwnd(hwnd);
    Color fill =
        edit ? DropDownEditableFill(dd, hwnd) : (IsSpecialColor(dd->bgColor) ? GetSysColor(COLOR_WINDOW) : dd->bgColor);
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
    bool rtl = HwndIsRtl(hwnd);
    COMBOBOXINFO cbi{};
    cbi.cbSize = sizeof(cbi);
    bool hasInfo = GetComboBoxInfo(hwnd, &cbi) != FALSE;
    auto toPhys = [&](RECT rc) -> RECT {
        if (!rtl) {
            return rc;
        }
        return {r.dx - rc.right, rc.top, r.dx - rc.left, rc.bottom};
    };
    DoubleBuffer buffer(hwnd, r);
    {
        GfxHdc gfx(buffer.GetDC());
        gfx.FillRect(r, outer);
        bool focused = enabled && edit && GetFocus() == edit && gColsEdit[kColEditFocusLine] != kColorUnset;
        int dpi = DpiGetForHwnd(hwnd);
        if (focused) {
            Color border = IsLightColor(fill) ? BlendOver(kColBlack, fill, 0x0f) : BlendOver(kColWhite, fill, 0x12);
            int dy = std::max(2, DpiScaleByDpi(dpi, 2));
            GfxPaintWinUIBox(&gfx, r, radius, fill, border, gColsEdit[kColEditFocusLine], dy);
        } else {
            // match non-editable WinUI ComboBox elevation border at rest/hover/disabled
            GfxPaintWinUIElevationBox(&gfx, r, radius, fill, IsLightColor(outer), false, !enabled, dpi);
        }
        if (hasInfo && cbi.rcButton.right > cbi.rcButton.left) {
            Color col = IsSpecialColor(dd->textColor) ? gColsWin[kColWinText] : dd->textColor;
            if (!enabled && gColsBtn[kColBtnTextDisabled] != kColorUnset) {
                col = gColsBtn[kColBtnTextDisabled];
            }
            Color glyph = enabled ? BlendOver(col, fill, IsLightColor(fill) ? 0x9e : 0xc5) : col;
            PaintDropDownChevron(&gfx, hwnd, toPhys(cbi.rcButton), glyph);
        }
    }
    int saved = SaveDC(hdc);
    // clear LAYOUT_RTL so GDI clip and the LTR DoubleBuffer share physical coords
    if (rtl) {
        SetLayout(hdc, 0);
    }
    if (hasInfo && cbi.hwndItem && cbi.hwndItem != hwnd) {
        RECT ri = ToRECT(HwndWindowRect(cbi.hwndItem));
        MapWindowPoints(nullptr, hwnd, (POINT*)&ri, 2);
        if (ri.left > ri.right) {
            std::swap(ri.left, ri.right);
        }
        if (rtl) {
            ri = toPhys(ri);
        }
        ExcludeClipRect(hdc, ri.left, ri.top, ri.right, ri.bottom);
    } else if (hasInfo) {
        // owner-drawn list (color swatches): keep its painted item intact
        RECT ri = toPhys(cbi.rcItem);
        ExcludeClipRect(hdc, ri.left, ri.top, ri.right, ri.bottom);
    }
    buffer.Flush(hdc);
    RestoreDC(hdc, saved);
}

static void PaintDropDownFrame(DropDown* dd, HWND hwnd) {
    HDC hdc = GetDC(hwnd);
    if (!hdc) {
        return;
    }
    PaintDropDownFrameToDc(dd, hwnd, hdc);
    ReleaseDC(hwnd, hdc);
}

// editable, non-owner-drawn combo: painted directly in windows 11 so the
// native/darkmodelib classic frame never flashes before PaintDropDownFrame
static bool PaintsOwnEditableDropDown(DropDown* dd, HWND hwnd) {
    return dd && !dd->colorSwatches && CbEditHwnd(hwnd) != nullptr;
}

// non-editable, non-owner-drawn drop-down list: painted directly in windows 11
static bool PaintsOwnDropDownList(HWND hwnd) {
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & 3) != CBS_DROPDOWNLIST) {
        return false;
    }
    return (style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) == 0;
}

static void PaintDropDownListToDc(DropDown* dd, HWND hwnd, HDC hdc) {
    if (!dd || !hdc) {
        return;
    }
    Rect r = HwndClientRect(hwnd);
    if (r.IsEmpty()) {
        return;
    }
    int dpi = DpiGetForHwnd(hwnd);
    int radius = DropDownRadius(hwnd);
    bool enabled = IsWindowEnabled(hwnd);
    bool dropped = SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0;
    bool hovered = enabled && !dropped && dd && dd->winuiHover;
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
        outer = gColsWin[kColWinBg];
    }
    bool lightBg = IsLightColor(outer);
    Color fill;
    if (!enabled) {
        fill = lightBg ? BlendOver(MkGray(0xf9), outer, 0x4d) : BlendOver(kColWhite, outer, 0x0b);
    } else if (dropped) {
        fill = lightBg ? BlendOver(MkGray(0xf9), outer, 0x4d) : BlendOver(kColWhite, outer, 0x08);
    } else if (hovered) {
        fill = lightBg ? BlendOver(MkGray(0xf9), outer, 0x80) : BlendOver(kColWhite, outer, 0x15);
    } else {
        fill = lightBg ? BlendOver(kColWhite, outer, 0xb3) : BlendOver(kColWhite, outer, 0x0f);
    }
    Color baseText = IsSpecialColor(dd->textColor) ? gColsWin[kColWinText] : dd->textColor;
    Color text = baseText;
    if (!enabled) {
        text = gColsBtn[kColBtnTextDisabled] != kColorUnset ? gColsBtn[kColBtnTextDisabled] : MkGray(0x90);
    } else if (dropped) {
        text = BlendOver(baseText, fill, lightBg ? 0x9e : 0xc5);
    }
    Color chevronCol = enabled ? BlendOver(baseText, fill, lightBg ? 0x9e : 0xc5) : text;
    {
        DoubleBuffer buffer(hwnd, r);
        HDC dc = buffer.GetDC();
        GfxHdc gfx(dc);
        gfx.FillRect(r, outer);
        GfxPaintWinUIElevationBox(&gfx, r, radius, fill, lightBg, false, dropped || !enabled, dpi);

        bool showFocus = GetFocus() == hwnd && !(SendMessageW(hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
        if (showFocus) {
            GfxPaintWinUIFocusRing(&gfx, r, radius, lightBg, dpi);
        }

        COMBOBOXINFO cbi{};
        cbi.cbSize = sizeof(cbi);
        bool hasInfo = GetComboBoxInfo(hwnd, &cbi) != FALSE;
        // DoubleBuffer uses physical LTR coords, so mirror explicitly for RTL
        bool rtl = HwndIsRtl(hwnd);
        int padStart = DpiScaleByDpi(dpi, kDropDownTextDx);
        int textX = r.x + padStart;
        Rect rt = {textX, r.y, r.dx - DpiScaleByDpi(dpi, 41), r.dy};
        if (hasInfo && cbi.rcItem.right > textX) {
            rt.dx = cbi.rcItem.right - textX;
        }
        RECT btnRc = cbi.rcButton;
        if (rtl) {
            int btnRight = hasInfo ? (r.dx - cbi.rcButton.left) : DpiScaleByDpi(dpi, 29);
            rt = {btnRight, r.y, std::max(0, r.dx - padStart - btnRight), r.dy};
            btnRc = {r.dx - cbi.rcButton.right, cbi.rcButton.top, r.dx - cbi.rcButton.left, cbi.rcButton.bottom};
        }
        TempWStr s = HwndGetTextWTemp(hwnd);
        HFONT font = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
        HGDIOBJ prevFont = font ? SelectObject(dc, font) : nullptr;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, (COLORREF)text);
        RECT trc = ToRECT(rt);
        uint fmt = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
        if (rtl) {
            fmt |= DT_RIGHT | DT_RTLREADING;
        }
        if (s.s && s.len > 0) {
            DrawTextW(dc, s.s, s.len, &trc, fmt);
        }
        if (prevFont) {
            SelectObject(dc, prevFont);
        }

        if (hasInfo && btnRc.right > btnRc.left) {
            PaintDropDownChevron(&gfx, hwnd, btnRc, chevronCol);
        }
        buffer.Flush(hdc);
    }
}

static void PaintDropDownList(DropDown* dd, HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    if (hdc) {
        PaintDropDownListToDc(dd, hwnd, hdc);
    }
    EndPaint(hwnd, &ps);
}

// align an editable combo's text with drop-down lists (kDropDownTextDx)
static void SetDropDownEditMargin(HWND hwnd) {
    const WCHAR* kPropMargin = L"SumatraDropDownMargin";
    HWND edit = CbEditHwnd(hwnd);
    if (!edit) {
        return;
    }
    if (!gGuiRoundedPopups) {
        if (GetPropW(edit, kPropMargin)) {
            RemovePropW(edit, kPropMargin);
            SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(0, 0));
        }
        return;
    }
    SetPropW(edit, kPropMargin, (HANDLE)1);
    RECT er = ToRECT(HwndWindowRect(edit));
    MapWindowPoints(nullptr, hwnd, (POINT*)&er, 2);
    int editX = std::min(er.left, er.right);
    int margin = std::max(0, DpiScaleByDpi(DpiGetForHwnd(hwnd), kDropDownTextDx) - editX);
    bool rtl = HwndIsRtl(hwnd);
    WPARAM which = rtl ? EC_RIGHTMARGIN : EC_LEFTMARGIN;
    LPARAM lpMargin = rtl ? MAKELONG(0, margin) : MAKELONG(margin, 0);
    SendMessageW(edit, EM_SETMARGINS, which, lpMargin);
}

// On WM_SIZE a combo box re-sets its edit's text (to the same string) and
// leaves all of it selected. Any relayout around us - the find bar's "n / m"
// slot widening as the count comes in - would then wipe out what the user is
// typing, so put the caret back where it was (issue #6068).
static bool OpenWin11ComboPopup(DropDown* dd);
static void CloseWin11ComboPopup(bool restoreFocus);
static bool IsWin11ComboPopupOpenFor(DropDown* dd);

static bool PointInComboDropButton(HWND hwnd, LPARAM lp) {
    COMBOBOXINFO cbi{};
    cbi.cbSize = sizeof(cbi);
    if (!GetComboBoxInfo(hwnd, &cbi)) {
        return false;
    }
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    return PtInRect(&cbi.rcButton, pt) != FALSE;
}

static LRESULT CALLBACK DropDownProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR dwRefData) {
    if (msg == WM_NCDESTROY) {
        auto* dd = (DropDown*)dwRefData;
        if (dd && IsWin11ComboPopupOpenFor(dd)) {
            CloseWin11ComboPopup(false);
        }
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (msg == WM_SETCURSOR) {
        auto* dd = (DropDown*)dwRefData;
        if (dd && dd->cursorId) {
            SetCursor(GetCachedCursor(dd->cursorId));
            return TRUE;
        }
    }
    if (gGuiRoundedPopups) {
        auto* dd = (DropDown*)dwRefData;
        if (dd && !dd->colorSwatches) {
            // the list is our own popup, not the native one: answer for it, so
            // code that opens the list or asks if it is open keeps working
            if (msg == CB_GETDROPPEDSTATE) {
                return IsWin11ComboPopupOpenFor(dd) ? TRUE : FALSE;
            }
            if (msg == CB_SHOWDROPDOWN) {
                if (!wp) {
                    if (IsWin11ComboPopupOpenFor(dd)) {
                        CloseWin11ComboPopup(true);
                    }
                } else if (!IsWin11ComboPopupOpenFor(dd) && IsWindowEnabled(hwnd)) {
                    OpenWin11ComboPopup(dd);
                }
                return TRUE;
            }
            bool isList = PaintsOwnDropDownList(hwnd);
            if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && (isList || PointInComboDropButton(hwnd, lp))) {
                if (IsWindowEnabled(hwnd)) {
                    SetFocus(hwnd);
                    if (IsWin11ComboPopupOpenFor(dd)) {
                        CloseWin11ComboPopup(true);
                    } else {
                        OpenWin11ComboPopup(dd);
                    }
                }
                return 0;
            }
            if ((msg == WM_KEYDOWN && wp == VK_F4) || (msg == WM_SYSKEYDOWN && (wp == VK_DOWN || wp == VK_UP)) ||
                (isList && msg == WM_KEYDOWN && wp == VK_SPACE)) {
                if (IsWindowEnabled(hwnd)) {
                    if (IsWin11ComboPopupOpenFor(dd)) {
                        CloseWin11ComboPopup(true);
                    } else {
                        OpenWin11ComboPopup(dd);
                    }
                }
                return 0;
            }
        }
    }
    if (msg == WM_ERASEBKGND && gGuiRoundedPopups &&
        (PaintsOwnDropDownList(hwnd) || PaintsOwnEditableDropDown((DropDown*)dwRefData, hwnd))) {
        return 1;
    }
    if (msg == WM_PRINTCLIENT && gGuiRoundedPopups) {
        auto* dd = (DropDown*)dwRefData;
        if (PaintsOwnDropDownList(hwnd)) {
            PaintDropDownListToDc(dd, hwnd, (HDC)wp);
            return 0;
        }
        if (PaintsOwnEditableDropDown(dd, hwnd)) {
            PaintDropDownFrameToDc(dd, hwnd, (HDC)wp);
            return 0;
        }
    }
    if (msg == WM_PAINT && wp == 0 && gGuiRoundedPopups) {
        auto* dd = (DropDown*)dwRefData;
        if (PaintsOwnDropDownList(hwnd)) {
            PaintDropDownList(dd, hwnd);
            return 0;
        }
        if (PaintsOwnEditableDropDown(dd, hwnd)) {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            PaintDropDownFrameToDc(dd, hwnd, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    if (gGuiRoundedPopups) {
        auto* dd = (DropDown*)dwRefData;
        if (msg == WM_MOUSEMOVE && dd && !dd->winuiHover) {
            dd->winuiHover = true;
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (msg == WM_MOUSELEAVE && dd && dd->winuiHover) {
            dd->winuiHover = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    if (PaintsOwnDropDownList(hwnd) && gGuiRoundedPopups &&
        (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_ENABLE || msg == WM_UPDATEUISTATE)) {
        // the system only repaints the parts it draws itself
        LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return res;
    }
    if ((msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORSTATIC) && gGuiRoundedPopups) {
        auto* dd = (DropDown*)dwRefData;
        if (dd) {
            HDC hdc = (HDC)wp;
            Color fill = DropDownEditableFill(dd, hwnd);
            Color text = IsSpecialColor(dd->textColor) ? gColsWin[kColWinText] : dd->textColor;
            if (!IsWindowEnabled(hwnd) && gColsBtn[kColBtnTextDisabled] != kColorUnset) {
                text = gColsBtn[kColBtnTextDisabled];
            }
            if (!IsSpecialColor(text)) {
                SetTextColor(hdc, (COLORREF)text);
            }
            SetBkColor(hdc, (COLORREF)fill);
            SetBkMode(hdc, OPAQUE);
            return (LRESULT)dd->BackgroundBrush(fill);
        }
    }
    if (msg == WM_PAINT && gGuiRoundedPopups) {
        LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
        PaintDropDownFrame((DropDown*)dwRefData, hwnd);
        return res;
    }
    if (msg == WM_SETFONT && gGuiRoundedPopups) {
        // the edit resets its margins with the font
        LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
        SetDropDownEditMargin(hwnd);
        return res;
    }
    if (msg != WM_SIZE) {
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    int start = 0, end = 0;
    CbEditGetSelection(hwnd, start, end);
    LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
    CbEditSelectText(hwnd, start, end);
    SetDropDownEditMargin(hwnd);
    return res;
}

static LRESULT CALLBACK DropDownEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR dwRefData) {
    if (msg == WM_SETCURSOR) {
        auto* dd = (DropDown*)dwRefData;
        if (dd && dd->cursorId) {
            SetCursor(GetCachedCursor(dd->cursorId));
            return TRUE;
        }
    }
    if ((msg == WM_SETFOCUS || msg == WM_KILLFOCUS) && gGuiRoundedPopups) {
        // the bottom side and edit fill show the focus (PaintDropDownFrameToDc / WM_CTLCOLOREDIT)
        InvalidateRect(hwnd, nullptr, FALSE);
        InvalidateRect(GetParent(hwnd), nullptr, FALSE);
    }
    if (gGuiRoundedPopups) {
        auto* dd = (DropDown*)dwRefData;
        if (dd && !dd->colorSwatches &&
            ((msg == WM_KEYDOWN && wp == VK_F4) || (msg == WM_SYSKEYDOWN && (wp == VK_DOWN || wp == VK_UP)))) {
            if (IsWindowEnabled(GetParent(hwnd))) {
                if (IsWin11ComboPopupOpenFor(dd)) {
                    CloseWin11ComboPopup(true);
                } else {
                    OpenWin11ComboPopup(dd);
                }
            }
            return 0;
        }
    }
    if (msg == WM_CHAR && EditHandleCtrlBack(hwnd, wp)) {
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void DropDown::OnCommand(ControlBase::CommandEvent* ev) {
    if (suppressNotify) {
        return;
    }
    auto code = HIWORD(ev->wparam);
    if (code == CBN_EDITCHANGE && onTextChanged.IsValid()) {
        onTextChanged.Call();
        ev->didHandle = true;
        return;
    }
    if ((code == CBN_SELCHANGE) && onSelectionChanged.IsValid()) {
        onSelectionChanged.Call();
        // must leave didHandle false or else the drop-down list will not close
    }
    if (code == CBN_CLOSEUP && onCloseUp.IsValid()) {
        onCloseUp.Call();
    }
}

static int ColorSwatchItemDy(PlatformFont* font, HWND hwnd = nullptr) {
    int dpi = hwnd ? DpiGetForHwnd(hwnd) : DpiGet();
    return PlatformFontMeasureText(font, StrL("Mg")).dy + DpiScaleByDpi(dpi, 6);
}

static void PaintCheckerSwatch(Gfx* gfx, Rect r) {
    gfx->FillRect(r, MkRgb(240, 240, 240));
    int s = std::max(r.dx / 4, 2);
    Color dark = MkRgb(180, 180, 180);
    for (int y = 0; y < r.dy; y += s) {
        for (int x = 0; x < r.dx; x += s) {
            if (((x / s) + (y / s)) & 1) {
                int dx = std::min(s, r.dx - x);
                int dy = std::min(s, r.dy - y);
                gfx->FillRect({r.x + x, r.y + y, dx, dy}, dark);
            }
        }
    }
}

constexpr UINT_PTR kComboListSubclassId = 0x5c0b0115;
constexpr const WCHAR* kWin11ComboListClass = L"SUMATRA_WIN11_COMBOLIST";
static bool gWin11ComboListClassRegistered = false;

static Color ComboListFlyoutBg() {
    return IsLightColor(gColsWin[kColWinBg]) ? MkGray(0xf9) : MkGray(0x2c);
}

struct Win11ComboPopup {
    HWND hwnd = nullptr;
    DropDown* dd = nullptr;
    int dpi = 96;
    int itemDy = 28;
    int padY = 4;
    int visibleCount = 0;
    int totalCount = 0;
    int scrollTop = 0;
    int selectedIdx = -1;
    int hoverIdx = -1;
    bool hasScroll = false;
    bool draggingThumb = false;
    int dragStartY = 0;
    int dragStartTop = 0;
    bool closing = false;
};

static Win11ComboPopup* gComboPopup = nullptr;

static bool IsWin11ComboPopupOpenFor(DropDown* dd) {
    return gComboPopup && gComboPopup->hwnd && gComboPopup->dd == dd;
}

static Rect Win11ComboScrollThumbRect(Win11ComboPopup* p, const Rect& rc) {
    if (!p->hasScroll || p->totalCount <= p->visibleCount) {
        return {};
    }
    int trackW = DpiScaleByDpi(p->dpi, 10);
    int trackTop = p->padY;
    int trackH = std::max(1, rc.dy - (2 * p->padY));
    int minThumb = DpiScaleByDpi(p->dpi, 24);
    int thumbH = std::max(minThumb, MulDiv(trackH, p->visibleCount, p->totalCount));
    thumbH = std::min(thumbH, trackH);
    int maxScroll = std::max(1, p->totalCount - p->visibleCount);
    int thumbY = trackTop + MulDiv(trackH - thumbH, p->scrollTop, maxScroll);
    int thumbW = DpiScaleByDpi(p->dpi, 4);
    bool rtl = p->dd && p->dd->hwnd && HwndIsRtl(p->dd->hwnd);
    int thumbX = rtl ? ((trackW - thumbW) / 2) : (rc.dx - trackW + ((trackW - thumbW) / 2));
    return {thumbX, thumbY, thumbW, thumbH};
}

static void Win11ComboClampScroll(Win11ComboPopup* p) {
    int maxScroll = std::max(0, p->totalCount - p->visibleCount);
    p->scrollTop = std::clamp(p->scrollTop, 0, maxScroll);
}

static void Win11ComboEnsureVisible(Win11ComboPopup* p, int idx) {
    if (idx < 0 || idx >= p->totalCount || !p->hasScroll) {
        return;
    }
    if (idx < p->scrollTop) {
        p->scrollTop = idx;
    } else if (idx >= p->scrollTop + p->visibleCount) {
        p->scrollTop = idx - p->visibleCount + 1;
    }
    Win11ComboClampScroll(p);
}

static int Win11ComboItemAtPoint(Win11ComboPopup* p, int x, int y, const Rect& rc) {
    if (x < 0 || x >= rc.dx || y < p->padY || y >= rc.dy - p->padY) {
        return -1;
    }
    if (p->hasScroll) {
        int trackW = DpiScaleByDpi(p->dpi, 12);
        bool rtl = p->dd && p->dd->hwnd && HwndIsRtl(p->dd->hwnd);
        if (rtl ? (x < trackW) : (x >= rc.dx - trackW)) {
            return -1;
        }
    }
    int idx = p->scrollTop + ((y - p->padY) / p->itemDy);
    if (idx < 0 || idx >= p->totalCount) {
        return -1;
    }
    return idx;
}

static void PaintWin11ComboPopup(Win11ComboPopup* p, HDC hdc) {
    if (!p || !p->hwnd || !p->dd || !hdc) {
        return;
    }
    RECT crc{};
    if (!GetClientRect(p->hwnd, &crc) || crc.right <= crc.left || crc.bottom <= crc.top) {
        return;
    }
    Rect rc = ToRect(crc);
    // Opaque compatible DDB so DWM never sees alpha=0 pixels
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = dc ? CreateCompatibleBitmap(hdc, rc.dx, rc.dy) : nullptr;
    HGDIOBJ oldBmp = (dc && bmp) ? SelectObject(dc, bmp) : nullptr;
    HDC drawDc = (dc && bmp) ? dc : hdc;

    Color flyoutBg = ComboListFlyoutBg();
    bool light = IsLightColor(flyoutBg);
    Color txtCol = IsSpecialColor(p->dd->textColor) ? gColsWin[kColWinText] : p->dd->textColor;
    bool rtl = p->dd->hwnd && HwndIsRtl(p->dd->hwnd);
    {
        GfxHdc gfx(drawDc);
        gfx.FillRect(rc, flyoutBg);

        int insetX = DpiScaleByDpi(p->dpi, 4);
        int insetY = std::max(1, DpiScaleByDpi(p->dpi, 1));
        int selRad = DpiScaleByDpi(p->dpi, 3);
        int padX = DpiScaleByDpi(p->dpi, kDropDownTextDx);
        int scrollPad = p->hasScroll ? DpiScaleByDpi(p->dpi, 10) : 0;
        int itemL = rtl ? (scrollPad) : 0;
        int itemR = rtl ? rc.dx : (rc.dx - scrollPad);

        HFONT font = p->dd->hwnd ? (HFONT)SendMessageW(p->dd->hwnd, WM_GETFONT, 0, 0) : nullptr;
        HGDIOBJ prevFont = font ? SelectObject(drawDc, font) : nullptr;
        SetBkMode(drawDc, TRANSPARENT);
        if (!IsSpecialColor(txtCol)) {
            SetTextColor(drawDc, (COLORREF)txtCol);
        }
        UINT fmt =
            DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX | (rtl ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT);

        int endIdx = std::min(p->totalCount, p->scrollTop + p->visibleCount);
        for (int i = p->scrollTop; i < endIdx; i++) {
            int y = p->padY + ((i - p->scrollTop) * p->itemDy);
            Rect irc{itemL, y, std::max(0, itemR - itemL), p->itemDy};
            bool isSel = (i == p->selectedIdx);
            bool isHover = (i == p->hoverIdx);
            if (isHover || isSel) {
                Rect sel{irc.x + insetX, irc.y + insetY, std::max(0, irc.dx - (2 * insetX)),
                         std::max(0, irc.dy - (2 * insetY))};
                if (sel.dx > 0 && sel.dy > 0) {
                    u8 alpha = isHover ? (light ? 0x09 : 0x0f) : (light ? 0x06 : 0x0a);
                    Color hi = BlendOver(light ? kColBlack : kColWhite, flyoutBg, alpha);
                    gfx.FillRoundedRect(sel, std::min(selRad, sel.dy / 2), hi);
                    if (isSel) {
                        Color accent = gColsEdit[kColEditFocusLine];
                        if (accent != kColorUnset) {
                            int pillDx = std::max(2, DpiScaleByDpi(p->dpi, 3));
                            int pillDy = std::min(DpiScaleByDpi(p->dpi, 16), sel.dy - DpiScaleByDpi(p->dpi, 8));
                            if (pillDy > 0) {
                                int px = rtl ? (sel.Right() - pillDx) : sel.x;
                                Rect pill{px, sel.y + ((sel.dy - pillDy) / 2), pillDx, pillDy};
                                gfx.FillRoundedRect(pill, pillDx / 2, accent);
                            }
                        }
                    }
                }
            }
            if (i < len(p->dd->items)) {
                TempWStr ws = ToWStrTemp(p->dd->items[i]);
                if (ws.len > 0) {
                    RECT trc{irc.x + padX, irc.y, std::max(irc.x + padX, irc.Right() - padX), irc.Bottom()};
                    DrawTextW(drawDc, ws.s, ws.len, &trc, fmt);
                }
            }
        }
        if (prevFont) {
            SelectObject(drawDc, prevFont);
        }
        if (p->hasScroll) {
            Rect thumb = Win11ComboScrollThumbRect(p, rc);
            if (!thumb.IsEmpty()) {
                Color thumbCol = light ? MkGray(0x86) : MkGray(0x9a);
                gfx.FillRoundedRect(thumb, thumb.dx / 2, thumbCol);
            }
        }
    }
    if (dc && bmp) {
        BitBlt(hdc, 0, 0, rc.dx, rc.dy, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldBmp);
    }
    if (bmp) {
        DeleteObject(bmp);
    }
    if (dc) {
        DeleteDC(dc);
    }
}

static void CloseWin11ComboPopup(bool restoreFocus) {
    if (!gComboPopup || gComboPopup->closing) {
        return;
    }
    Win11ComboPopup* p = gComboPopup;
    p->closing = true;
    gComboPopup = nullptr;
    HWND comboHwnd = p->dd ? p->dd->hwnd : nullptr;
    HWND popupHwnd = p->hwnd;
    if (GetCapture() == popupHwnd) {
        ReleaseCapture();
    }
    if (popupHwnd) {
        DestroyWindow(popupHwnd);
    }
    if (restoreFocus && comboHwnd && IsWindow(comboHwnd)) {
        HWND edit = CbEditHwnd(comboHwnd);
        SetFocus(edit ? edit : comboHwnd);
    }
    if (comboHwnd && IsWindow(comboHwnd)) {
        InvalidateRect(comboHwnd, nullptr, FALSE);
        HWND parent = GetParent(comboHwnd);
        if (parent) {
            int id = GetDlgCtrlID(comboHwnd);
            SendMessageW(parent, WM_COMMAND, MAKEWPARAM(id, CBN_CLOSEUP), (LPARAM)comboHwnd);
        }
    }
    delete p;
}

static void CommitWin11ComboSelection(Win11ComboPopup* p, int idx) {
    if (!p || !p->dd || !p->dd->hwnd || idx < 0 || idx >= p->totalCount) {
        CloseWin11ComboPopup(true);
        return;
    }
    HWND comboHwnd = p->dd->hwnd;
    bool prevSuppress = p->dd->suppressNotify;
    p->dd->suppressNotify = true;
    CbSetCurrentSelection(comboHwnd, idx);
    if (HWND edit = CbEditHwnd(comboHwnd); edit && idx < len(p->dd->items)) {
        TempWStr ws = ToWStrTemp(p->dd->items[idx]);
        SetWindowTextW(edit, ws.s);
        CbEditSelectAll(comboHwnd);
    }
    p->dd->suppressNotify = prevSuppress;
    CloseWin11ComboPopup(true);
    if (IsWindow(comboHwnd)) {
        HWND parent = GetParent(comboHwnd);
        if (parent) {
            int id = GetDlgCtrlID(comboHwnd);
            SendMessageW(parent, WM_COMMAND, MAKEWPARAM(id, CBN_SELCHANGE), (LPARAM)comboHwnd);
        }
    }
}

static LRESULT CALLBACK Win11ComboListWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* p = (Win11ComboPopup*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (!p || p->closing) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PRINTCLIENT && wp) {
        PaintWin11ComboPopup(p, (HDC)wp);
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc) {
            PaintWin11ComboPopup(p, hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSEWHEEL) {
        if (p->hasScroll) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            int step = (delta > 0) ? -1 : 1;
            int prev = p->scrollTop;
            p->scrollTop += step * 2;
            Win11ComboClampScroll(p);
            if (p->scrollTop != prev) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    if (msg == WM_MOUSEMOVE) {
        Rect rc = HwndClientRect(hwnd);
        int x = GET_X_LPARAM(lp);
        int y = GET_Y_LPARAM(lp);
        if (p->draggingThumb) {
            int trackH = std::max(1, rc.dy - (2 * p->padY));
            Rect thumb = Win11ComboScrollThumbRect(p, rc);
            int scrollable = std::max(1, trackH - thumb.dy);
            int maxScroll = std::max(1, p->totalCount - p->visibleCount);
            int nextTop = p->dragStartTop + MulDiv(y - p->dragStartY, maxScroll, scrollable);
            p->scrollTop = nextTop;
            Win11ComboClampScroll(p);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        int nextHover = Win11ComboItemAtPoint(p, x, y, rc);
        if (nextHover != p->hoverIdx) {
            p->hoverIdx = nextHover;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) {
        Rect rc = HwndClientRect(hwnd);
        int x = GET_X_LPARAM(lp);
        int y = GET_Y_LPARAM(lp);
        if (!rc.Contains({x, y})) {
            CloseWin11ComboPopup(false);
            return 0;
        }
        if (p->hasScroll) {
            Rect thumb = Win11ComboScrollThumbRect(p, rc);
            if (thumb.Contains({x, y})) {
                p->draggingThumb = true;
                p->dragStartY = y;
                p->dragStartTop = p->scrollTop;
                return 0;
            }
            int trackW = DpiScaleByDpi(p->dpi, 12);
            bool rtl = p->dd && p->dd->hwnd && HwndIsRtl(p->dd->hwnd);
            if (rtl ? (x < trackW) : (x >= rc.dx - trackW)) {
                if (y < thumb.y) {
                    p->scrollTop -= p->visibleCount;
                } else {
                    p->scrollTop += p->visibleCount;
                }
                Win11ComboClampScroll(p);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        int idx = Win11ComboItemAtPoint(p, x, y, rc);
        if (idx >= 0) {
            CommitWin11ComboSelection(p, idx);
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP) {
        p->draggingThumb = false;
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        int cur = p->hoverIdx >= 0 ? p->hoverIdx : p->selectedIdx;
        if (wp == VK_ESCAPE) {
            CloseWin11ComboPopup(true);
            return 0;
        }
        if (wp == VK_RETURN || wp == VK_SPACE) {
            CommitWin11ComboSelection(p, cur >= 0 ? cur : 0);
            return 0;
        }
        int next = cur;
        if (wp == VK_DOWN) {
            next = cur < 0 ? 0 : std::min(p->totalCount - 1, cur + 1);
        } else if (wp == VK_UP) {
            next = cur < 0 ? (p->totalCount - 1) : std::max(0, cur - 1);
        } else if (wp == VK_HOME) {
            next = 0;
        } else if (wp == VK_END) {
            next = p->totalCount - 1;
        } else if (wp == VK_NEXT) {
            next = std::min(p->totalCount - 1, (cur < 0 ? 0 : cur) + p->visibleCount);
        } else if (wp == VK_PRIOR) {
            next = std::max(0, (cur < 0 ? 0 : cur) - p->visibleCount);
        } else {
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        p->hoverIdx = next;
        p->selectedIdx = next;
        Win11ComboEnsureVisible(p, next);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (msg == WM_CHAR && wp > 32 && p->dd) {
        if (HWND edit = CbEditHwnd(p->dd->hwnd)) {
            // editable combo: typing goes to its text, as with the native list
            CloseWin11ComboPopup(true);
            SendMessageW(edit, WM_CHAR, wp, lp);
            return 0;
        }
        // like the native list: a letter goes to the next item starting with it
        WCHAR ch = (WCHAR)CharUpperW((LPWSTR)(UINT_PTR)(WCHAR)wp);
        int cur = p->hoverIdx >= 0 ? p->hoverIdx : p->selectedIdx;
        int n = std::min(p->totalCount, len(p->dd->items));
        for (int k = 1; k <= n; k++) {
            int idx = ((cur < 0 ? -1 : cur) + k) % n;
            TempWStr ws = ToWStrTemp(p->dd->items[idx]);
            if (ws.len > 0 && (WCHAR)CharUpperW((LPWSTR)(UINT_PTR)ws.s[0]) == ch) {
                p->hoverIdx = idx;
                p->selectedIdx = idx;
                Win11ComboEnsureVisible(p, idx);
                InvalidateRect(hwnd, nullptr, FALSE);
                break;
            }
        }
        return 0;
    }
    if (msg == WM_KILLFOCUS || (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) || msg == WM_CAPTURECHANGED) {
        if (msg == WM_CAPTURECHANGED && (HWND)lp == hwnd) {
            return 0;
        }
        CloseWin11ComboPopup(false);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool OpenWin11ComboPopup(DropDown* dd) {
    if (!dd || !dd->hwnd) {
        return false;
    }
    CloseWin11ComboPopup(false);
    // like the native list: the parent hears CBN_DROPDOWN first, and may still
    // fill the list (e.g. the find history)
    HWND comboHwnd = dd->hwnd;
    if (HWND parent = GetParent(comboHwnd)) {
        int id = GetDlgCtrlID(comboHwnd);
        SendMessageW(parent, WM_COMMAND, MAKEWPARAM(id, CBN_DROPDOWN), (LPARAM)comboHwnd);
    }
    if (!IsWindow(comboHwnd) || IsWin11ComboPopupOpenFor(dd)) {
        return IsWin11ComboPopupOpenFor(dd);
    }
    int count = len(dd->items);
    if (count <= 0) {
        return false;
    }
    if (!gWin11ComboListClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = Win11ComboListWndProc;
        wc.hInstance = GetInstance();
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWin11ComboListClass;
        RegisterClassExW(&wc);
        gWin11ComboListClassRegistered = true;
    }
    auto* p = new Win11ComboPopup();
    p->dd = dd;
    p->dpi = DpiGetForHwnd(dd->hwnd);
    p->itemDy = DpiScaleByDpi(p->dpi, 28);
    p->padY = DpiScaleByDpi(p->dpi, 4);
    p->totalCount = count;
    p->visibleCount = std::min(count, 10);
    p->hasScroll = count > p->visibleCount;
    p->selectedIdx = CbGetCurrentSelection(dd->hwnd);
    p->hoverIdx = p->selectedIdx;
    Win11ComboEnsureVisible(p, p->selectedIdx);

    RECT wr{};
    GetWindowRect(dd->hwnd, &wr);
    int droppedW = (int)SendMessageW(dd->hwnd, CB_GETDROPPEDWIDTH, 0, 0);
    int w = std::max((int)(wr.right - wr.left), droppedW);
    int h = (p->visibleCount * p->itemDy) + (2 * p->padY);
    int gap = DpiScaleByDpi(p->dpi, 2);
    int x = wr.left;
    int y = wr.bottom + gap;

    HMONITOR mon = MonitorFromRect(&wr, MONITOR_DEFAULTTONEAREST);
    if (mon) {
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(mon, &mi)) {
            RECT wa = mi.rcWork;
            if (y + h > wa.bottom && wr.top - gap - h >= wa.top) {
                y = wr.top - gap - h;
            }
            if (x + w > wa.right) {
                x = std::max<LONG>(wa.left, wa.right - w);
            }
            x = std::max<LONG>(x, wa.left);
        }
    }

    HWND owner = GetAncestor(dd->hwnd, GA_ROOT);
    DWORD exStyle = WS_EX_TOOLWINDOW;
    p->hwnd =
        CreateWindowExW(exStyle, kWin11ComboListClass, L"", WS_POPUP, x, y, w, h, owner, nullptr, GetInstance(), p);
    if (!p->hwnd) {
        delete p;
        return false;
    }
    Color flyoutBg = ComboListFlyoutBg();
    bool light = IsLightColor(flyoutBg);
    COLORREF border = (COLORREF)BlendOver(light ? kColBlack : kColWhite, flyoutBg, light ? 0x20 : 0x1c);
    HwndSetPopupCornersAndBorder(p->hwnd, true, border, true);
    gComboPopup = p;

    ShowWindow(p->hwnd, SW_SHOW);
    SetFocus(p->hwnd);
    SetCapture(p->hwnd);
    RedrawWindow(p->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    return true;
}

static LRESULT CALLBACK ComboListProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR dwRefData) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ComboListProc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (!gGuiRoundedPopups) {
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    auto* dd = (DropDown*)dwRefData;
    if (msg == WM_ERASEBKGND) {
        if (dd && wp) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect((HDC)wp, &rc, dd->BackgroundBrush(ComboListFlyoutBg()));
        }
        return 1;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void ApplyDropDownListCorners(HWND hwnd, DropDown* dd) {
    if (!hwnd) {
        return;
    }
    COMBOBOXINFO cbi{};
    cbi.cbSize = sizeof(cbi);
    if (GetComboBoxInfo(hwnd, &cbi) && cbi.hwndList) {
        Color flyoutBg = ComboListFlyoutBg();
        bool light = IsLightColor(flyoutBg);
        COLORREF border = (COLORREF)BlendOver(light ? kColBlack : kColWhite, flyoutBg, light ? 0x20 : 0x1c);
        HwndSetPopupCornersAndBorder(cbi.hwndList, gGuiRoundedPopups, border, true);
        if (dd) {
            RemoveWindowSubclass(cbi.hwndList, ComboListProc, kComboListSubclassId);
            SetWindowSubclass(cbi.hwndList, ComboListProc, kComboListSubclassId, (DWORD_PTR)dd);
        }
    }
}

static void DrawColorSwatchItem(DropDown* w, DRAWITEMSTRUCT* dis) {
    if (dis->itemID == (UINT)-1) {
        return;
    }
    // Combo owner-draw is a native list DC; GfxHdc paints immediately and
    // does not need Direct2D BindDC (which fails on some 24-bit combo DCs).
    GfxHdc gfx(dis->hDC);
    Rect rc = ToRect(dis->rcItem);
    bool selected = (dis->itemState & ODS_SELECTED) != 0;
    bool inEdit = (dis->itemState & ODS_COMBOBOXEDIT) != 0;
    Color baseBg = IsSpecialColor(w->bgColor) ? GetSysColor(COLOR_WINDOW) : w->bgColor;
    Color baseTxt = IsSpecialColor(w->textColor) ? GetSysColor(COLOR_WINDOWTEXT) : w->textColor;

    if (gGuiRoundedPopups) {
        int dpi = w->hwnd ? DpiGetForHwnd(w->hwnd) : 96;
        bool rtl = w->hwnd && HwndIsRtl(w->hwnd);
        bool disabled = (dis->itemState & ODS_DISABLED) != 0;
        bool focused = (dis->itemState & ODS_FOCUS) != 0 && !(dis->itemState & ODS_NOFOCUSRECT);
        bool light = IsLightColor(baseBg);
        Color drawTxt =
            (disabled && gColsBtn[kColBtnTextDisabled] != kColorUnset) ? gColsBtn[kColBtnTextDisabled] : baseTxt;
        gfx.FillRect(rc, baseBg);
        int padX = DpiScaleByDpi(dpi, inEdit ? 4 : kDropDownTextDx);
        int padEnd = inEdit ? DpiScaleByDpi(dpi, 3) : padX;
        int insetY = std::max(1, DpiScaleByDpi(dpi, 2));
        if (selected && !inEdit) {
            int insetX = DpiScaleByDpi(dpi, 4);
            Rect sel = {rc.x + insetX, rc.y + insetY, rc.dx - (2 * insetX), rc.dy - (2 * insetY)};
            if (sel.dx > 0 && sel.dy > 0) {
                Color hi = BlendOver(light ? kColBlack : kColWhite, baseBg, light ? 0x09 : 0x0f);
                gfx.FillRoundedRect(sel, std::min(DpiScaleByDpi(dpi, 3), sel.dy / 2), hi);
                Color accent = gColsEdit[kColEditFocusLine];
                if (accent != kColorUnset) {
                    int pillDx = DpiScaleByDpi(dpi, 3);
                    int pillDy = std::min(DpiScaleByDpi(dpi, 16), sel.dy - DpiScaleByDpi(dpi, 8));
                    if (pillDy > 0) {
                        int px = rtl ? (sel.Right() - pillDx) : sel.x;
                        Rect pill = {px, sel.y + ((sel.dy - pillDy) / 2), pillDx, pillDy};
                        gfx.FillRoundedRect(pill, pillDx / 2, accent);
                    }
                }
            }
        }
        int padY = DpiScaleByDpi(dpi, 3);
        int sw = std::max(rc.dy - (2 * padY), 8);
        int swX = rtl ? (rc.Right() - padX - sw) : (rc.x + padX);
        Rect swatch{swX, rc.y + ((rc.dy - sw) / 2), sw, sw};
        Color col = kColorTransparent;
        if ((int)dis->itemID < len(w->itemColors)) {
            col = w->itemColors[(int)dis->itemID];
        }
        Color swBorder = BlendOver(light ? kColBlack : kColWhite, baseBg, light ? 0x29 : 0x24);
        if (col == kColorTransparent || ColorSkipsPaint(col)) {
            PaintCheckerSwatch(&gfx, swatch);
            gfx.DrawRect(swatch, swBorder, 1);
        } else {
            gfx.FillRoundedRect(swatch, std::min(DpiScaleByDpi(dpi, 3), sw / 2), col, swBorder);
        }
        Str name;
        if ((int)dis->itemID < len(w->items)) {
            name = w->items[(int)dis->itemID];
        }
        if (name && w->font) {
            int gap = DpiScaleByDpi(dpi, 8);
            int textL = rtl ? (rc.x + padEnd) : (swatch.Right() + gap);
            int textR = rtl ? (swatch.x - gap) : (rc.Right() - padEnd);
            Rect textRc{textL, rc.y, std::max(0, textR - textL), rc.dy};
            gfx.DrawText(name, textRc, gfxTextVCenter | gfxTextSingleLine | gfxTextEllipsis, w->font, drawTxt);
        }
        if (focused && inEdit) {
            GfxPaintWinUIFocusRing(&gfx, rc, DpiScaleByDpi(dpi, 4), light, dpi);
        }
        return;
    }

    Color bg = selected ? GetSysColor(COLOR_HIGHLIGHT) : baseBg;
    Color txt = selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : baseTxt;
    gfx.FillRect(rc, bg);

    int pad = DpiScale(3);
    int sw = std::max(rc.dy - (2 * pad), 8);
    Rect swatch{rc.x + pad, rc.y + ((rc.dy - sw) / 2), sw, sw};
    Color col = kColorTransparent;
    if ((int)dis->itemID < len(w->itemColors)) {
        col = w->itemColors[(int)dis->itemID];
    }
    if (col == kColorTransparent || ColorSkipsPaint(col)) {
        PaintCheckerSwatch(&gfx, swatch);
    } else {
        gfx.FillRect(swatch, col);
    }
    gfx.DrawRect(swatch, MkRgb(80, 80, 80), 1);

    Str name;
    if ((int)dis->itemID < len(w->items)) {
        name = w->items[(int)dis->itemID];
    }
    if (name && w->font) {
        int gap = DpiScale(6);
        Rect textRc{swatch.x + swatch.dx + gap, rc.y, rc.Right() - (swatch.x + swatch.dx + gap + pad), rc.dy};
        gfx.DrawText(name, textRc, gfxTextVCenter | gfxTextSingleLine | gfxTextEllipsis, w->font, txt);
    }
    if (dis->itemState & ODS_FOCUS) {
        gfx.DrawFocusRect(rc);
    }
}

void DropDown::OnMessageReflect(ControlBase::MessageReflectEvent* ev) {
    if (colorSwatches && ev->msg == WM_MEASUREITEM) {
        auto* mis = (MEASUREITEMSTRUCT*)ev->lparam;
        if (mis->CtlType == ODT_COMBOBOX || mis->CtlType == ODT_LISTBOX) {
            mis->itemHeight = (UINT)ColorSwatchItemDy(font, hwnd);
            ev->result = TRUE;
        }
        return;
    }
    if (colorSwatches && ev->msg == WM_DRAWITEM) {
        auto* dis = (DRAWITEMSTRUCT*)ev->lparam;
        if (dis->CtlType == ODT_COMBOBOX || dis->CtlType == ODT_LISTBOX) {
            DrawColorSwatchItem(this, dis);
            ev->result = TRUE;
        }
        return;
    }
    if (ev->msg == WM_CTLCOLOREDIT || ev->msg == WM_CTLCOLORSTATIC || ev->msg == WM_CTLCOLORLISTBOX) {
        HDC hdc = (HDC)ev->wparam;
        if (!IsSpecialColor(textColor)) {
            SetTextColor(hdc, textColor);
        }
        if (!IsSpecialColor(bgColor)) {
            SetBkColor(hdc, bgColor);
            SetBkMode(hdc, OPAQUE);
        }
        ev->result = (LRESULT)BackgroundBrush();
    }
}

HWND DropDown::Create(const CreateArgs& args) {
    onCommand = MkMethod1<DropDown, ControlBase::CommandEvent*, &DropDown::OnCommand>(this);
    onMessageReflect = MkMethod1<DropDown, ControlBase::MessageReflectEvent*, &DropDown::OnMessageReflect>(this);
    colorSwatches = args.colorSwatches;
    CreateControlArgs cargs;
    cargs.parent = args.parent;
    cargs.isRtl = args.isRtl;
    cargs.visible = args.visible;
    cargs.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP;
    if (args.isEditable) {
        cargs.style |= CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL;
    } else {
        cargs.style |= CBS_DROPDOWNLIST | WS_VSCROLL;
    }
    if (colorSwatches) {
        cargs.style |= CBS_OWNERDRAWFIXED | CBS_HASSTRINGS;
        static UINT nextId = 0x500;
        cargs.ctrlId = (HMENU)(INT_PTR)nextId++;
    }
    cargs.className = WC_COMBOBOX;
    cargs.font = args.font;

    ControlBase::CreateControl(cargs);
    if (!hwnd) {
        return nullptr;
    }

    SetWindowSubclass(hwnd, DropDownProc, 0, (DWORD_PTR)this);
    if (gGuiRoundedPopups) {
        SetDropDownEditMargin(hwnd);
        ApplyDropDownListCorners(hwnd, this);
    }
    if (HWND hwndEdit = CbEditHwnd(hwnd)) {
        SetWindowSubclass(hwndEdit, DropDownEditProc, 0, (DWORD_PTR)this);
    }
    CbSetCurrentSelection(hwnd, -1);
    CbSetMinVisible(hwnd, 10);
    if (colorSwatches) {
        int dy = ColorSwatchItemDy(font, hwnd);
        CbSetItemHeight(hwnd, 0, dy);
        CbSetItemHeight(hwnd, -1, dy);
    }

    SizeToIdealSize(this);
    return hwnd;
}

void DropDown::ApplyRoundedFrame() {
    if (!hwnd) {
        return;
    }
    if (gGuiRoundedPopups) {
        // installed last, it runs first and gets WM_PAINT before the others paint
        RemoveWindowSubclass(hwnd, DropDownProc, 0);
        SetWindowSubclass(hwnd, DropDownProc, 0, (DWORD_PTR)this);
    }
    SetDropDownEditMargin(hwnd);
    ApplyDropDownListCorners(hwnd, this);
    InvalidateRect(hwnd, nullptr, TRUE);
}

// Editable combos keep the keyboard focus on the inner Edit. Focusing the
// ComboBox HWND itself uses the main accelerator table, so a leftover F from
// Ctrl+F can fire CmdToggleFullscreen and take focus away.
void DropDown::SetFocus() {
    HWND edit = CbEditHwnd(hwnd);
    HwndSetFocus(edit ? edit : hwnd);
}

bool DropDown::IsFocused() const {
    if (!hwnd) {
        return false;
    }
    if (HwndIsFocused(hwnd)) {
        return true;
    }
    HWND edit = CbEditHwnd(hwnd);
    return edit && HwndIsFocused(edit);
}

void DropDown::SetItems(StrVec& newItems) {
    items.Reset();
    VecReset(itemColors);
    int n = len(newItems);
    for (int i = 0; i < n; i++) {
        Str s = newItems[i];
        items.Append(s);
    }
    SetDropDownItems(hwnd, items);
    CbSetCurrentSelection(hwnd, -1);
}

// Rebuild the list under a user who is still typing, e.g. the find history
// growing while find-as-you-type runs. Do not go through SetItems: both the
// CB_RESETCONTENT it starts with and the CbSetCurrentSelection(-1) it ends
// with empty a CBS_DROPDOWN edit.
void DropDown::SetItemsKeepText(StrVec& newItems) {
    Str cur = str::Dup(GetTextTemp());
    int selStart = 0, selEnd = 0;
    CbEditGetSelection(hwnd, selStart, selEnd);
    bool prev = suppressNotify;
    suppressNotify = true;

    items.Reset();
    VecReset(itemColors);
    int nItems = len(newItems);
    for (int i = 0; i < nItems; i++) {
        items.Append(newItems[i]);
    }
    ReplaceDropDownItems(hwnd, items);

    // dropping the list selection empties the edit; put the text back. The
    // text is what the box means now - the list index it came from is stale
    // once the list is rebuilt.
    if (!str::Eq(GetTextTemp(), cur)) {
        SetText(cur);
        int n = len(cur);
        if (selStart > n) {
            selStart = n;
        }
        if (selEnd > n) {
            selEnd = n;
        }
        CbEditSelectText(hwnd, selStart, selEnd);
    }
    str::Free(cur);
    suppressNotify = prev;
}

static void DropDownItemsFromStringArray(StrVec& items, SeqStrings strings) {
    for (Str s = SeqStrFirst(strings); len(s) > 0; s = SeqStrNext(s)) {
        items.Append(s);
    }
}

void DropDown::SetItemsSeqStrings(SeqStrings items) {
    StrVec strings;
    DropDownItemsFromStringArray(strings, items);
    SetItems(strings);
}

Size DropDown::GetIdealSize() {
    Size s1 = PlatformFontMeasureText(font, StrL("Minimal"));

    int n = len(items);
    for (int i = 0; i < n; i++) {
        Str s = items[i];
        Size s2 = PlatformFontMeasureText(font, s);
        s1.dx = std::max(s1.dx, s2.dx);
        s1.dy = std::max(s1.dy, s2.dy);
    }
    // TODO: not sure if I want scrollbar. Only needed if a lot of items
    int dxPad = DpiGetSystemMetrics(SM_CXVSCROLL);
    int dx = s1.dx + dxPad + DpiScale(8);
    if (idealDx > 0 && dx < idealDx) {
        dx = idealDx;
    }
    if (maxDx > 0 && dx > maxDx) {
        dx = maxDx;
    }
    if (colorSwatches) {
        dx += s1.dy + DpiScale(10);
    }
    // TODO: 5 is a guessed number.
    int dyPad = DpiScale(4);
    int dy = s1.dy + dyPad;
    Rect rc = HwndWindowRect(hwnd);
    dy = std::max(rc.dy, dy);
    return {dx, dy};
}

void DropDown::SetCursorId(LPWSTR id) {
    cursorId = id;
}

// the base/Win.h combo box helpers, taking the control instead of its HWND
static HWND HwndOf(DropDown* dd) {
    return dd ? dd->hwnd : nullptr;
}

void CbSetCueBanner(DropDown* dd, Str s) {
    CbSetCueBanner(HwndOf(dd), s);
}

int CbGetTextLen(DropDown* dd) {
    return CbGetTextLen(HwndOf(dd));
}

bool CbIsDropped(DropDown* dd) {
    return CbIsDropped(HwndOf(dd));
}

int CbGetCurrentSelection(DropDown* dd) {
    return CbGetCurrentSelection(HwndOf(dd));
}

void CbSetCurrentSelection(DropDown* dd, int n) {
    if (!dd) {
        return;
    }
    if (n < 0) {
        CbSetCurrentSelection(dd->hwnd, -1);
        return;
    }
    ReportIf(n >= len(dd->items));
    CbSetCurrentSelection(dd->hwnd, n);
}

HWND CbEditHwnd(DropDown* dd) {
    return CbEditHwnd(HwndOf(dd));
}

void CbEditSelectAll(DropDown* dd) {
    CbEditSelectAll(HwndOf(dd));
}

void CbEditSelectText(DropDown* dd, int start, int end) {
    CbEditSelectText(HwndOf(dd), start, end);
}

void CbEditGetSelection(DropDown* dd, int& start, int& end) {
    CbEditGetSelection(HwndOf(dd), start, end);
}

void CbEditSetModified(DropDown* dd, bool on) {
    CbEditSetModified(HwndOf(dd), on);
}

bool CbEditIsModified(DropDown* dd) {
    return CbEditIsModified(HwndOf(dd));
}

static BOOL CALLBACK RaiseRoundedFrameProc(HWND hwnd, LPARAM) {
    DWORD_PTR ref = 0;
    if (GetWindowSubclass(hwnd, DropDownProc, 0, &ref) && ref) {
        ((DropDown*)ref)->ApplyRoundedFrame();
    }
    return TRUE;
}

// darkmodelib subclasses the combos of a window when it themes it; a subclass
// installed later runs first, so it painted over our rounded frame. Called
// after it, this puts ours back on top in Win11 and clears Win11 margins /
// DWM list corners when switching back to Classic
void DropDownsRaiseRoundedFrames(HWND parent) {
    if (!parent) {
        return;
    }
    EnumChildWindows(parent, RaiseRoundedFrameProc, 0);
}
