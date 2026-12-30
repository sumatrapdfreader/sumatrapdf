/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Pixmap.h"
#include "base/GuessFileType.h"
#include "base/Win.h"
#include "base/UITask.h"
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"
#include "gui/VirtHost.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "SumatraDialogs.h"
#include "SvgIcons.h"
#include "Translations.h"
#include "DarkMode.h"
#include "DocumentProperties.h"
#include "SidebarPanel.h"
#include "AppHelpersCommon.h"
#include "shared/PdfToolsCommon.h"
#include "SignatureUICommon.h"
#include "SignatureUI.h"

static Pixmap* VerdictPixmap(SigVerdict v, int dx) {
    return GetCachedPixmapForSvg(Str(SigVerdictIcon(v)), dx, dx, SigVerdictColor(v));
}

// the current tab's signatures were checked: the list, the panel and the bar follow
void OnTabSignaturesChecked(MainWindow* win) {
    UpdateSignaturesCtrl(win);
    ApplySidebarPanels(win);
    SigBarUpdate(win);
    ScheduleUiUpdate(win, kUiForceRelayout | kUiRelayout);
    ScheduleRepaint(win, 0);
}

//--- the sidebar view

struct SigRowsModel : ListBoxModel {
    MainWindow* win = nullptr;

    int ItemsCount() override {
        PdfSigResult* res = CurrentSignatures(win);
        return res ? len(res->entries) : 0;
    }
    Str Item(int i) override {
        PdfSigResult* res = CurrentSignatures(win);
        return res ? res->entries[i]->signer : Str();
    }
};

struct SignaturesCtrl : VirtListBox {
    MainWindow* win = nullptr;
    SigRowsModel* rows = nullptr;

    void DrawRow(DrawItemEvent* ev);
    void OnSelected();
    void OnOpen(Point);
};

void SignaturesCtrl::DrawRow(DrawItemEvent* ev) {
    PdfSigResult* res = CurrentSignatures(win);
    if (!res || ev->itemIndex < 0 || ev->itemIndex >= len(res->entries)) {
        return;
    }
    const PdfSigEntry* e = res->entries[ev->itemIndex];
    Gfx* gfx = ev->gfx;
    Rect r = ev->itemRect;
    if (ev->selected) {
        gfx->FillRect(r, GetColor(kColListSel));
    }
    int pad = DpiScaleByDpi(dpi, kSigRowPadDx);
    int iconDx = DpiScaleByDpi(dpi, kSigRowIconDx);
    r.SubLR(pad, pad);
    Rect rcIcon = TakeColumn(r, iconDx, pad, !isRtl);
    rcIcon.y += (rcIcon.dy - iconDx) / 2;
    rcIcon.dy = iconDx;
    gfx->DrawPixmap(VerdictPixmap(e->verdict, iconDx), rcIcon);

    Rect rcText = {r.x, r.y, r.dx, r.dy / 2};
    Rect rcStatus = {r.x, r.y + (r.dy / 2), r.dx, r.dy / 2};
    Color col = GetColor(kColListText);
    u32 flags = gfxTextEllipsis | gfxTextVCenter | (isRtl ? gfxTextRight | gfxTextRtl : gfxTextLeft);
    gfx->DrawText(len(e->signer) > 0 ? e->signer : Tr("Unknown signer"), rcText, flags, font, col);
    gfx->DrawText(Tr(e->status), rcStatus, flags, font, AccentColor(col, 40));
}

void SignaturesCtrl::OnSelected() {
    PdfSigResult* res = CurrentSignatures(win);
    int i = GetCurrentSelection();
    if (res && i >= 0 && i < len(res->entries)) {
        GoToSignature(win, res->entries[i]);
    }
}

void SignaturesCtrl::OnOpen(Point) {
    int i = GetCurrentSelection();
    if (i >= 0) {
        ShowSignatureDialog(win, i);
    }
}

