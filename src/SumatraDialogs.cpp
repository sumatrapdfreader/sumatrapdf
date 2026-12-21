/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"

#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "resource.h"
#include "Translations.h"
#include "Theme.h"
#include "DarkMode.h"
#include "base/Pixmap.h"
#include "EngineBase.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"

// http://msdn.microsoft.com/en-us/library/ms645398(v=VS.85).aspx
#pragma pack(push, 1)
struct DLGTEMPLATEEX {
    WORD dlgVer;    // 0x0001
    WORD signature; // 0xFFFF
    DWORD helpID;
    DWORD exStyle;
    DWORD style;
    WORD cDlgItems;
    short x, y, cx, cy;
    /*
    sz_Or_Ord menu;
    sz_Or_Ord windowClass;
    WCHAR     title[titleLen];
    WORD      pointsize;
    WORD      weight;
    BYTE      italic;
    BYTE      charset;
    WCHAR     typeface[stringLen];
    */
};
#pragma pack(pop)

// allocated in arena, or with malloc() if arena is nullptr
static DLGTEMPLATE* DupTemplate(int dlgId, Arena* arena = nullptr) {
    HRSRC dialogRC = FindResourceW(nullptr, MAKEINTRESOURCE(dlgId), RT_DIALOG);
    ReportIf(!dialogRC);
    HGLOBAL dlgTemplate = LoadResource(nullptr, dialogRC);
    ReportIf(!dlgTemplate);
    void* orig = LockResource(dlgTemplate);
    int size = (int)SizeofResource(nullptr, dialogRC);
    ReportIf(size <= 0);
    DLGTEMPLATE* ret = (DLGTEMPLATE*)MemDup(arena, orig, (size_t)size);
    UnlockResource(orig);
    return ret;
}

static bool IsDlgTemplateEx(DLGTEMPLATE* tpl) {
    return tpl->style == MAKELONG(0x0001, 0xFFFF);
}

// gets a dialog template from the resources and sets the RTL flag
// cf. http://www.ureader.com/msg/1484387.aspx
static void SetDlgTemplateRtl(DLGTEMPLATE* tpl) {
    if (IsDlgTemplateEx(tpl)) {
        ((DLGTEMPLATEEX*)tpl)->exStyle |= WS_EX_LAYOUTRTL;
    } else {
        tpl->dwExtendedStyle |= WS_EX_LAYOUTRTL;
    }
}

static DLGTEMPLATE* GetRtLDlgTemplateTemp(int dlgId) {
    DLGTEMPLATE* tpl = DupTemplate(dlgId, GetTempArena());
    SetDlgTemplateRtl(tpl);
    return tpl;
}

void PrintAdvancedInitDlg(HWND hDlg) {
    DarkModeApplyToWindow(hDlg);
    HwndSetDlgItemText(hDlg, IDC_SECTION_PRINT_COMPATIBILITY, Tr("Compatibility"));
}

// the RTL dialog template is allocated in the temp arena so the returned page
// must be used before the temp arena is reset (e.g. inside PrintDlgEx())
void PrintAdvancedSetPage(PROPSHEETPAGE* psp) {
    psp->pszTemplate = MAKEINTRESOURCE(IDD_PROPSHEET_PRINT_ADVANCED);
    if (IsUIRtl()) {
        psp->pResource = GetRtLDlgTemplateTemp(IDD_PROPSHEET_PRINT_ADVANCED);
        psp->dwFlags |= PSP_DLGINDIRECT;
    }
}

// --- the buttons of the redrawn dialogs; here, not in VirtCtrl.cpp, for the
// theme colors (logview links VirtCtrl without Theme) ---

constexpr int kDlgBtnRadius = 4;

VirtButton* NewDlgButton(HWND hwndForDpi, Str text, PlatformFont* font, DlgButtonStyle style, bool isDefault) {
    VirtButton* b = NewThemedButton(hwndForDpi, text, font, isDefault);
    b->SetFlag(vwfPrimaryClickOnly, true);
    int dpi = hwndForDpi ? DpiGetForHwnd(hwndForDpi) : DpiGet();
    b->cornerRadius = DpiScaleByDpi(dpi, kDlgBtnRadius);
    if (style == DlgButtonStyle::Ghost && ThemeIsWin11()) {
        // windows 11 dialogs use standard outlined buttons instead of text-only actions
        style = DlgButtonStyle::Outline;
    }
    SetVirtButtonStyle(b, style);
    return b;
}

