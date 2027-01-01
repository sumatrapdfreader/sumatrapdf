/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "DarkMode.h"
#include "SumatraDialogs.h"
#include "Toolbar.h"
#include "shared/PdfToolsCommon.h"
#include "DocumentLayout.h"
#include "ConfigureViewDialog.h"

struct ConfigureViewWnd;
static ConfigureViewWnd* gConfigureViewDialog = nullptr;

struct ConfigureViewWnd : WindowBase {
    MainWindow* win = nullptr;
    bool dropdown = false;
    ConfigureViewState draft;
    ConfigureViewPreview preview;
    VirtButton* boxes[kMaxPageColumns]{};
    Checkbox* zooms[dimof(kViewZoomLevels)]{};
    Checkbox* continuous = nullptr;
    Checkbox* automatic = nullptr;
    Tooltip automaticTip;
    Checkbox* step = nullptr;
    Checkbox* book = nullptr;
    Checkbox* manga = nullptr;

    void UpdateBoxes() {
        for (int i = 0; i < dimof(zooms); i++) {
            zooms[i]->SetIsChecked(preview.zoom == kViewZoomLevels[i]);
        }
        automatic->SetIsChecked(draft.automatic);
        book->SetIsChecked(draft.book);
        step->SetIsEnabled(draft.CanStep());
        for (int i = 0; i < kMaxPageColumns; i++) {
            SetVirtButtonStyle(boxes[i], draft.Highlight(i + 1) ? DlgButtonStyle::Filled : DlgButtonStyle::Outline);
            boxes[i]->Invalidate();
        }
    }

    void OnColumn(VirtMouseEvent* ev) {
        for (int i = 0; i < kMaxPageColumns; i++) {
            if (boxes[i] == ev->target) {
                draft.Choose(i + 1);
                Preview();
                return;
            }
        }
    }

    void OnContinuous() {
        draft.continuous = continuous->IsChecked();
        Preview();
    }

    void OnAutomatic() {
        draft.SetAutomatic(automatic->IsChecked());
        Preview();
    }

    void OnBook() {
        draft.SetBook(book->IsChecked());
        Preview();
    }

    void Preview() {
        draft.step = step->IsChecked();
        draft.manga = manga->IsChecked();
        preview.Update(win, draft);
        UpdateBoxes();
    }

    void OnZoom() {
        for (int i = 0; i < dimof(zooms); i++) {
            if (zooms[i]->IsChecked()) {
                preview.SetZoom(win, kViewZoomLevels[i]);
                UpdateBoxes();
                return;
            }
        }
    }

    void OnApply(VirtMouseEvent*) {
        preview.Accept();
        if (dropdown) {
            HideToolbarHoverDropdown(win);
        } else {
            ScheduleDelete();
        }
    }

    void OnHelp(VirtMouseEvent*) { LaunchDocumentation(StrL(kConfigureViewDocUri)); }

    void OnCancel(VirtMouseEvent*) { Close(); }

    void OnClose(CloseEvent*) {
        if (dropdown) {
            HideToolbarHoverDropdown(win);
            return;
        }
        preview.Cancel(win);
        ScheduleDelete();
    }

    void OnDestroy(DestroyEvent*) {
        preview.Cancel(win);
        ScheduleDelete();
    }

    bool Create(MainWindow* owner);

    ~ConfigureViewWnd() override {
        if (gConfigureViewDialog == this) {
            gConfigureViewDialog = nullptr;
        }
    }
};

