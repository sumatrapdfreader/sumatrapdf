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
    bool win11 = ThemeIsWin11();
    Color baseBg = GetColor(kColListBg);
    if (ev->selected) {
        Color sel = GetColor(kColListSel);
        if (win11) {
            sel = (ev->pressed || ev->hovered) ? Win11ListPressedColor(baseBg)
                                               : Win11ListSelectionColor(baseBg, HasFlag(vwfFocused));
        }
        ev->listBox->PaintListSelection(gfx, r, sel);
    } else if (win11 && (ev->hovered || ev->pressed)) {
        Color hov = ev->pressed ? Win11ListPressedColor(baseBg) : Win11ListHoverColor(baseBg);
        ev->listBox->PaintListHover(gfx, r, hov);
    }
    int pad = DpiScaleByDpi(dpi, win11 ? 12 : kSigRowPadDx);
    int iconDx = DpiScaleByDpi(dpi, kSigRowIconDx);
    Rect rcIcon = {r.x + pad, r.y + ((r.dy - iconDx) / 2), iconDx, iconDx};
    gfx->DrawPixmap(VerdictPixmap(e->verdict, iconDx), rcIcon);

    int textX = rcIcon.Right() + pad;
    Rect rcText = {textX, r.y, r.Right() - pad - textX, r.dy / 2};
    Rect rcStatus = {textX, r.y + (r.dy / 2), rcText.dx, r.dy / 2};
    Color col = GetColor(kColListText);
    gfx->DrawText(len(e->signer) > 0 ? e->signer : Tr("Unknown signer"), rcText, gfxTextEllipsis | gfxTextVCenter, font,
                  col);
    Color subCol = ThemeIsWin11() ? ThemeWindowDarkerTextColor() : AccentColor(col, 40);
    gfx->DrawText(SigStatusForDisplay(e->status), rcStatus, gfxTextEllipsis | gfxTextVCenter, font, subCol);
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
    c->font = GetAppFontForDpi(dpi);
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
struct InfoBarIconData;