void CreateSignaturesCtrl(MainWindow* win) {
    auto* c = new SignaturesCtrl();
    c->SetRtl(IsUIRtl());
    c->win = win;
    c->rows = new SigRowsModel();
    c->rows->win = win;
    c->SetModel(c->rows);
    c->onDrawItem = MkMethod1<SignaturesCtrl, VirtListBox::DrawItemEvent*, &SignaturesCtrl::DrawRow>(c);
    c->onSelectionChanged = MkMethod0<SignaturesCtrl, &SignaturesCtrl::OnSelected>(c);
    c->onDoubleClick = MkMethod1<SignaturesCtrl, Point, &SignaturesCtrl::OnOpen>(c);
    c->SetIsVisible(false);
    win->signaturesCtrl = c;
    SignaturesCtrlColorsAndDpi(win, DpiGetForHwnd(win->hwndFrame));
}

VirtCtrl* SignaturesView(MainWindow* win) {
    return win->signaturesCtrl;
}

void DeleteSignaturesCtrl(MainWindow* win) {
    delete win->signaturesCtrl;
    win->signaturesCtrl = nullptr;
}

void SignaturesCtrlColorsAndDpi(MainWindow* win, int dpi) {
    SignaturesCtrl* c = win->signaturesCtrl;
    if (!c) {
        return;
    }
    c->font = GetAppFont();
    c->dpi = dpi;
    c->itemDy = DpiScaleByDpi(dpi, kSigRowDy);
    c->SetColor(kColListText, ThemeWindowTextColor());
    c->SetColor(kColListBg, ThemeControlBackgroundColor());
    c->Invalidate();
}

// the list follows the current tab
void UpdateSignaturesCtrl(MainWindow* win) {
    SignaturesCtrl* c = win->signaturesCtrl;
    if (!c) {
        return;
    }
    c->SetCurrentSelection(-1);
    c->SetModel(c->rows);
    c->Invalidate();
}

// beside an icon, so without the dialog caption's insets
static VirtText* NewSigCaption(Str s, PlatformFont* font, Color col) {
    VirtText* t = NewDlgCaption(s, font, col);
    t->padding = Insets{};
    return t;
}

//--- the bar over the document

// a host per window; the tree is rebuilt whenever what it says changes
struct SigBar {
    VirtHost* host = nullptr;
    const char* builtMsg = nullptr;
    int builtDpi = 0;
    Color builtBg = 0;
    Color builtText = 0;
    bool builtRtl = false;
};

static void OnSigBarClose(MainWindow* win) {
    if (!IsMainWindowValid(win)) {
        return;
    }
    if (PdfSigResult* res = CurrentSignatures(win)) {
        res->barDismissed = true;
    }
    ScheduleUiUpdate(win, kUiForceRelayout | kUiRelayout);
}

static void OnSigBarPanel(MainWindow* win) {
    if (IsMainWindowValid(win)) {
        ShowSidebarView(win, SidebarView::Signatures);
    }
}

// posted: both change what the bar's tree holds, and a click comes from inside it
static void OnSigBarCloseClick(MainWindow* win, VirtMouseEvent*) {
    PostForWindow(win, OnSigBarClose, "SigBarClose");
}

static void OnSigBarPanelClick(MainWindow* win, VirtMouseEvent*) {
    PostForWindow(win, OnSigBarPanel, "SigBarPanel");
}

int SigBarDy(MainWindow* win) {
    return DpiScaleByDpi(DpiGetForHwnd(win->hwndFrame), kSigBarDy);
}

HWND SigBarEnsure(MainWindow* win) {
    if (win->sigBar) {
        return win->sigBar->host->native;
    }
    VirtHost::CreateArgs args;
    args.parent = win->hwndFrame;
    args.className = WStrL(L"SumatraSigBarHost");
    args.initialSize = {100, SigBarDy(win)};
    args.bgColor = ThemeControlBackgroundColor();
    args.isRtl = IsUIRtl();
    args.visible = false;
    args.noActivate = true;
    args.clipSiblings = true;
    args.userData = win;
    VirtHost* host = VirtHost::Create(args);
    if (!host) {
        return nullptr;
    }
    win->sigBar = new SigBar();
    win->sigBar->host = host;
    SigBarUpdate(win);
    return host->native;
}