constexpr int kDlgBtnDisabledShift = 28;

void SetDlgButtonEnabled(VirtButton* b, DlgButtonStyle style, bool enabled) {
    if (enabled == b->HasFlag(vwfEnabled)) {
        return;
    }
    b->SetFlag(vwfEnabled, enabled);
    if (style == DlgButtonStyle::Filled) {
        Color colBg = ThemeWindowControlBackgroundColor();
        if (!ThemeIsWin11()) {
            // the classic themes: the original colors
            Color colTxt = ThemeWindowTextColor();
            b->SetColor(kColBtnBg, enabled ? colTxt : AccentColor(colBg, kDlgBtnDisabledShift));
            b->SetColor(kColBtnBorder, enabled ? colTxt : kColorTransparent);
        } else if (enabled) {
            // the style's own colors (the accent in the Windows 11 themes)
            SetVirtButtonStyle(b, style);
        } else {
            b->SetColor(kColBtnBg, AccentColor(colBg, kDlgBtnDisabledShift));
            b->SetColor(kColBtnBorder, kColorTransparent);
        }
        b->SetColor(kColBtnTextDisabled, ThemeWindowTextDisabledColor());
    }
    b->Invalidate();
}

PlatformFont* DlgUiFont(int px) {
    return GetUserGuiFont(StrL("Segoe UI"), DpiScale(px));
}

constexpr int kDlgSectionHeaderFontPx = 14;

// section title on a card: semibold in windows 11, muted label otherwise
VirtText* NewDlgSectionHeader(Str s, PlatformFont* font, Color col) {
    if (!ThemeIsWin11()) {
        return NewDlgLabel(s, font, col, kToolDlgRowDy);
    }
    PlatformFont* strong = GetUserGuiFontSemibold(StrL("Segoe UI"), DpiScale(kDlgSectionHeaderFontPx));
    return NewDlgLabel(s, strong, ThemeWindowTextColor(), kToolDlgRowDy);
}

// creates the hidden popup window of a tool dialog, with the app icon and
// the dialog colors; false if the window could not be created
bool CreateToolDialog(WindowBase* w, HWND owner, Str title, PlatformFont* font, Color txt, Color bg) {
    CreateCustomArgs args;
    args.owner = owner;
    args.title = title;
    args.visible = false;
    args.style = WS_POPUPWINDOW | WS_CAPTION;
    args.font = font;
    args.isRtl = IsUIRtl();
    args.bgColor = bg;
    w->CreateCustom(args);
    if (!w->hwnd) {
        return false;
    }
    w->SetColors(txt, bg);
    return true;
}

// sizes the dialog to fit `layout` (at least minDx x minDy), lays it out and
// centers it on `centerOn`
void SizeToLayout(WindowBase* w, ILayout* layout, int minDx, int minDy, HWND centerOn) {
    LayoutAndSizeToContent(layout, minDx, minDy, w->hwnd);
    w->DoLayout();
    HwndCenterDialog(w->hwnd, centerOn);
}

// a label centered in a line `dy` dips high
VirtText* NewDlgLabel(Str s, PlatformFont* font, Color col, int dy, bool prefix) {
    VirtText* t = NewVirtText({.s = s, .font = font, .textColor = col, .isRtl = IsUIRtl(), .prefix = prefix});
    int lineDy = PlatformFontLineHeight(font);
    t->padding.top = std::max(0, (DpiScale(dy) - lineDy) / 2);
    t->padding.bottom = std::max(0, DpiScale(dy) - lineDy - t->padding.top);
    return t;
}

constexpr int kDlgCaptionPadDy = 14;

// muted text over the line it describes, cut with ... when too long
VirtText* NewDlgCaption(Str s, PlatformFont* font, Color col) {
    VirtText* t = NewVirtText({.s = s, .font = font, .textColor = col, .isRtl = IsUIRtl(), .ellipsis = true});
    int padDx = DpiScale(kToolDlgPadDx);
    t->padding = Insets{DpiScale(kDlgCaptionPadDy), padDx, 0, padDx};
    return t;
}

// bare field over a hairline; windows 11 uses framed edits and needs no line
ILayout* NewDlgUnderlined(ILayout* field) {
    if (ThemeIsWin11()) {
        return field;
    }
    auto* box = new VBox();
    box->alignCross = CrossAxisAlign::Stretch;
    box->AddChild(field);
    box->AddChild(new VirtLine());
    return box;
}