struct SigBar {
    VirtHost* host = nullptr;
    // what the Windows 11 InfoBar's icon paints; owned
    InfoBarIconData* iconData = nullptr;
    const char* builtMsg = nullptr;
    int builtDpi = 0;
    Color builtBg = 0;
    Color builtText = 0;
    Color builtHostBg = 0;
    bool builtWin11 = false;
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

// Windows 11 InfoBar: 48px card + 4px vertical margins, 32px close button
constexpr int kInfoBarDy = 56;
constexpr int kInfoBarMarginDx = 4;
constexpr int kInfoBarMarginDy = 4;
constexpr int kInfoBarCloseDx = 32;
constexpr int kInfoBarIconDx = 16;

struct InfoBarIconData {
    SigVerdict verdict = SigVerdict::Unknown;
    bool light = true;
};

// 16px colored badge circle with inverse status glyph
static void PaintInfoBarIcon(InfoBarIconData* d, VirtPaintCtx* ctx) {
    Rect r = ctx->bounds;
    int dx = std::min(r.dx, r.dy);
    Rect c = {r.x + (r.dx - dx) / 2, r.y + (r.dy - dx) / 2, dx, dx};
    Color fill;
    if (d->verdict == SigVerdict::Invalid) {
        fill = d->light ? MkRgb(0xc4, 0x2b, 0x1c) : MkRgb(0xff, 0x99, 0xa4);
    } else if (d->verdict == SigVerdict::Valid) {
        fill = d->light ? MkRgb(0x0f, 0x7b, 0x0f) : MkRgb(0x6c, 0xcb, 0x5f);
    } else {
        fill = d->light ? MkRgb(0x9d, 0x5d, 0x00) : MkRgb(0xfc, 0xe1, 0x00);
    }
    Color glyph = d->light ? MkRgb(0xff, 0xff, 0xff) : MkRgb(0x1a, 0x1a, 0x1a);
    ctx->gfx->FillEllipse(c, fill);
    float s = (float)dx / 16.f;
    float th = std::max(1.f, 1.5f * s);
    if (d->verdict == SigVerdict::Invalid) {
        int a = (int)(5.f * s + 0.5f);
        int b = dx - a;
        ctx->gfx->DrawLineAA({c.x + a, c.y + a}, {c.x + b, c.y + b}, glyph, th);
        ctx->gfx->DrawLineAA({c.x + b, c.y + a}, {c.x + a, c.y + b}, glyph, th);
        return;
    }
    if (d->verdict == SigVerdict::Valid) {
        Point p1 = {c.x + (int)(4.f * s + 0.5f), c.y + (int)(8.f * s + 0.5f)};
        Point p2 = {c.x + (int)(6.8f * s + 0.5f), c.y + (int)(11.f * s + 0.5f)};
        Point p3 = {c.x + (int)(12.f * s + 0.5f), c.y + (int)(5.f * s + 0.5f)};
        ctx->gfx->DrawLineAA(p1, p2, glyph, th);
        ctx->gfx->DrawLineAA(p2, p3, glyph, th);
        return;
    }
    int lineDx = std::max(1, (int)(1.5f * s + 0.5f));
    int x = c.x + (dx - lineDx) / 2;
    ctx->gfx->FillRect({x, c.y + (int)(4.f * s + 0.5f), lineDx, (int)(5.f * s + 0.5f)}, glyph);
    ctx->gfx->FillRect({x, c.y + (int)(10.5f * s + 0.5f), lineDx, lineDx}, glyph);
}

static VirtCustom* NewInfoBarIcon(SigBar* bar, SigVerdict verdict, bool light, int dpi) {
    if (!bar->iconData) {
        bar->iconData = new InfoBarIconData();
    }
    InfoBarIconData* data = bar->iconData;
    data->verdict = verdict;
    data->light = light;
    auto* icon = new VirtCustom();
    int dx = DpiScaleByDpi(dpi, kInfoBarIconDx);
    icon->idealSize = {dx, dx};
    icon->onPaint = MkFunc1(PaintInfoBarIcon, data);
    return icon;
}

int SigBarDy(MainWindow* win) {
    bool infoBar = ThemeIsWin11();
    return DpiScaleByDpi(DpiGetForHwnd(win->hwndFrame), infoBar ? kInfoBarDy : kSigBarDy);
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
        delete win->sigBar->iconData;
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
    bool infoBar = ThemeIsWin11();
    Color hostBg = infoBar ? ThemeControlBackgroundColor() : bg;
    SigBar* bar = win->sigBar;
    if (bar->builtMsg == msg.s && bar->builtDpi == dpi && bar->builtBg == bg && bar->builtText == txt &&
        bar->builtWin11 == infoBar && bar->builtHostBg == hostBg) {
        return;
    }
    bar->builtMsg = msg.s;
    bar->builtDpi = dpi;
    bar->builtBg = bg;
    bar->builtText = txt;
    bar->builtWin11 = infoBar;
    bar->builtHostBg = hostBg;
    host->bgColor = hostBg;

    PlatformFont* font = DlgUiFont(kToolDlgTextFontPx);
    int pad = DpiScaleByDpi(dpi, kSigBarPadDx);

    auto* row = new HBox();
    row->alignCross = CrossAxisAlign::CrossCenter;
    row->gap = pad;
    if (infoBar) {
        row->AddChild(NewInfoBarIcon(bar, verdict, IsLightColor(bg), dpi));
    } else {
        int iconDx = DpiScaleByDpi(dpi, kSigBarIconDx);
        auto* icon = new VirtIconButton();
        icon->pixmap = VerdictPixmap(verdict, iconDx);
        row->AddChild(icon);
    }
    row->AddChild(NewSigCaption(msg, font, txt), 1);
    auto style = infoBar ? DlgButtonStyle::Outline : DlgButtonStyle::Ghost;
    VirtButton* panel = NewDlgButton(hwnd, Tr("Signature Panel"), font, style, false);
    if (infoBar) {
        bool lightBar = IsLightColor(bg);
        panel->SetColor(kColBtnBg, BlendOver(kColWhite, bg, lightBar ? 0xb3 : 0x0f));
        Color hoverSrc = lightBar ? MkGray(0xf9) : kColWhite;
        panel->SetColor(kColBtnBgHover, BlendOver(hoverSrc, bg, lightBar ? 0x80 : 0x15));
    }
    panel->onClick = MkFunc1(OnSigBarPanelClick, win);
    row->AddChild(panel);
    auto* close = new VirtCloseButton();
    int closeDx = DpiScaleByDpi(dpi, infoBar ? kInfoBarCloseDx : kSigBarIconDx);
    close->idealSize = {closeDx, closeDx};
    close->SetColor(kColCloseCircle, bg);
    if (infoBar) {
        close->subtleRadius = DpiScaleByDpi(dpi, 4);
    }
    close->onClick = MkFunc1(OnSigBarCloseClick, win);
    row->AddChild(close);
    if (!infoBar) {
        host->SetLayout(new Padding(row, Insets{0, pad, 0, pad}));
        host->Invalidate();
        return;
    }
    auto* card = new VirtCard();
    card->radius = 4;
    card->fill = bg;
    card->stroke = Win11CardStrokeColor(bg);
    auto* stack = new Overlay();
    stack->AddChild(card);
    int inX = DpiScaleByDpi(dpi, 16);
    int inEnd = DpiScaleByDpi(dpi, 4);
    stack->AddChild(new Padding(row, Insets{0, inEnd, 0, inX}));
    int mx = DpiScaleByDpi(dpi, kInfoBarMarginDx);
    int my = DpiScaleByDpi(dpi, kInfoBarMarginDy);
    host->SetLayout(new Padding(stack, Insets{my, mx, my, mx}));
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
    if (!CreateToolDialog(this, win->hwndFrame, Tr("Signature Properties"), fontText, colTxt, colBg)) {
        return false;
    }

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    vbox->gap = DpiScale(6);

    // the verdict first, in its color
    auto* head = new HBox();
    head->alignCross = CrossAxisAlign::CrossCenter;
    head->gap = DpiScale(kSigBarPadDx);
    auto* icon = new VirtIconButton();
    icon->pixmap = VerdictPixmap(e->verdict, DpiScale(kSigBarIconDx + 6));
    head->AddChild(icon);
    VirtText* statusTxt =
        NewSigCaption(SigStatusForDisplay(e->status), DlgUiFont(kSigStatusFontPx), SigVerdictColor(e->verdict));
    head->AddChild(statusTxt, 1);

    Edit::CreateArgs editArgs;
    editArgs.parent = hwnd;
    editArgs.font = fontText;
    editArgs.isMultiLine = true;
    editArgs.isRtl = isRtl;
    edit = new Edit();
    edit->SetColors(colTxt, ThemeIsWin11() ? DlgSectionBgColor() : colBg);
    edit->Create(editArgs);
    SendMessageW(edit->hwnd, EM_SETREADONLY, TRUE, 0);
    edit->SetText(SignatureDialogTextTemp(e, StrL("\r\n")));
    if (ThemeIsWin11()) {
        vbox->AddChild(NewDlgSection(head));
        vbox->AddChild(NewDlgSection(edit), 1);
    } else {
        vbox->AddChild(new Padding(head, DpiScaledInsets(12, kToolDlgPadDx, 0, kToolDlgPadDx)));
        vbox->AddChild(new Padding(edit, DpiScaledInsets(6, kToolDlgPadDx, 6, kToolDlgPadDx)), 1);
    }

    VirtButton* cert = nullptr;
    if (len(certDer) > 0) {
        cert = NewDlgButton(hwnd, Tr("Show Signer's Certificate..."), fontText, DlgButtonStyle::Outline, false);
        cert->onClick = MkMethod1<SignatureWnd, VirtMouseEvent*, &SignatureWnd::OnShowCert>(this);
    }
    VirtButton* close = NewDlgButton(hwnd, Tr("Close"), fontText, DlgButtonStyle::Filled, true);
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
    int dx = DpiScaleByDpi(DpiGetForHwnd(win->hwndCanvas), kSigMarkDx);
    for (const PdfSigEntry* e : res->entries) {
        Rect r = SignatureScreenRect(dm, e);
        if (r.IsEmpty()) {
            continue;
        }
        Rect rc = {r.x + 2, r.y + 2, dx, dx};
        gfx->FillEllipse(rc, MkRgb(0xff, 0xff, 0xff));
        gfx->DrawPixmap(VerdictPixmap(e->verdict, dx), rc);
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
