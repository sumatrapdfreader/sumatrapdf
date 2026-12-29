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
#include "SvgIcons.h"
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

DlgText TrD(Str key) {
    DlgText result(Tr(key));
    result.key = key;
    return result;
}

static void TranslateControls(ILayout* node) {
    if (!node) {
        return;
    }
    if (auto* text = AsVirtText(node); text && text->translationKey) {
        text->SetText(Tr(text->translationKey));
    }
    if (auto* ctrl = node->AsControl(); ctrl && ctrl->translationKey) {
        ctrl->SetText(Tr(ctrl->translationKey));
    }
    for (int i = 0; i < node->LayoutChildCount(); i++) {
        TranslateControls(node->LayoutChildAt(i));
    }
}

static BOOL CALLBACK TranslateDialog(HWND hwnd, LPARAM) {
    auto* w = WindowBaseFromHwnd(hwnd);
    if (!w || !len(w->translationKey)) {
        return TRUE;
    }
    HwndSetText(hwnd, Tr(w->translationKey));
    if (w->layout) {
        DpiScope dpiScope(hwnd);
        WindowSetRtl(w, IsUIRtl());
        TranslateControls(w->layout);
        w->OnLanguageChanged();
        if (w->sizeToContentOnLanguageChange && !IsIconic(hwnd)) {
            // Fixed-size dialogs must still fit longer labels, without recentering.
            Rect rc = HwndClientRect(hwnd);
            LayoutAndSizeToContent(w->layout, rc.dx, rc.dy, hwnd);
            HwndEnsureOnScreen(hwnd);
        }
        w->DoLayout();
    }
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
    return TRUE;
}

// Include ownerless settings windows and dialogs owned by inactive frames.
void RefreshDialogLanguages() {
    EnumThreadWindows(GetCurrentThreadId(), TranslateDialog, 0);
}

constexpr int kDlgBtnRadius = 4;

VirtButton* NewDlgThemedButton(HWND hwndForDpi, DlgText text, PlatformFont* font, bool isDefault) {
    VirtButton* b = NewThemedButton(hwndForDpi, text.text, font, isDefault);
    b->translationKey = text.key;
    return b;
}

VirtButton* NewDlgButton(HWND hwndForDpi, DlgText text, PlatformFont* font, DlgButtonStyle style, bool isDefault) {
    VirtButton* b = NewDlgThemedButton(hwndForDpi, text, font, isDefault);
    b->SetFlag(vwfPrimaryClickOnly, true);
    b->cornerRadius = DpiScale(kDlgBtnRadius);
    SetVirtButtonStyle(b, style);
    return b;
}

void SetDlgButtonIcon(VirtIconButton* button, Str svg, int dpi) {
    int size = RoundUp(DpiScaleByDpi(dpi, 16), 4);
    int pad = DpiScaleByDpi(dpi, 4);
    button->padding = Insets{pad, pad, pad, pad};
    button->pixmap = GetCachedPixmapForSvg(svg, size, size);
    button->pixmapDisabled = GetCachedPixmapForSvg(svg, size, size, ThemeWindowDarkerTextColor());
}

constexpr int kDlgBtnDisabledShift = 28;

void SetDlgButtonEnabled(VirtButton* b, DlgButtonStyle style, bool enabled) {
    if (enabled == b->HasFlag(vwfEnabled)) {
        return;
    }
    b->SetFlag(vwfEnabled, enabled);
    if (style == DlgButtonStyle::Filled) {
        Color colTxt = ThemeWindowTextColor();
        Color colBg = ThemeWindowControlBackgroundColor();
        b->SetColor(kColBtnBg, enabled ? colTxt : AccentColor(colBg, kDlgBtnDisabledShift));
        b->SetColor(kColBtnBorder, enabled ? colTxt : kColorTransparent);
        b->SetColor(kColBtnTextDisabled, ThemeWindowTextDisabledColor());
    }
    b->Invalidate();
}

PlatformFont* DlgUiFont(int px) {
    return GetUserGuiFont(StrL("Segoe UI"), DpiScale(px));
}

// creates the hidden popup window of a tool dialog, with the app icon and
// the dialog colors; false if the window could not be created
bool CreateToolDialog(WindowBase* w, HWND owner, DlgText title, PlatformFont* font, Color txt, Color bg) {
    CreateCustomArgs args;
    args.owner = owner;
    w->translationKey = title.key;
    args.title = title.text;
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
    w->sizeToContentOnLanguageChange = true;
    LayoutAndSizeToContent(layout, minDx, minDy, w->hwnd);
    w->DoLayout();
    HwndCenterDialog(w->hwnd, centerOn);
}