// controls side by side, centered, the dialogs' gap apart
HBox* NewDlgRow() {
    auto* row = new HBox();
    row->alignCross = CrossAxisAlign::CrossCenter;
    row->rtl = IsUIRtl();
    row->gap = DpiScale(kToolDlgGapDx);
    return row;
}

// `extra` (a quiet button) at the left, Cancel and the one filled action at
// the right
ILayout* NewDlgFooter(VirtButton* cancel, VirtButton* ok, VirtButton* extra) {
    HBox* row = NewDlgRow();
    if (extra) {
        row->AddChild(extra);
    }
    row->AddChild(new Spacer(0, 0), 1);
    if (cancel) {
        row->AddChild(cancel);
    }
    row->AddChild(ok);
    auto* box = new VBox();
    box->alignCross = CrossAxisAlign::Stretch;
    box->AddChild(new Padding(row, DpiScaledInsets(kToolDlgFootPadDy, kToolDlgPadDx)));
    return box;
}

constexpr int kDlgListRowDy = 24;
// the rows' text lines up with the dialog's fields
constexpr int kDlgListInsetDx = 8;
constexpr int kDlgListRadius = 4;
constexpr int kDlgListSelShift = 28;

static void DrawDlgListItemEx(VirtListBox* lb, Gfx* gfx, Rect rc, bool selected, bool hovered, bool pressed, Str text,
                              Str meta) {
    Color colBg = lb->GetColor(kColListBg);
    gfx->FillRect(rc, colBg);
    bool isRtl = IsUIRtl();
    bool win11 = ThemeIsWin11();
    int rad = DpiScaleByDpi(lb->dpi, kDlgListRadius);
    int insetY = std::max(1, DpiScaleByDpi(lb->dpi, 2));
    if (selected) {
        if (win11) {
            Rect sel = {rc.x, rc.y + insetY, rc.dx, rc.dy - (2 * insetY)};
            if (!sel.IsEmpty()) {
                Color selCol =
                    pressed ? Win11ListPressedColor(colBg)
                            : (hovered ? Win11ListSelectedHoverColor(colBg) : Win11ListSelectionColor(colBg, true));
                gfx->FillRoundedRect(sel, rad, selCol);
                // keep accent pill visible even while a filter box has focus
                lb->PaintListAccentPill(gfx, sel, isRtl, true);
            }
        } else {
            gfx->FillRoundedRect(rc, rad, AccentColor(colBg, kDlgListSelShift));
        }
    } else if (win11 && (hovered || pressed)) {
        Rect hr = {rc.x, rc.y + insetY, rc.dx, rc.dy - (2 * insetY)};
        if (!hr.IsEmpty()) {
            Color hov = pressed ? Win11ListPressedColor(colBg) : Win11ListHoverColor(colBg);
            gfx->FillRoundedRect(hr, rad, hov);
        }
    }
    int inset = DpiScaleByDpi(lb->dpi, win11 ? 12 : kDlgListInsetDx);
    Rect rcText{rc.x + inset, rc.y, rc.dx - (2 * inset), rc.dy};
    if (len(meta) > 0) {
        u32 fmtMeta = gfxTextVCenter | (isRtl ? (gfxTextLeft | gfxTextRtl) : gfxTextRight);
        gfx->DrawText(meta, rcText, fmtMeta, lb->font, ThemeWindowDarkerTextColor());
        int metaDx = gfx->MeasureText(meta, lb->font).dx + DpiScaleByDpi(lb->dpi, kToolDlgGapDx);
        rcText.dx -= metaDx;
        if (isRtl) {
            rcText.x += metaDx;
        }
    }
    u32 fmt = gfxTextEllipsis | gfxTextVCenter;
    fmt |= isRtl ? (gfxTextRight | gfxTextRtl) : gfxTextLeft;
    gfx->DrawText(text, rcText, fmt, lb->font, lb->GetColor(kColListText));
}

// a row of a dialog's list: its text, on a rounded selection, and `meta`
// muted at the other end
void DrawDlgListItem(VirtListBox* lb, Gfx* gfx, Rect rc, bool selected, Str text, Str meta) {
    DrawDlgListItemEx(lb, gfx, rc, selected, false, false, text, meta);
}

