/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).

#include "base/Base.h"
#include "base/GdiPlusUtil.h"
#include "base/GuessFileType.h"
#include "base/Win.h"
#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "MainWindow.h"
#include "ContentEditCommon.h"
#include "ContentEdit.h"

// ----- painting

static void DrawOutline(Gdiplus::Graphics& g, Rect rc, Gdiplus::Color col, float width, bool dashed) {
    Gdiplus::Pen pen(col, width);
    if (dashed) {
        pen.SetDashStyle(Gdiplus::DashStyleDash);
    }
    g.DrawRectangle(&pen, (float)rc.x - 1.5f, (float)rc.y - 1.5f, (float)rc.dx + 3, (float)rc.dy + 3);
}

static void PlaceTextEdit(MainWindow* win);

void PaintContentEditOverlay(MainWindow* win, HDC hdc) {
    if (!IsContentEditOn(win)) {
        return;
    }
    // the page may have been scrolled or zoomed under an open box
    PlaceTextEdit(win);
    ContentEditPaint p;
    if (!ContentEditGetPaint(win, &p)) {
        return;
    }
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Color accent(255, 0x19, 0x71, 0xc2);
    Gdiplus::Color accentSoft(200, 0x19, 0x71, 0xc2);

    if (p.hasHover) {
        DrawOutline(g, p.hover, accentSoft, 1.0f, true);
    }
    if (p.hasSel) {
        DrawOutline(g, p.sel, accent, 1.5f, p.dragging);
    }
    if (p.showHandles) {
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        Gdiplus::Pen border(accent, 1.2f);
        for (Rect h : p.handles) {
            g.FillRectangle(&white, h.x, h.y, h.dx, h.dy);
            g.DrawRectangle(&border, h.x, h.y, h.dx, h.dy);
        }
    }
    if (p.dragging) {
        DrawOutline(g, p.ghost, accent, 1.5f, true);
    }
}

// ----- cursor

bool ContentEditSetCursor(MainWindow* win, int x, int y) {
    ContentEditCursor c;
    if (!ContentEditCursorAt(win, x, y, &c)) {
        return false;
    }
    switch (c) {
        case ContentEditCursor::SizeNWSE:
            SetCursorCached(IDC_SIZENWSE);
            break;
        case ContentEditCursor::SizeNESW:
            SetCursorCached(IDC_SIZENESW);
            break;
        default:
            SetCursorCached(IDC_SIZEALL);
            break;
    }
    return true;
}

void ContentEditAppCapture(MainWindow* win, bool on) {
    if (on) {
        SetCapture(win->hwndCanvas);
    } else if (GetCapture() == win->hwndCanvas) {
        ReleaseCapture();
    }
}

// ----- the box for retyping a text line (like the free text in-place box)

static HWND gEditHwnd = nullptr;
static HFONT gEditFont = nullptr;
static WNDPROC gEditDefProc = nullptr;
static int gEditFontPx = 0;
static int gEditRows = 1;
static Rect gEditElemRc;
static MainWindow* gEditWin = nullptr;

static void ResizeTextEdit();

static LRESULT CALLBACK WndProcContentTextEdit(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* win = gEditWin;
    if (!win || !gEditDefProc) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    switch (msg) {
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                ContentEditFinishTextEdit(win, false, {});
                return 0;
            }
            if ((wp == VK_RETURN && !IsShiftPressed()) || wp == VK_TAB) {
                ContentEditFinishTextEdit(win, true, str::DupTemp(HwndGetTextTemp(hwnd)));
                return 0;
            }
            break;
        case WM_KILLFOCUS:
            // clicking elsewhere keeps what was typed; the focus is going
            // where the user put it, so don't take it back
            ContentEditFinishTextEdit(win, true, str::DupTemp(HwndGetTextTemp(hwnd)), false);
            return 0;
    }
    LRESULT res = CallWindowProcW(gEditDefProc, hwnd, msg, wp, lp);
    if (hwnd == gEditHwnd && (msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_PASTE || msg == WM_CUT ||
                              msg == WM_CLEAR || msg == WM_UNDO || msg == WM_SETTEXT)) {
        int rows = std::min(Edit_GetLineCount(hwnd), 8);
        if (rows != gEditRows) {
            gEditRows = rows;
            ResizeTextEdit();
        }
    }
    return res;
}

static Rect EditBoxRect(MainWindow* win, Rect rc, int fontPx) {
    int pad = DpiScale(4);
    int dx = std::max(rc.dx + DpiScale(40), DpiScale(160));
    int dy = std::max(rc.dy, fontPx) + pad * 2;
    int y = rc.y + rc.dy / 2 - dy / 2;
    dy += (gEditRows - 1) * (fontPx * 3 / 2);
    return Rect(rc.x - pad, y, dx, dy);
}

static void PlaceTextEdit(MainWindow* win) {
    if (!gEditHwnd) {
        return;
    }
    Rect rc;
    if (!ContentEditSelectionRect(win, &rc) || rc == gEditElemRc) {
        return;
    }
    gEditElemRc = rc;
    ResizeTextEdit();
}

static void ResizeTextEdit() {
    Rect box = EditBoxRect(gEditWin, gEditElemRc, gEditFontPx);
    SetWindowPos(gEditHwnd, nullptr, box.x, box.y, box.dx, box.dy, SWP_NOZORDER | SWP_NOACTIVATE);
}

bool ContentEditAppStartTextEdit(MainWindow* win, Rect rc, Str text, int fontPx) {
    if (gEditHwnd) {
        return false;
    }
    HWND hwndCanvas = win->hwndCanvas;
    int pad = DpiScale(4);
    gEditRows = 1;
    Rect box = EditBoxRect(win, rc, fontPx);
    DWORD style = WS_CHILD | WS_VISIBLE | WS_BORDER | ES_MULTILINE | ES_WANTRETURN | ES_AUTOHSCROLL | ES_AUTOVSCROLL;
    HMODULE hmod = GetModuleHandleW(nullptr);
    HWND h = CreateWindowExW(0, WC_EDITW, L"", style, box.x, box.y, box.dx, box.dy, hwndCanvas, nullptr, hmod, nullptr);
    if (!h) {
        return false;
    }
    gEditFont = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SetWindowFont(h, gEditFont, TRUE);
    SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(pad, pad));
    HwndSetText(h, text);
    gEditDefProc = (WNDPROC)GetWindowLongPtrW(h, GWLP_WNDPROC);
    SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)WndProcContentTextEdit);
    gEditHwnd = h;
    gEditWin = win;
    gEditFontPx = fontPx;
    gEditElemRc = rc;
    HwndSetFocus(h);
    Edit_SetSel(h, 0, -1);
    return true;
}

void ContentEditAppEndTextEdit(MainWindow* win, bool refocusFrame) {
    if (!gEditHwnd) {
        return;
    }
    HWND h = gEditHwnd;
    gEditHwnd = nullptr;
    gEditWin = nullptr;
    // unsubclass before destroying so the WM_KILLFOCUS that comes with it
    // doesn't come back
    SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)gEditDefProc);
    gEditDefProc = nullptr;
    DestroyWindow(h);
    if (gEditFont) {
        DeleteObject(gEditFont);
        gEditFont = nullptr;
    }
    if (refocusFrame) {
        HwndSetFocus(win->hwndFrame);
    }
}