void SigBarSetVisible(MainWindow* win, bool visible) {
    if (win->sigBar) {
        win->sigBar->host->Show(visible);
    }
}

void DeleteSigBar(MainWindow* win) {
    if (win->sigBar) {
        delete win->sigBar->host;
        delete win->sigBar;
        win->sigBar = nullptr;
    }
}

void SigBarUpdate(MainWindow* win) {
    PdfSigResult* res = CurrentSignatures(win);
    if (!win->sigBar || !res) {
        return;
    }
    VirtHost* host = win->sigBar->host;
    HWND hwnd = host->native;
    int dpi = DpiGetForHwnd(win->hwndFrame);
    SigVerdict verdict = OverallSigVerdict(res->sum);
    Color bg, txt;
    SigBarColors(verdict, &bg, &txt);
    Str msg = OverallSigMessage(res->sum);
    SigBar* bar = win->sigBar;
    bool isRtl = IsUIRtl();
    if (bar->builtMsg == msg.s && bar->builtDpi == dpi && bar->builtBg == bg && bar->builtText == txt &&
        bar->builtRtl == isRtl) {
        return;
    }
    bar->builtMsg = msg.s;
    bar->builtDpi = dpi;
    bar->builtBg = bg;
    bar->builtText = txt;
    bar->builtRtl = isRtl;
    host->bgColor = bg;

    PlatformFont* font = DlgUiFont(kToolDlgTextFontPx);
    int iconDx = DpiScaleByDpi(dpi, kSigBarIconDx);
    int pad = DpiScaleByDpi(dpi, kSigBarPadDx);

    auto* row = new HBox();
    row->alignCross = CrossAxisAlign::CrossCenter;
    row->gap = pad;
    row->rtl = isRtl;
    auto* icon = new VirtIconButton();
    icon->pixmap = VerdictPixmap(verdict, iconDx);
    row->AddChild(icon);
    row->AddChild(NewSigCaption(msg, font, txt), 1);
    VirtButton* panel = NewDlgButton(hwnd, TrD("Signature Panel"), font, DlgButtonStyle::Ghost, false);
    panel->onClick = MkFunc1(OnSigBarPanelClick, win);
    row->AddChild(panel);
    auto* close = new VirtCloseButton();
    int closeDx = DpiScaleByDpi(dpi, kSigBarIconDx);
    close->idealSize = {closeDx, closeDx};
    close->SetColor(kColCloseCircle, bg);
    close->onClick = MkFunc1(OnSigBarCloseClick, win);
    row->AddChild(close);
    host->SetLayout(new Padding(row, Insets{0, pad, 0, pad}));
    host->Invalidate();
}

//--- the Signature Properties dialog

struct SignatureWnd : WindowBase {
    MainWindow* win = nullptr;
    Str certDer;
    Edit* edit = nullptr;

    ~SignatureWnd() override { str::Free(certDer); }
    bool Create(MainWindow*, const PdfSigEntry*);
    void OnShowCert(VirtMouseEvent*);
    void OnCloseClick(VirtMouseEvent*);
};

static SignatureWnd* gSignatureWnd = nullptr;

static void ScheduleSignatureDelete() {
    if (gSignatureWnd) {
        gSignatureWnd->ScheduleDelete();
    }
}

static void OnSignatureWndClose(WindowBase::CloseEvent*) {
    ScheduleSignatureDelete();
}

static void OnSignatureWndDestroy(WindowBase::DestroyEvent*) {
    ScheduleSignatureDelete();
}

// a replaced dialog is deleted later, when the global points at its successor
static void ClearSignatureWnd(SignatureWnd* wnd) {
    if (gSignatureWnd == wnd) {
        gSignatureWnd = nullptr;
    }
}

void SignatureWnd::OnShowCert(VirtMouseEvent*) {
    ViewCertDer(hwnd, certDer);
}

void SignatureWnd::OnCloseClick(VirtMouseEvent*) {
    ScheduleDelete();
}