static void DrawDlgListRow(VirtListBox::DrawItemEvent* ev) {
    VirtListBox* lb = ev->listBox;
    DrawDlgListItemEx(lb, ev->gfx, ev->itemRect, ev->selected, ev->hovered, ev->pressed, lb->model->Item(ev->itemIndex),
                      {});
}

// a list on the dialog's background, its rows drawn by DrawDlgListRow
VirtListBox* NewDlgList(int dpi, PlatformFont* font) {
    auto* lb = new VirtListBox();
    lb->dpi = dpi;
    lb->font = font;
    lb->itemDy = DpiScaleByDpi(dpi, kDlgListRowDy);
    lb->showFocusRing = false;
    SetDlgListColors(lb);
    lb->onDrawItem = MkFunc1Void<VirtListBox::DrawItemEvent*>(DrawDlgListRow);
    return lb;
}

void SetDlgListColors(VirtListBox* lb) {
    lb->SetColor(kColListText, ThemeWindowTextColor());
    lb->SetColor(kColListBg, ThemeWindowControlBackgroundColor());
}

// the list under a hairline, its rows' text in line with the fields
ILayout* NewDlgListBox(VirtListBox* lb) {
    return new Padding(lb, DpiScaledInsets(kToolDlgFilesPadDy, kToolDlgPadDx - kDlgListInsetDx));
}

// windows 11 edit dimensions (28 DIPs high so 30-DIP dialog rows stay separated)
constexpr int kDlgEditWin11Dy = 28;
constexpr int kDlgEditWin11MarginDx = 8;

Edit* NewDlgEditWithArgs(const DlgEditArgs& a) {
    Edit::CreateArgs args;
    args.parent = a.parent;
    args.font = a.font;
    args.text = a.text;
    args.cueText = a.cueText;
    args.idealWidthChars = a.idealWidthChars;
    args.idealSizeLines = a.idealSizeLines;
    args.withBorder = a.withBorder;
    args.isMultiLine = a.isMultiLine;
    args.isPassword = a.isPassword;
    args.numbersOnly = a.numbersOnly;
    args.selectAllOnFocus = a.selectAllOnFocus;
    args.isRtl = a.isRtl;

    bool win11 = ThemeIsWin11();
    if (win11) {
        args.withBorder = true;
        args.centerTextVert = !args.isMultiLine;
        int m = DpiScale(kDlgEditWin11MarginDx);
        args.marginLeft = m;
        args.marginRight = m;
    }
    auto* e = new Edit();
    e->SetColors(ThemeWindowTextColor(), ThemeWindowControlBackgroundColor());
    if (win11) {
        e->winuiFill = true;
        if (!args.isMultiLine && args.idealSizeLines <= 1) {
            // GetIdealSize() adds 8 for the frame
            e->idealDy = DpiScale(kDlgEditWin11Dy - 8);
        }
    }
    e->Create(args);
    return e;
}

Edit* NewDlgEditEx(HWND parent, PlatformFont* font, Str text, int idealChars, bool isPassword, bool selectAllOnFocus) {
    DlgEditArgs args;
    args.parent = parent;
    args.font = font;
    args.isRtl = IsUIRtl();
    args.text = text;
    args.idealWidthChars = idealChars;
    args.isPassword = isPassword;
    args.selectAllOnFocus = selectAllOnFocus;
    return NewDlgEditWithArgs(args);
}

Edit* NewDlgEdit(HWND parent, PlatformFont* font, Str text, int idealChars) {
    return NewDlgEditEx(parent, font, text, idealChars, false, false);
}

Edit* NewDlgSearchEdit(HWND parent, PlatformFont* font, Str cueText) {
    DlgEditArgs args;
    args.parent = parent;
    args.cueText = cueText;
    args.font = font;
    args.isRtl = IsUIRtl();
    return NewDlgEditWithArgs(args);
}

static Checkbox* NewDlgCheckboxOrRadio(HWND parent, Str text, PlatformFont* font, bool checked, bool isRadio,
                                       bool groupStart) {
    Checkbox::CreateArgs args;
    args.parent = parent;
    args.text = text;
    args.font = font;
    args.isRtl = IsUIRtl();
    args.isRadio = isRadio;
    args.isGroupStart = groupStart;
    args.initialState = checked ? Checkbox::State::Checked : Checkbox::State::Unchecked;
    auto* c = new Checkbox();
    c->Create(args);
    c->SetColors(ThemeWindowTextColor(), ThemeWindowControlBackgroundColor());
    return c;
}