// a label centered in a line `dy` dips high
VirtText* NewDlgLabel(DlgText s, PlatformFont* font, Color col, int dy, bool prefix) {
    VirtText* t = NewVirtText({.s = s.text, .font = font, .textColor = col, .isRtl = IsUIRtl(), .prefix = prefix});
    t->translationKey = s.key;
    int lineDy = PlatformFontLineHeight(font);
    t->padding.top = std::max(0, (DpiScale(dy) - lineDy) / 2);
    t->padding.bottom = std::max(0, DpiScale(dy) - lineDy - t->padding.top);
    return t;
}

constexpr int kDlgCaptionPadDy = 14;

// muted text over the line it describes, cut with ... when too long
VirtText* NewDlgCaption(DlgText s, PlatformFont* font, Color col) {
    VirtText* t = NewVirtText({.s = s.text, .font = font, .textColor = col, .isRtl = IsUIRtl(), .ellipsis = true});
    t->translationKey = s.key;
    int padDx = DpiScale(kToolDlgPadDx);
    t->padding = Insets{DpiScale(kDlgCaptionPadDy), padDx, 0, padDx};
    return t;
}

// a bare field over a hairline, so an empty one still reads as a field
ILayout* NewDlgUnderlined(ILayout* field) {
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

// a row of a dialog's list: its text, on a rounded selection, and `meta`
// muted at the other end
void DrawDlgListItem(VirtListBox* lb, Gfx* gfx, Rect rc, bool selected, Str text, Str meta) {
    Color colBg = lb->GetColor(kColListBg);
    gfx->FillRect(rc, colBg);
    if (selected) {
        gfx->FillRoundedRect(rc, DpiScaleByDpi(lb->dpi, kDlgListRadius), AccentColor(colBg, kDlgListSelShift));
    }
    int inset = DpiScaleByDpi(lb->dpi, kDlgListInsetDx);
    Rect rcText{rc.x + inset, rc.y, rc.dx - (2 * inset), rc.dy};
    bool isRtl = IsUIRtl();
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

static void DrawDlgListRow(VirtListBox::DrawItemEvent* ev) {
    VirtListBox* lb = ev->listBox;
    DrawDlgListItem(lb, ev->gfx, ev->itemRect, ev->selected, lb->model->Item(ev->itemIndex), {});
}

// a list on the dialog's background, its rows drawn by DrawDlgListRow
VirtListBox* NewDlgList(int dpi, PlatformFont* font) {
    auto* lb = new VirtListBox(IsUIRtl());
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

// A field in the dialog's colors. Callers normally add an underline unless framed.
Edit* NewDlgEdit(HWND parent, PlatformFont* font, Str text, int idealChars, bool withFrame) {
    Edit::CreateArgs args;
    args.parent = parent;
    args.font = font;
    args.withFrame = withFrame;
    if (withFrame) {
        args.marginLeft = args.marginRight = DpiScale(2);
    }
    args.isRtl = IsUIRtl();
    args.text = text;
    args.idealWidthChars = idealChars;
    auto* e = new Edit();
    e->SetColors(ThemeWindowTextColor(), ThemeWindowControlBackgroundColor());
    e->Create(args);
    return e;
}

static Checkbox* NewDlgCheckboxOrRadio(HWND parent, DlgText text, PlatformFont* font, bool checked, bool isRadio,
                                       bool groupStart) {
    Checkbox::CreateArgs args;
    args.parent = parent;
    args.text = text.text;
    args.font = font;
    args.isRtl = IsUIRtl();
    args.isRadio = isRadio;
    args.isGroupStart = groupStart;
    args.initialState = checked ? Checkbox::State::Checked : Checkbox::State::Unchecked;
    auto* c = new Checkbox();
    c->translationKey = text.key;
    c->Create(args);
    c->SetColors(ThemeWindowTextColor(), ThemeWindowControlBackgroundColor());
    return c;
}

Checkbox* NewDlgCheckbox(HWND parent, DlgText text, PlatformFont* font, bool checked) {
    return NewDlgCheckboxOrRadio(parent, text, font, checked, false, false);
}

// groupStart: the first radio of its group
Checkbox* NewDlgRadio(HWND parent, DlgText text, PlatformFont* font, bool checked, bool groupStart) {
    return NewDlgCheckboxOrRadio(parent, text, font, checked, true, groupStart);
}

// a row of the dialog's controls, as tall as a row of a list
HBox* NewDlgFieldRow() {
    HBox* row = NewDlgRow();
    row->minDy = DpiScale(kToolDlgRowDy);
    return row;
}

// the controls between two hairlines, padded as the tool dialogs pad them
ILayout* NewDlgSection(ILayout* content) {
    return new Padding(content, DpiScaledInsets(kToolDlgFilesPadDy, kToolDlgPadDx));
}

// the labels as wide as the widest, so the fields after them line up
void AlignDlgLabels(const Vec<VirtText*>& labels) {
    int dx = 0;
    for (VirtText* t : labels) {
        dx = std::max(dx, t->GetIdealSize().dx);
    }
    for (VirtText* t : labels) {
        t->PadEnd(dx - t->GetIdealSize().dx);
    }
}