bool ConfigureViewWnd::Create(MainWindow* owner) {
    win = owner;
    if (!preview.Begin(win, draft)) {
        return false;
    }
    closeOnEsc = true;
    onClose = MkMethod1<ConfigureViewWnd, CloseEvent*, &ConfigureViewWnd::OnClose>(this);
    onDestroy = MkMethod1<ConfigureViewWnd, DestroyEvent*, &ConfigureViewWnd::OnDestroy>(this);
    PlatformFont* font = DlgUiFont(kToolDlgTextFontPx);
    SetFont(font);
    if (dropdown) {
        CreateCustomArgs args;
        args.owner = win->hwndFrame;
        args.className = WStrL(L"SumatraConfigureViewDropdown");
        args.style = WS_POPUP | WS_BORDER;
        args.exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        args.visible = false;
        args.font = font;
        args.isRtl = IsUIRtl();
        args.bgColor = ThemeWindowControlBackgroundColor();
        CreateCustom(args);
        if (!hwnd) {
            return false;
        }
        SetColors(ThemeWindowTextColor(), args.bgColor);
    } else if (!CreateToolDialog(this, win->hwndFrame, TrD("Configure View"), font, ThemeWindowTextColor(),
                                 ThemeWindowControlBackgroundColor())) {
        return false;
    }
    auto* body = new VBox();
    body->alignCross = CrossAxisAlign::Stretch;
    PlatformFont* meta = DlgUiFont(kToolDlgMetaFontPx);
    auto header = [&](DlgText label) {
        return NewDlgLabel(label, meta, ThemeWindowTextDisabledColor(), kToolDlgRowDy);
    };
    body->AddChild(header(TrD("Columns:")));
    auto* row = NewDlgRow();
    row->gap = DpiScale(kColumnBoxGap);
    for (int i = 0; i < kMaxPageColumns; i++) {
        auto* b = NewDlgButton(hwnd, fmt("%d", i + 1), font, DlgButtonStyle::Outline, false);
        b->textPadding = DpiScaledInsets((kColumnBoxDy - kToolDlgTextFontPx) / 2, 4);
        b->onClick = MkMethod1<ConfigureViewWnd, VirtMouseEvent*, &ConfigureViewWnd::OnColumn>(this);
        boxes[i] = b;
        row->AddChild(b, 1);
    }
    body->AddChild(new Padding(row, DpiScaledInsets(6, 0)));
    continuous = NewDlgCheckbox(hwnd, TrD("&Continuous"), font, draft.continuous);
    automatic = NewDlgCheckbox(hwnd, TrD("&Automatic Columns"), font, draft.automatic);
    Tooltip::CreateArgs tipArgs;
    tipArgs.parent = hwnd;
    tipArgs.font = font;
    tipArgs.isRtl = IsUIRtl();
    automaticTip.Create(tipArgs);
    TOOLINFOW tool{};
    tool.cbSize = sizeof(tool);
    tool.hwnd = hwnd;
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.uId = (UINT_PTR)automatic->hwnd;
    TempWStr tip = ToWStrTemp(Tr("Show as many pages side by side as fit at the current zoom."));
    tool.lpszText = (WCHAR*)tip.s;
    SendMessageW(automaticTip.hwnd, TTM_ADDTOOLW, 0, (LPARAM)&tool);
    step = NewDlgCheckbox(hwnd, TrD("Step &One Page"), font, draft.step);
    book = NewDlgCheckbox(hwnd, TrD("Show Cover &Separately"), font, draft.book);
    manga = NewDlgCheckbox(hwnd, TrD("&Manga Mode (right to left)"), font, draft.manga);
    continuous->onStateChanged = MkMethod0<ConfigureViewWnd, &ConfigureViewWnd::OnContinuous>(this);
    automatic->onStateChanged = MkMethod0<ConfigureViewWnd, &ConfigureViewWnd::OnAutomatic>(this);
    book->onStateChanged = MkMethod0<ConfigureViewWnd, &ConfigureViewWnd::OnBook>(this);
    step->onStateChanged = MkMethod0<ConfigureViewWnd, &ConfigureViewWnd::Preview>(this);
    manga->onStateChanged = MkMethod0<ConfigureViewWnd, &ConfigureViewWnd::Preview>(this);
    auto* layoutOptions = new VBox();
    layoutOptions->alignCross = CrossAxisAlign::Stretch;
    layoutOptions->AddChild(header(TrD("Layout:")));
    for (Checkbox* check : {continuous, automatic, step, book, manga}) {
        auto* field = NewDlgFieldRow();
        field->AddChild(check);
        layoutOptions->AddChild(field);
    }
    auto* zoomOptions = new VBox();
    zoomOptions->alignCross = CrossAxisAlign::Stretch;
    zoomOptions->AddChild(header(TrD("Zoom:")));
    for (int i = 0; i < dimof(zooms); i++) {
        zooms[i] = NewDlgRadio(hwnd, ZoomLevelStr(kViewZoomLevels[i]), font, false, i == 0);
        zooms[i]->onStateChanged = MkMethod0<ConfigureViewWnd, &ConfigureViewWnd::OnZoom>(this);
        auto* field = NewDlgFieldRow();
        field->AddChild(zooms[i]);
        zoomOptions->AddChild(field);
    }
    auto* options = NewDlgRow();
    options->AddChild(layoutOptions, 1);
    options->AddChild(zoomOptions, 1);
    body->AddChild(options);
    auto* help = NewDlgButton(hwnd, TrD("Help"), font, DlgButtonStyle::Ghost, false);
    help->onClick = MkMethod1<ConfigureViewWnd, VirtMouseEvent*, &ConfigureViewWnd::OnHelp>(this);

    auto* cancel = NewDlgButton(hwnd, TrD("Cancel"), font, DlgButtonStyle::Outline, false);
    cancel->onClick = MkMethod1<ConfigureViewWnd, VirtMouseEvent*, &ConfigureViewWnd::OnCancel>(this);
    auto* apply = NewDlgButton(hwnd, TrD("Apply"), font, DlgButtonStyle::Filled, true);
    apply->onClick = MkMethod1<ConfigureViewWnd, VirtMouseEvent*, &ConfigureViewWnd::OnApply>(this);
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;
    col->AddChild(NewDlgSection(body));
    col->AddChild(NewDlgFooter(cancel, apply, help));
    layout = col;
    int minDx = DpiScale(kConfigureViewDx);
    if (dropdown) {
        // The toolbar positions the drop-down. Centering it first would activate it.
        LayoutAndSizeToContent(layout, minDx, 0, hwnd);
        DoLayout();
    } else {
        SizeToLayout(this, layout, minDx, 0, win->hwndFrame);
    }
    UpdateTheme();
    UpdateBoxes();
    if (!dropdown) {
        SetIsVisible(true);
    }
    return true;
}