Checkbox* NewDlgCheckbox(HWND parent, Str text, PlatformFont* font, bool checked) {
    return NewDlgCheckboxOrRadio(parent, text, font, checked, false, false);
}

// groupStart: the first radio of its group
Checkbox* NewDlgRadio(HWND parent, Str text, PlatformFont* font, bool checked, bool groupStart) {
    return NewDlgCheckboxOrRadio(parent, text, font, checked, true, groupStart);
}

// a row of the dialog's controls, as tall as a row of a list
HBox* NewDlgFieldRow() {
    HBox* row = NewDlgRow();
    row->minDy = DpiScale(kToolDlgRowDy);
    return row;
}

// windows 11 section card geometry (in DIPs)
constexpr int kDlgCardRadius = 4;
constexpr int kDlgCardGapDy = 12;
constexpr int kDlgCardPadDx = 16;
constexpr int kDlgCardPadDy = 12;

// a section on a card. A collapsed layout leaves the virtual controls in it
// alone, so the card follows the section's visibility itself
struct DlgCardSection : Padding {
    VirtCard* card = nullptr;

    DlgCardSection(ILayout* child, const Insets& insets) : Padding(child, insets) {}
    void SetVisibility(Visibility v) override {
        Padding::SetVisibility(v);
        if (card) {
            card->SetVisibility(v);
        }
    }
};

// a card around `content`, `padDy` x `padDx` DIPs inside it
static ILayout* NewDlgCard(ILayout* content, int padDy, int padDx) {
    auto* card = new VirtCard();
    card->radius = kDlgCardRadius;
    auto* stack = new Overlay();
    // painted first, under the content
    stack->AddChild(card);
    stack->AddChild(new Padding(content, DpiScaledInsets(padDy, padDx)));
    auto* section = new DlgCardSection(stack, DpiScaledInsets(kDlgCardGapDy, kToolDlgPadDx, 0, kToolDlgPadDx));
    section->card = card;
    return section;
}

// the controls between two hairlines, padded as the tool dialogs pad them; a
// card in the Windows 11 themes
ILayout* NewDlgSection(ILayout* content) {
    if (!ThemeIsWin11()) {
        return new Padding(content, DpiScaledInsets(kToolDlgFilesPadDy, kToolDlgPadDx));
    }
    return NewDlgCard(content, kDlgCardPadDy, kDlgCardPadDx);
}

// the room NewDlgSection() takes around its content, both sides added up
Size DlgSectionExtraSize() {
    if (!ThemeIsWin11()) {
        return {DpiScale(2 * kToolDlgPadDx), DpiScale(2 * kToolDlgFilesPadDy)};
    }
    // NewDlgCard(): the gap above the card, then the card's own padding
    return {DpiScale(2 * (kToolDlgPadDx + kDlgCardPadDx)), DpiScale(kDlgCardGapDy + (2 * kDlgCardPadDy))};
}

constexpr int kDlgListCardPad = 4;

// a list on a card of its own in the Windows 11 themes (its rows on the
// card's fill), as NewDlgListBox() elsewhere
ILayout* NewDlgListSection(VirtListBox* lb) {
    if (!ThemeIsWin11()) {
        return NewDlgListBox(lb);
    }
    lb->SetColor(kColListBg, DlgSectionBgColor());
    return NewDlgCard(lb, kDlgListCardPad, kDlgListCardPad);
}

// the hairline between two sections; the Windows 11 cards have a gap instead
VirtLine* NewDlgSectionLine() {
    auto* line = new VirtLine();
    if (ThemeIsWin11()) {
        line->thickness = 0;
    }
    return line;
}

// what the controls of a section sit on: the card's fill in the Windows 11
// themes, the dialog's background otherwise
Color DlgSectionBgColor() {
    Color bg = ThemeWindowControlBackgroundColor();
    return ThemeIsWin11() ? VirtCardFillColor(bg) : bg;
}

// the labels as wide as the widest, so the fields after them line up
void AlignDlgLabels(const Vec<VirtText*>& labels) {
    int dx = 0;
    for (VirtText* t : labels) {
        dx = std::max(dx, t->GetIdealSize().dx);
    }
    for (VirtText* t : labels) {
        t->padding.right += dx - t->GetIdealSize().dx;
    }
}