bool SignatureWnd::Create(MainWindow* w, const PdfSigEntry* e) {
    win = w;
    certDer = str::Dup(e->certDer);
    Color colTxt = ThemeWindowTextColor();
    Color colBg = ThemeWindowControlBackgroundColor();
    PlatformFont* fontText = DlgUiFont(kToolDlgTextFontPx);
    SetFont(fontText);
    bool isRtl = IsUIRtl();
    if (!CreateToolDialog(this, win->hwndFrame, TrD("Signature Properties"), fontText, colTxt, colBg)) {
        return false;
    }

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    vbox->gap = DpiScale(6);

    // the verdict first, in its color
    auto* head = new HBox();
    head->alignCross = CrossAxisAlign::CrossCenter;
    head->gap = DpiScale(kSigBarPadDx);
    head->rtl = isRtl;
    auto* icon = new VirtIconButton();
    icon->pixmap = VerdictPixmap(e->verdict, DpiScale(kSigBarIconDx + 6));
    head->AddChild(icon);
    head->AddChild(NewSigCaption(Tr(e->status), DlgUiFont(kSigStatusFontPx), SigVerdictColor(e->verdict)), 1);
    vbox->AddChild(new Padding(head, DpiScaledInsets(12, kToolDlgPadDx, 0, kToolDlgPadDx)));

    Edit::CreateArgs editArgs;
    editArgs.parent = hwnd;
    editArgs.font = fontText;
    editArgs.isMultiLine = true;
    editArgs.isRtl = isRtl;
    edit = new Edit();
    edit->SetColors(colTxt, colBg);
    edit->Create(editArgs);
    SendMessageW(edit->hwnd, EM_SETREADONLY, TRUE, 0);
    edit->SetText(SignatureDialogTextTemp(e, StrL("\r\n")));
    vbox->AddChild(new Padding(edit, DpiScaledInsets(6, kToolDlgPadDx, 6, kToolDlgPadDx)), 1);

    VirtButton* cert = nullptr;
    if (len(certDer) > 0) {
        cert = NewDlgButton(hwnd, TrD("Show Signer's Certificate..."), fontText, DlgButtonStyle::Outline, false);
        cert->onClick = MkMethod1<SignatureWnd, VirtMouseEvent*, &SignatureWnd::OnShowCert>(this);
    }
    VirtButton* close = NewDlgButton(hwnd, TrD("Close"), fontText, DlgButtonStyle::Filled, true);
    close->onClick = MkMethod1<SignatureWnd, VirtMouseEvent*, &SignatureWnd::OnCloseClick>(this);
    vbox->AddChild(NewDlgFooter(nullptr, close, cert));
    layout = vbox;

    SizeToLayout(this, layout, DpiScale(kSigDialogDx), DpiScale(kSigDialogDy), win->hwndFrame);
    UpdateTheme();
    SetIsVisible(true);
    return true;
}

// not modal: it's useful next to the document it's about
void ShowSignatureDialog(MainWindow* win, int entryIdx) {
    PdfSigResult* res = CurrentSignatures(win);
    if (!res || entryIdx < 0 || entryIdx >= len(res->entries)) {
        return;
    }
    if (gSignatureWnd) {
        gSignatureWnd->ScheduleDelete();
        gSignatureWnd = nullptr;
    }
    auto* wnd = new SignatureWnd();
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0<SignatureWnd>(ClearSignatureWnd, wnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnSignatureWndClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnSignatureWndDestroy);
    gSignatureWnd = wnd;
    if (!wnd->Create(win, res->entries[entryIdx])) {
        gSignatureWnd = nullptr;
        delete wnd;
    }
}

//--- the mark on a visible signature