WindowBase* CreateConfigureViewDropdown(MainWindow* win) {
    auto* wnd = new ConfigureViewWnd();
    wnd->dropdown = true;
    if (!wnd->Create(win)) {
        delete wnd;
        return nullptr;
    }
    return wnd;
}

void DismissConfigureViewDropdown(WindowBase* popup) {
    auto* wnd = static_cast<ConfigureViewWnd*>(popup);
    wnd->preview.Cancel(wnd->win);
    wnd->SetIsVisible(false);
    wnd->ScheduleDelete();
}

// The document is about to change: undo a preview while its model is still
// the window's
void CloseConfigureView(MainWindow* win) {
    HideConfigureViewDropdown(win);
    if (gConfigureViewDialog && gConfigureViewDialog->win == win) {
        // not Close(), which only posts a message
        gConfigureViewDialog->OnClose(nullptr);
    }
}

void ShowConfigureViewDialog(MainWindow* win) {
    HideToolbarHoverDropdown(win);
    if (gConfigureViewDialog) {
        gConfigureViewDialog->OnClose(nullptr);
    }
    auto* wnd = new ConfigureViewWnd();
    if (!wnd->Create(win)) {
        delete wnd;
        return;
    }
    gConfigureViewDialog = wnd;
    RunModalWindow(wnd->hwnd, win->hwndFrame);
}
