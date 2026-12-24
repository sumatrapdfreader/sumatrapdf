/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "gui/GpuiBridge.h"

#include "gui/UIModels.h"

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
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "SumatraDialogs.h"
#include "Toolbar.h"
#include "shared/PdfToolsCommon.h"
#include "DocumentLayout.h"
#include "ConfigureViewDialog.h"

struct ConfigureView;
struct ConfigureViewPanel {
    MainWindow* win = nullptr;
    ConfigureViewState draft;
    ConfigureViewPreview preview;
    gp::Entity<ConfigureView> view;
    float scrollY = 0;

    gp::El* Build(gp::Ctx* cx);
};

static ConfigureViewPanel gDialog;
static ToolWindow* gViewWindow = nullptr;

static Str ConfigureViewTitle() {
    return Tr("Configure View");
}

bool IsConfigureViewDialogVisible() {
    return gDialog.win && !gViewWindow;
}

void CloseConfigureViewDialog() {
    if (!gDialog.win) {
        return;
    }
    MainWindow* win = gDialog.win;
    gDialog.win = nullptr;
    gDialog.preview.Cancel(win);
    DlgWindowClose(&gViewWindow);
    AppShellInvalidate(win);
}

void ConfigureViewApply() {
    gDialog.preview.Accept();
    CloseConfigureViewDialog();
}

// The document is about to change: undo a preview while its model is still
// the window's
void CloseConfigureView(MainWindow* win) {
    // any other drop-down stays: hiding it would let it open again under the
    // mouse after a click on its button
    if (win && win->toolbar && win->toolbar->viewPopup) {
        HideToolbarHoverDropdown(win);
    }
    if (gDialog.win == win) {
        CloseConfigureViewDialog();
    }
}

void ShowConfigureViewDialog(MainWindow* win) {
    HideToolbarHoverDropdown(win);
    CloseConfigureViewDialog();
    if (!gDialog.preview.Begin(win, gDialog.draft)) {
        return;
    }
    gDialog.win = win;
    DialogsTrackFrameDialog(IsConfigureViewDialogVisible, [] { return gDialog.win; }, CloseConfigureViewDialog);
    DlgWindowSpec spec;
    spec.name = "configureview";
    spec.title = ConfigureViewTitle;
    spec.build = ConfigureViewDialogBuild;
    spec.close = CloseConfigureViewDialog;
    spec.clientDx = kConfigureViewDx;
    gViewWindow = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
}

struct ConfigureView {
    ConfigureViewPanel* panel = nullptr;

    void Preview(gp::Ctx* cx) {
        panel->preview.Update(panel->win, panel->draft);
        AppShellInvalidate(panel->win);
        gp::Notify(cx);
    }

    static void OnScroll(ConfigureView* self, gp::Ctx* cx, const gp::ScrollEvent* ev) {
        self->panel->scrollY = ev->offsetY;
        gp::Notify(cx);
        AppShellInvalidate(self->panel->win);
    }

    static void OnColumn(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t n) {
        self->panel->draft.Choose((int)n);
        self->Preview(cx);
    }

    static void OnContinuous(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*) {
        self->panel->draft.continuous = !self->panel->draft.continuous;
        self->Preview(cx);
    }

    static void OnAutomatic(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*) {
        self->panel->draft.SetAutomatic(!self->panel->draft.automatic);
        self->Preview(cx);
    }

    static void OnStep(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*) {
        self->panel->draft.step = !self->panel->draft.step;
        self->Preview(cx);
    }

    static void OnBook(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*) {
        self->panel->draft.SetBook(!self->panel->draft.book);
        self->Preview(cx);
    }

    static void OnManga(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*) {
        self->panel->draft.manga = !self->panel->draft.manga;
        self->Preview(cx);
    }

    static void OnZoom(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t index) {
        self->panel->preview.SetZoom(self->panel->win, kViewZoomLevels[index]);
        AppShellInvalidate(self->panel->win);
        gp::Notify(cx);
    }

    static void OnApply(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*) {
        self->panel->preview.Accept();
        OnCancel(self, cx, nullptr);
    }

    static void OnHelp(ConfigureView*, gp::Ctx* cx, const gp::ClickEvent*) {
        LaunchDocumentation(StrL(kConfigureViewDocUri));
        gp::Notify(cx);
    }

    static void OnCancel(ConfigureView* self, gp::Ctx* cx, const gp::ClickEvent*) {
        if (self->panel == &gDialog) {
            CloseConfigureViewDialog();
        } else {
            MainWindow* win = self->panel->win;
            HideToolbarHoverDropdown(win);
            AppShellInvalidate(win);
        }
        gp::Notify(cx);
    }
};

gp::El* ConfigureViewDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (win != gDialog.win || (gViewWindow && !DlgWindowIsHost(cx))) {
        return nullptr;
    }
    return gDialog.Build(cx);
}

void DismissConfigureViewDropdown(MainWindow* win) {
    auto* panel = win->toolbar->viewPopup;
    if (panel) {
        win->toolbar->viewPopup = nullptr;
        panel->preview.Cancel(win);
        gp::EntityDrop(AppShellGetApp(), panel->view.id);
        delete panel;
    }
}