// a visible signature looks signed whatever its state: this says what it is
void PaintSignatureMarks(MainWindow* win, Gfx* gfx) {
    PdfSigResult* res = CurrentSignatures(win);
    DisplayModel* dm = SignatureMarkModel(win);
    if (!res || !dm) {
        return;
    }
    int dpi = DpiGetForHwnd(win->hwndCanvas);
    PlatformFont* font = GetUserGuiFont(StrL("Segoe UI"), DpiScaleByDpi(dpi, kSigMarkFontPx));
    for (int i = 0; i < len(res->entries); i++) {
        const PdfSigEntry* e = res->entries[i];
        Rect r = SignatureScreenRect(dm, e);
        if (r.IsEmpty()) {
            continue;
        }
        Str label = SignatureMarkLabel(e);
        SignatureMark mark =
            LayoutSignatureMark(r, (float)dpi / 96, gfx->MeasureText(label, font), i == res->hoveredMark);
        Color col = SigVerdictColor(e->verdict);
        bool expanded = !mark.badge.IsEmpty();
        if (expanded) {
            gfx->FillRoundedRect(mark.badge, mark.radius, kColWhite, col);
            u32 flags = gfxTextSingleLine | gfxTextVCenter | (trans::IsCurrLangRtl() ? gfxTextRtl : 0);
            gfx->DrawText(label, mark.text, flags, font, MkRgb(0x20, 0x20, 0x20));
        } else {
            gfx->FillEllipse(mark.icon, kColWhite);
        }
        Str svg = Str(SignatureMarkIcon(e->verdict, expanded));
        gfx->DrawPixmap(GetCachedPixmapForSvg(svg, mark.icon.dx, mark.icon.dy, col), mark.icon);
    }
}

bool SigMarksOnSetCursor(MainWindow* win) {
    if (SignatureAtPoint(win, HwndGetCursorPos(win->hwndCanvas)) < 0) {
        return false;
    }
    SetCursorCached(IDC_HAND);
    return true;
}

//--- what a test can see

// action: "panel" presses the bar's button, "close" its ✕, "row <n>" selects a row
TempStr SignatureUiStateTemp(MainWindow* win, Str action) {
    if (str::Eq(action, StrL("panel"))) {
        OnSigBarPanel(win);
    } else if (str::Eq(action, StrL("close"))) {
        OnSigBarClose(win);
    } else if (str::StartsWith(action, StrL("row "))) {
        int i = ParseInt(Str(action.s + 4, len(action) - 4));
        win->signaturesCtrl->SetCurrentSelection(i);
        win->signaturesCtrl->OnSelected();
    } else if (str::StartsWith(action, StrL("open "))) {
        ShowSignatureDialog(win, ParseInt(Str(action.s + 5, len(action) - 5)));
    }
    str::Builder out;
    PdfSigResult* res = CurrentSignatures(win);
    bool barVisible = win->sigBar && win->sigBar->host->IsVisible();
    Str msg = res ? OverallSigMessage(res->sum) : Str();
    out.Append(fmt("bar=%d %s\n", barVisible ? 1 : 0, msg));
    out.Append(fmt("rows=%d\n", win->signaturesCtrl ? win->signaturesCtrl->ItemsCount() : 0));
    bool panelShown = SidebarPanelShowing(win, SidebarView::Signatures) != nullptr;
    out.Append(fmt("panel=%d\n", panelShown ? 1 : 0));
    bool listFocused = win->signaturesCtrl && win->signaturesCtrl->HasFlag(vwfFocused);
    out.Append(fmt("listFocused=%d\n", listFocused ? 1 : 0));
    out.Append(fmt("page=%d\n", win->ctrl ? win->ctrl->CurrentPageNo() : 0));
    Rect mark;
    if (res && win->AsFixed()) {
        for (const PdfSigEntry* e : res->entries) {
            mark = SignatureScreenRect(win->AsFixed(), e);
            if (!mark.IsEmpty()) {
                break;
            }
        }
    }
    out.Append(fmt("mark=%d,%d,%d,%d\n", mark.x, mark.y, mark.dx, mark.dy));
    out.Append(fmt("dialog=%d\n", gSignatureWnd ? 1 : 0));
    if (gSignatureWnd && gSignatureWnd->edit) {
        out.Append(gSignatureWnd->edit->GetTextTemp());
    }
    return ToStrTemp(out);
}
