/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "gui/GpuiBridge.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"

static constexpr int kSlideshowDx = 360;

static struct SlideshowDialog {
    MainWindow* win = nullptr;
    ToolWindow* tw = nullptr;
    DialogSelect seconds;
    DialogSelect corner;
    SlideshowOptions options;
} gSlideshow;

static Str SlideshowTitle() {
    return Tr("Start Slideshow");
}

bool IsSlideshowDialogVisible() {
    return gSlideshow.win && !gSlideshow.tw;
}

void CloseSlideshowDialog() {
    auto& dlg = gSlideshow;
    MainWindow* win = dlg.win;
    if (!win) {
        return;
    }
    dlg.win = nullptr;
    DlgWindowClose(&dlg.tw);
    dlg.seconds.Free();
    dlg.corner.Free();
    AppShellInvalidate(win);
}

void ShowSlideshowDialog(MainWindow* win) {
    CloseSlideshowDialog();
    auto& dlg = gSlideshow;
    dlg.win = win;
    dlg.options = win->slideshow.options;
    auto* app = win->gpuiWin ? win->gpuiWin->app : nullptr;
    dlg.seconds.Init(app);
    dlg.corner.Init(app);
    StrVec times, corners;
    SlideshowIntervals(times);
    SlideshowCorners(corners);
    dlg.seconds.SetItems(times, dlg.options.seconds - 1);
    dlg.corner.SetItems(corners, dlg.options.corner);
    DialogsTrackFrameDialog(IsSlideshowDialogVisible, [] { return gSlideshow.win; }, CloseSlideshowDialog);
    DlgWindowSpec spec;
    spec.name = "slideshow";
    spec.title = SlideshowTitle;
    spec.modal = true;
    spec.build = SlideshowDialogBuild;
    spec.close = CloseSlideshowDialog;
    spec.clientDx = kSlideshowDx;
    dlg.tw = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
}

struct SlideshowView {
    static void OnStart(SlideshowView*, gp::Ctx* cx, const gp::ClickEvent*) {
        auto& dlg = gSlideshow;
        MainWindow* win = dlg.win;
        dlg.seconds.PollChanged(cx->app);
        dlg.corner.PollChanged(cx->app);
        auto opts = dlg.options;
        opts.seconds = dlg.seconds.sel + 1;
        opts.corner = dlg.corner.sel;
        CloseSlideshowDialog();
        StartSlideshow(win, opts);
    }

    static void OnCancel(SlideshowView*, gp::Ctx*, const gp::ClickEvent*) { CloseSlideshowDialog(); }

    static void OnReverse(SlideshowView*, gp::Ctx* cx, const gp::ClickEvent*) {
        gSlideshow.options.reverse = !gSlideshow.options.reverse;
        gp::Notify(cx);
    }

    static void OnRepeat(SlideshowView*, gp::Ctx* cx, const gp::ClickEvent*) {
        gSlideshow.options.repeat = !gSlideshow.options.repeat;
        gp::Notify(cx);
    }
};

gp::El* SlideshowDialogBuild(MainWindow* win, gp::Ctx* cx) {
    auto& dlg = gSlideshow;
    if (!dlg.win || dlg.win != win || (dlg.tw && !DlgWindowIsHost(cx))) {
        return nullptr;
    }
    static gp::Entity<SlideshowView> view;
    if (!view.IsValid()) {
        view = gp::EntityNewState<SlideshowView>(cx->app);
    }
    auto start = gp::ListenTo(view, &SlideshowView::OnStart);
    auto cancel = gp::ListenTo(view, &SlideshowView::OnCancel);
    DlgSetDefault(cx, start);

    auto* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    auto* body = DlgSection(cx);
    Str seconds = Tr("Seconds per page:");
    Str corner = Tr("Show progress:");
    float labelDx = std::max(DlgFieldLabelDx(cx, seconds), DlgFieldLabelDx(cx, corner));
    auto addChoice = [&](Str label, Str id, DialogSelect& select) {
        select.PollChanged(cx->app);
        auto* field = gp::Div(cx->a)->Flex1()->MinW(0)->Child(select.Build(cx, id, gp::kFill));
        body->Child(DlgFieldRow(cx)->Child(DlgFieldLabel(cx, label, labelDx))->Child(field));
    };
    addChoice(seconds, StrL("slide-seconds"), dlg.seconds);
    addChoice(corner, StrL("slide-corner"), dlg.corner);
    body->Child(DlgFieldRow(cx)->Child(DlgCheck(cx, StrL("slide-reverse"), Tr("Reverse direction"), dlg.options.reverse,
                                                gp::ListenTo(view, &SlideshowView::OnReverse))));
    body->Child(DlgFieldRow(cx)->Child(DlgCheck(cx, StrL("slide-repeat"), Tr("Repeat"), dlg.options.repeat,
                                                gp::ListenTo(view, &SlideshowView::OnRepeat))));
    col->Child(body);
    col->Child(DlgCaption(cx, Tr("Press Space to pause or resume and Esc to exit.")));
    col->Child(DlgFooter(cx, Tr("Start"), start, cancel));
    return DlgToolContent(cx, col, SlideshowTitle(), kSlideshowDx, cancel);
}
