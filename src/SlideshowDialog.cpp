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
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"

struct SlideshowWnd : WindowBase {
    SlideshowOptions* result = nullptr;
    DropDown* seconds = nullptr;
    DropDown* corner = nullptr;
    Checkbox* reverse = nullptr;
    Checkbox* repeat = nullptr;

    void OnStart(VirtMouseEvent*) {
        result->seconds = CbGetCurrentSelection(seconds) + 1;
        result->corner = CbGetCurrentSelection(corner);
        result->reverse = reverse->IsChecked();
        result->repeat = repeat->IsChecked();
        ScheduleDelete();
    }

    void OnCancel(VirtMouseEvent*) { ScheduleDelete(); }

    void OnClose(CloseEvent*) { ScheduleDelete(); }

    void OnDestroy(DestroyEvent*) { ScheduleDelete(); }

    bool Create(MainWindow* win) {
        closeOnEsc = true;
        onClose = MkMethod1<SlideshowWnd, CloseEvent*, &SlideshowWnd::OnClose>(this);
        onDestroy = MkMethod1<SlideshowWnd, DestroyEvent*, &SlideshowWnd::OnDestroy>(this);
        Color fg = ThemeWindowTextColor();
        auto* font = DlgUiFont(kToolDlgTextFontPx);
        SetFont(font);
        if (!CreateToolDialog(this, win->hwndFrame, TrD("Start Slideshow"), font, fg,
                              ThemeWindowControlBackgroundColor())) {
            return false;
        }
        auto* col = new VBox();
        col->alignCross = CrossAxisAlign::Stretch;
        auto* body = new VBox();
        body->alignCross = CrossAxisAlign::Stretch;
        Vec<VirtText*> labels;
        auto addChoice = [&](DlgText label, StrVec& items, int selected) {
            DropDown::CreateArgs args;
            args.parent = hwnd;
            args.font = font;
            args.isRtl = IsUIRtl();
            auto* dd = new DropDown();
            dd->Create(args);
            dd->SetItems(items);
            CbSetCurrentSelection(dd, selected);
            auto* row = NewDlgFieldRow();
            auto* text = NewDlgLabel(label, font, fg, kToolDlgRowDy, true);
            VecAppend(labels, text);
            row->AddChild(text);
            row->AddChild(dd, 1);
            body->AddChild(row);
            return dd;
        };
        auto& opts = win->slideshow.options;
        StrVec times, corners;
        SlideshowIntervals(times);
        SlideshowCorners(corners);
        seconds = addChoice(TrD("Seconds per page:"), times, opts.seconds - 1);
        corner = addChoice(TrD("Show progress:"), corners, opts.corner);
        AlignDlgLabels(labels);
        reverse = NewDlgCheckbox(hwnd, TrD("Reverse direction"), font, opts.reverse);
        repeat = NewDlgCheckbox(hwnd, TrD("Repeat"), font, opts.repeat);
        for (auto* check : {reverse, repeat}) {
            auto* row = NewDlgFieldRow();
            row->AddChild(check, 1);
            body->AddChild(row);
        }
        col->AddChild(NewDlgSection(body));
        col->AddChild(
            NewDlgCaption(TrD("Press Space to pause or resume and Esc to exit."), font, ThemeWindowDarkerTextColor()));
        auto* cancel = NewDlgButton(hwnd, TrD("Cancel"), font, DlgButtonStyle::Outline, false);
        cancel->onClick = MkMethod1<SlideshowWnd, VirtMouseEvent*, &SlideshowWnd::OnCancel>(this);
        auto* start = NewDlgButton(hwnd, TrD("Start"), font, DlgButtonStyle::Filled, true);
        start->onClick = MkMethod1<SlideshowWnd, VirtMouseEvent*, &SlideshowWnd::OnStart>(this);
        col->AddChild(NewDlgFooter(cancel, start));
        layout = col;
        SizeToLayout(this, layout, DpiScale(360), 0, win->hwndFrame);
        UpdateTheme();
        SetIsVisible(true);
        HwndSetFocus(seconds->hwnd);
        return true;
    }
};

void ShowSlideshowDialog(MainWindow* win) {
    SlideshowOptions result;
    result.seconds = 0;
    auto* wnd = new SlideshowWnd();
    wnd->result = &result;
    if (!wnd->Create(win)) {
        delete wnd;
        return;
    }
    RunModalWindow(wnd->hwnd, win->hwndFrame);
    if (result.seconds > 0) {
        StartSlideshow(win, result);
    }
}
