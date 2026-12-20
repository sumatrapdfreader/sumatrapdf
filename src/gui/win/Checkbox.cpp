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

//- Checkbox

// https://docs.microsoft.com/en-us/windows/win32/controls/buttons

static Kind kindCheckbox = "checkbox";

static Checkbox::State GetButtonState(HWND hwnd) {
    auto res = Button_GetCheck(hwnd);
    return (Checkbox::State)res;
}

static void SetButtonState(HWND hwnd, Checkbox::State newState) {
    ReportIf(!hwnd);
    Button_SetCheck(hwnd, newState);
}

// Windows 11 checkbox / radio button painting (20x20 box, 8px label gap)
constexpr int kWinUICheckBoxDx = 20;
constexpr int kWinUICheckBoxGap = 8;
constexpr UINT_PTR kWinUICheckSubclassId = 0x5c4ec401;

static bool IsRadioButton(HWND hwnd) {
    LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    if (style & BS_PUSHLIKE) {
        return false;
    }
    int type = style & BS_TYPEMASK;
    return type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON;
}

static bool IsPlainCheckOrRadio(HWND hwnd) {
    LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    if (style & BS_PUSHLIKE) {
        return false;
    }
    switch (style & BS_TYPEMASK) {
        case BS_CHECKBOX:
        case BS_AUTOCHECKBOX:
        case BS_3STATE:
        case BS_AUTO3STATE:
        case BS_RADIOBUTTON:
        case BS_AUTORADIOBUTTON:
            return true;
    }
    return false;
}

static bool CheckboxPaintsWinUI(HWND hwnd) {
    return gGuiRoundedPopups && gColBtnAccentFill != kColorUnset && IsPlainCheckOrRadio(hwnd);
}

// what's under the control: a dialog card, our background, the parent's pixels
static Color CheckboxGroundColor(HWND hwnd, ControlBase* c) {
    Color col = HwndCardColorUnderChild(hwnd);
    if (col == kColorUnset && c && !IsSpecialColor(c->bgColor)) {
        col = c->bgColor;
    }
    if (col == kColorUnset) {
        WindowBase* pw = hwnd ? WindowBaseFromHwnd(GetParent(hwnd)) : nullptr;
        if (pw && !IsSpecialColor(pw->bgColor)) {
            col = pw->bgColor;
        }
    }
    if (col == kColorUnset) {
        col = HwndColorAroundChild(hwnd);
    }
    if (col == kColorUnset) {
        col = gColsWin[kColWinBg];
    }
    return col;
}