gp::El* ConfigureViewDropdownBuild(MainWindow* win, gp::Ctx* cx, Rect anchor) {
    auto*& panel = win->toolbar->viewPopup;
    if (!panel) {
        panel = new ConfigureViewPanel();
        panel->win = win;
        if (!panel->preview.Begin(win, panel->draft)) {
            delete panel;
            panel = nullptr;
            return nullptr;
        }
    }
    float dx = std::min((float)kConfigureViewDx, (float)win->frameRc.dx);
    float x = limitValue(anchor.x + (anchor.dx - dx) / 2, 0.f, (float)win->frameRc.dx - dx);
    float available = (float)(ToolbarAtBottom() ? anchor.y : win->frameRc.dy - anchor.Bottom());
    gp::El* content = panel->Build(cx)->Shrink0();
    return gp::Div(cx->a)
        ->Id(GStrL("configure-view-popup"))
        ->FlexCol()
        ->MaxH(std::max(1.f, available))
        ->ScrollY(panel->scrollY)
        ->ScrollFromPath()
        ->OnScroll(gp::ListenTo(panel->view, &ConfigureView::OnScroll))
        ->Child(content)
        ->Absolute()
        ->Left(x)
        ->W(dx)
        ->Bg(ToGpui(ThemeWindowControlBackgroundColor()))
        ->Border(1, ToGpui(ThemeEdgeColor()));
}

gp::El* ConfigureViewPanel::Build(gp::Ctx* cx) {
    if (!view.IsValid()) {
        view = gp::EntityNewState<ConfigureView>(cx->app);
    }
    view.Get(cx)->panel = this;
    auto apply = gp::ListenTo(view, &ConfigureView::OnApply);
    auto cancel = gp::ListenTo(view, &ConfigureView::OnCancel);
    if (this == &gDialog) {
        DlgSetDefault(cx, apply);
    }

    auto* row = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Gap(kColumnBoxGap)->PadY(6);
    for (int n = 1; n <= kMaxPageColumns; n++) {
        auto id = GpuiDup(cx->a, fmt("view-columns-%d", n));
        auto click = gp::ListenTo(view, &ConfigureView::OnColumn, (intptr_t)n);
        Str label = fmt("%d", n);
        gp::El* box = draft.Highlight(n) ? DlgFilledButton(cx, id, label, click)
                                         : DlgGhostButton(cx, id, label, click)->Border(1, ToGpui(ThemeEdgeColor()));
        row->Child(box->Flex1()->H(kColumnBoxDy)->PadX(4));
    }
    auto* body = DlgSection(cx);
    body->Child(DlgSectionHeader(cx, Tr("Columns:")));
    body->Child(row);
    auto* layoutOptions = gp::Div(cx->a)->FlexCol()->Flex1();
    layoutOptions->Child(DlgSectionHeader(cx, Tr("Layout:")));
    layoutOptions->Child(
        DlgFieldRow(cx)->Child(DlgCheck(cx, StrL("view-continuous"), Tr("&Continuous"), draft.continuous,
                                        gp::ListenTo(view, &ConfigureView::OnContinuous))));
    auto* automatic = DlgCheck(cx, StrL("view-automatic"), Tr("&Automatic Columns"), draft.automatic,
                               gp::ListenTo(view, &ConfigureView::OnAutomatic));
    automatic->Tip(ToGpui(Tr("Show as many pages side by side as fit at the current zoom.")));
    layoutOptions->Child(DlgFieldRow(cx)->Child(automatic));
    layoutOptions->Child(DlgFieldRow(cx)->Child(DlgCheck(cx, StrL("view-step"), Tr("Step &One Page"), draft.step,
                                                         gp::ListenTo(view, &ConfigureView::OnStep),
                                                         DlgCheckKind::Checkbox, !draft.CanStep())));
    layoutOptions->Child(DlgFieldRow(cx)->Child(DlgCheck(cx, StrL("view-book"), Tr("Show Cover &Separately"),
                                                         draft.book, gp::ListenTo(view, &ConfigureView::OnBook))));
    layoutOptions->Child(DlgFieldRow(cx)->Child(DlgCheck(cx, StrL("view-manga"), Tr("&Manga Mode (right to left)"),
                                                         draft.manga, gp::ListenTo(view, &ConfigureView::OnManga))));
    auto* zoomOptions = gp::Div(cx->a)->FlexCol()->Flex1();
    zoomOptions->Child(DlgSectionHeader(cx, Tr("Zoom:")));
    for (int i = 0; i < dimof(kViewZoomLevels); i++) {
        Str id = fmt("view-zoom-%d", i);
        auto click = gp::ListenTo(view, &ConfigureView::OnZoom, (intptr_t)i);
        float level = kViewZoomLevels[i];
        auto* radio = DlgCheck(cx, id, ZoomLevelStr(level), preview.zoom == level, click, DlgCheckKind::Radio);
        zoomOptions->Child(DlgFieldRow(cx)->Child(radio));
    }
    body->Child(gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Gap(kToolDlgGapDx)->Child(layoutOptions)->Child(zoomOptions));
    auto* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    col->Child(body);
    gp::El* help = DlgGhostButton(cx, GStrL("view-help"), Tr("Help"), gp::ListenTo(view, &ConfigureView::OnHelp));
    col->Child(DlgFooter(cx, Tr("Apply"), apply, cancel, help));
    return this == &gDialog ? DlgToolContent(cx, col, ConfigureViewTitle(), kConfigureViewDx, cancel) : col;
}