static void PaintWinUICheckbox(HWND hwnd, HDC hdc) {
    if (!hdc) {
        return;
    }
    ControlBase* c = ControlFromHwnd(hwnd);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    Rect r = ToRect(rc);
    if (r.IsEmpty()) {
        return;
    }
    int dpi = DpiGetForHwnd(hwnd);
    Color bg = CheckboxGroundColor(hwnd, c);
    bool light = IsLightColor(bg);
    UINT st = (UINT)SendMessageW(hwnd, BM_GETSTATE, 0, 0);
    int check = (int)SendMessageW(hwnd, BM_GETCHECK, 0, 0);
    bool enabled = IsWindowEnabled(hwnd);
    bool pressed = enabled && (st & BST_PUSHED);
    bool hot = enabled && !pressed && (st & BST_HOT);
    bool checked = check == BST_CHECKED || check == BST_INDETERMINATE;
    LRESULT ui = SendMessageW(hwnd, WM_QUERYUISTATE, 0, 0);
    bool focusCue = (st & BST_FOCUS) && !(ui & UISF_HIDEFOCUS);

    Color fill, border, glyph = kColorUnset;
    if (checked) {
        Color accent = gColBtnAccentFill;
        if (!enabled) {
            fill = light ? BlendOver(kColBlack, bg, 0x37) : BlendOver(kColWhite, bg, 0x28);
        } else if (pressed) {
            fill = BlendOver(accent, bg, 0xcc);
        } else if (hot) {
            fill = BlendOver(accent, bg, 0xe6);
        } else {
            fill = accent;
        }
        border = fill;
        glyph = gColBtnAccentText;
        if (pressed) {
            glyph = light ? BlendOver(kColWhite, fill, 0xb3) : BlendOver(kColBlack, fill, 0x80);
        } else if (!enabled) {
            glyph = light ? kColWhite : BlendOver(kColWhite, fill, 0x87);
        }
    } else {
        if (!enabled) {
            fill = bg;
        } else if (pressed) {
            fill = light ? BlendOver(kColBlack, bg, 0x18) : BlendOver(kColWhite, bg, 0x12);
        } else if (hot) {
            fill = light ? BlendOver(kColBlack, bg, 0x0f) : BlendOver(kColWhite, bg, 0x0b);
        } else {
            fill = light ? BlendOver(kColBlack, bg, 0x06) : BlendOver(kColBlack, bg, 0x19);
        }
        bool weak = pressed || !enabled;
        if (light) {
            border = BlendOver(kColBlack, bg, weak ? 0x37 : 0x72);
        } else {
            border = BlendOver(kColWhite, bg, weak ? 0x28 : 0x8b);
        }
    }

    // paint into an unmirrored LTR bitmap so GDI+ shapes and GDI text share one coordinate space in RTL
    bool rtl = HwndIsRtl(hwnd);
    HDC mem = CreateCompatibleDC(hdc);
    if (!mem) {
        return;
    }
    SetLayout(mem, 0);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, r.dx, r.dy);
    if (!bmp) {
        DeleteDC(mem);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    {
        GfxHdc gfx(mem);
        gfx.FillRect(r, bg);
        int boxDx = DpiScaleByDpi(dpi, kWinUICheckBoxDx);
        boxDx = std::min(boxDx, r.dy);
        int boxX = rtl ? (r.dx - boxDx) : 0;
        Rect box = {boxX, (r.dy - boxDx) / 2, boxDx, boxDx};
        int radius = DpiScaleByDpi(dpi, 4);
        if (IsRadioButton(hwnd)) {
            if (checked) {
                gfx.FillEllipse(box, fill);
                int dotEpx = !enabled ? 12 : (pressed ? 10 : (hot ? 14 : 12));
                int dotDx = std::max(4, std::min(DpiScaleByDpi(dpi, dotEpx), box.dx - 4));
                Rect dot = {box.x + (box.dx - dotDx) / 2, box.y + (box.dy - dotDx) / 2, dotDx, dotDx};
                if (enabled) {
                    Rect ring = dot;
                    ring.Inflate(1, 1);
                    gfx.FillEllipse(ring, BlendOver(kColBlack, fill, light ? 0x24 : 0x33));
                }
                gfx.FillEllipse(dot, glyph);
            } else {
                gfx.FillEllipse(box, border);
                Rect innerBox = box;
                innerBox.Inflate(-1, -1);
                if (!innerBox.IsEmpty()) {
                    gfx.FillEllipse(innerBox, fill);
                }
            }
        } else {
            gfx.FillRoundedRect(box, radius, fill, border);
            if (check == BST_INDETERMINATE) {
                int dashDx = DpiScaleByDpi(dpi, 8);
                int dashDy = std::max(2, DpiScaleByDpi(dpi, 2));
                Rect dash = {box.x + (box.dx - dashDx) / 2, box.y + (box.dy - dashDy) / 2, dashDx, dashDy};
                gfx.FillRect(dash, glyph);
            } else if (check == BST_CHECKED) {
                float s = (float)boxDx / 20.f;
                float x0 = (float)box.x;
                float y0 = (float)box.y;
                Point p1 = {(int)(x0 + 5.5f * s + 0.5f), (int)(y0 + 10.5f * s + 0.5f)};
                Point p2 = {(int)(x0 + 8.5f * s + 0.5f), (int)(y0 + 13.5f * s + 0.5f)};
                Point p3 = {(int)(x0 + 14.5f * s + 0.5f), (int)(y0 + 7.0f * s + 0.5f)};
                float th = std::max(1.f, 1.25f * (float)dpi / 96.f);
                gfx.DrawLineAA(p1, p2, glyph, th);
                gfx.DrawLineAA(p2, p3, glyph, th);
            }
        }

        TempWStr text = HwndGetTextWTemp(hwnd);
        int n = len(text);
        int gap = DpiScaleByDpi(dpi, kWinUICheckBoxGap);
        RECT tr = rtl ? RECT{0, 0, box.x - gap, r.dy} : RECT{box.dx + gap, 0, r.dx, r.dy};
        if (n > 0 && tr.right > tr.left) {
            HFONT font = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
            HGDIOBJ oldFont = font ? SelectObject(mem, font) : nullptr;
            Color txt = c && !IsSpecialColor(c->textColor) ? c->textColor : gColsText[kColText];
            if (!enabled) {
                txt = gColsBtn[kColBtnTextDisabled];
            }
            SetTextColor(mem, txt);
            SetBkMode(mem, TRANSPARENT);
            UINT fmt = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
            if (rtl) {
                fmt |= DT_RIGHT | DT_RTLREADING;
            }
            if (ui & UISF_HIDEACCEL) {
                fmt |= DT_HIDEPREFIX;
            }
            DrawTextW(mem, text.s, n, &tr, fmt);
            if (focusCue) {
                // ring around the label since the box sits flush at the control edge
                RECT measure = tr;
                DrawTextW(mem, text.s, n, &measure, fmt | DT_CALCRECT);
                int pad = DpiScaleByDpi(dpi, 3);
                int textW = std::min((int)(measure.right - measure.left), (int)(tr.right - tr.left));
                int fx = rtl ? std::max((int)tr.left, (int)tr.right - textW - pad) : std::max(0, (int)tr.left - pad);
                Rect fr = {fx, 0, std::min(textW + (2 * pad), r.dx - fx), r.dy};
                GfxPaintWinUIFocusRing(&gfx, fr, radius + DpiScaleByDpi(dpi, 2), light, dpi);
            }
            if (oldFont) {
                SelectObject(mem, oldFont);
            }
        } else if (focusCue) {
            GfxPaintWinUIFocusRing(&gfx, box, radius, light, dpi);
        }
    }
    DWORD dstLayout = GetLayout(hdc);
    bool mirrored = dstLayout != GDI_ERROR && (dstLayout & LAYOUT_RTL);
    if (mirrored) {
        SetLayout(hdc, 0);
    }
    BitBlt(hdc, 0, 0, r.dx, r.dy, mem, 0, 0, SRCCOPY);
    if (mirrored) {
        SetLayout(hdc, dstLayout);
    }
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static void RepaintWinUICheckbox(HWND hwnd) {
    HDC hdc = GetDC(hwnd);
    if (hdc) {
        PaintWinUICheckbox(hwnd, hdc);
        ReleaseDC(hwnd, hdc);
    }
}

// the button draws itself (with GetDC) as its state changes, outside WM_PAINT:
// after each such message we paint over it
static bool MsgRepaintsButton(UINT msg) {
    switch (msg) {
        case BM_SETCHECK:
        case BM_SETSTATE:
        case BM_CLICK:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONUP:
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        case WM_CAPTURECHANGED:
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_ENABLE:
        case WM_SETTEXT:
        case WM_UPDATEUISTATE:
        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
            return true;
    }
    return false;
}

static LRESULT CALLBACK WinUICheckboxProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, WinUICheckboxProc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (!CheckboxPaintsWinUI(hwnd)) {
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintWinUICheckbox(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_PRINTCLIENT) {
        PaintWinUICheckbox(hwnd, (HDC)wp);
        return 0;
    }
    LRESULT stBefore = (msg == WM_MOUSEMOVE) ? SendMessageW(hwnd, BM_GETSTATE, 0, 0) : 0;
    LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
    if (MsgRepaintsButton(msg) && IsWindow(hwnd) && IsWindowVisible(hwnd) && CheckboxPaintsWinUI(hwnd)) {
        if (msg == WM_MOUSEMOVE && SendMessageW(hwnd, BM_GETSTATE, 0, 0) == stBefore) {
            return res;
        }
        RepaintWinUICheckbox(hwnd);
    }
    return res;
}

static void InstallWinUICheckboxPaint(HWND hwnd) {
    RemoveWindowSubclass(hwnd, WinUICheckboxProc, kWinUICheckSubclassId);
    SetWindowSubclass(hwnd, WinUICheckboxProc, kWinUICheckSubclassId, 0);
}

static BOOL CALLBACK RaiseWinUICheckboxProc(HWND hwnd, LPARAM) {
    DWORD_PTR ref = 0;
    if (GetWindowSubclass(hwnd, WinUICheckboxProc, kWinUICheckSubclassId, &ref)) {
        InstallWinUICheckboxPaint(hwnd);
    }
    return TRUE;
}

// like DropDownsRaiseRoundedFrames(): darkmodelib's subclass, installed after
// ours, would paint first. Puts ours back on top for every Checkbox in `parent`
void CheckboxesRaiseWinUIPaint(HWND parent) {
    if (!gGuiRoundedPopups || !parent) {
        return;
    }
    EnumChildWindows(parent, RaiseWinUICheckboxProc, 0);
}

Checkbox::Checkbox() {
    kind = kindCheckbox;
}

HWND Checkbox::Create(const CreateArgs& args) {
    onCommand = MkMethod1<Checkbox, ControlBase::CommandEvent*, &Checkbox::OnCommand>(this);
    onMessageReflect = MkMethod1<Checkbox, ControlBase::MessageReflectEvent*, &Checkbox::OnMessageReflect>(this);
    CreateControlArgs cargs;
    cargs.parent = args.parent;
    cargs.isRtl = args.isRtl;
    cargs.text = args.text;
    cargs.font = args.font;
    cargs.className = WC_BUTTONW;
    cargs.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP;
    cargs.style |= args.isRadio ? BS_AUTORADIOBUTTON : BS_AUTOCHECKBOX;
    if (args.isGroupStart) {
        cargs.style |= WS_GROUP;
    }

    ControlBase::CreateControl(cargs);
    if (!hwnd) {
        return nullptr;
    }
    SetButtonState(hwnd, args.initialState);
    // inert outside the Windows 11 look
    InstallWinUICheckboxPaint(hwnd);
    SizeToIdealSize(this);
    return hwnd;
}

// A checkbox draws its label on the parent's background, which by default is
// the gray button face. Answer the reflected WM_CTLCOLORSTATIC with our own
// colors so the control blends into a themed (or plain white) parent.
void Checkbox::OnMessageReflect(ControlBase::MessageReflectEvent* ev) {
    if (ev->msg == WM_CTLCOLORSTATIC || ev->msg == WM_CTLCOLORBTN) {
        HDC hdc = (HDC)ev->wparam;
        if (!IsSpecialColor(textColor)) {
            SetTextColor(hdc, textColor);
        }
        if (!IsSpecialColor(bgColor)) {
            SetBkColor(hdc, bgColor);
        }
        auto* br = BackgroundBrush();
        ev->result = (LRESULT)br;
    }
}

void Checkbox::OnCommand(ControlBase::CommandEvent* ev) {
    auto code = HIWORD(ev->wparam);
    if (code == BN_CLICKED && onStateChanged.IsValid()) {
        onStateChanged.Call();
        ev->didHandle = true;
    }
}

Size Checkbox::GetIdealSize() {
    Size res = ButtonGetIdealSize(hwnd);
    if (!hwnd || !CheckboxPaintsWinUI(hwnd)) {
        return res;
    }
    int dpi = DpiGetForHwnd(hwnd);
    int boxDx = DpiScaleByDpi(dpi, kWinUICheckBoxDx);
    TempWStr text = HwndGetTextWTemp(hwnd);
    int n = len(text);
    int textDx = 0;
    int textDy = 0;
    if (n > 0) {
        HDC hdc = GetDC(hwnd);
        if (hdc) {
            HFONT font = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
            HGDIOBJ old = font ? SelectObject(hdc, font) : nullptr;
            RECT tr{};
            DrawTextW(hdc, text.s, n, &tr, DT_SINGLELINE | DT_CALCRECT);
            textDx = tr.right - tr.left;
            textDy = tr.bottom - tr.top;
            if (old) {
                SelectObject(hdc, old);
            }
            ReleaseDC(hwnd, hdc);
        }
    }
    // room for the focus visual after the label
    res.dx = boxDx + DpiScaleByDpi(dpi, kWinUICheckBoxGap) + textDx + DpiScaleByDpi(dpi, 4);
    res.dy = std::max(res.dy, std::max(boxDx, textDy) + DpiScaleByDpi(dpi, 4));
    return res;
}

void Checkbox::SetState(State newState) {
    ReportIf(!hwnd);
    SetButtonState(hwnd, newState);
}

Checkbox::State Checkbox::GetState() const {
    return GetButtonState(hwnd);
}

void Checkbox::SetIsChecked(bool isChecked) {
    ReportIf(!hwnd);
    Checkbox::State newState = isChecked ? Checkbox::State::Checked : Checkbox::State::Unchecked;
    SetButtonState(hwnd, newState);
}

bool Checkbox::IsChecked() const {
    ReportIf(!hwnd);
    auto state = GetState();
    return state == Checkbox::State::Checked;
}
