/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Pixmap.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "Annotation.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "TextSelection.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "Notifications.h"
#include "SumatraPDF.h"
#include "SumatraPDFCommon.h"
#include "ConfigureViewDialog.h"

DisplayMode LayoutDisplayMode(int columns, bool book, bool continuous) {
    if (book) {
        return continuous ? DisplayMode::ContinuousBookView : DisplayMode::BookView;
    }
    if (columns > 1) {
        return continuous ? DisplayMode::ContinuousFacing : DisplayMode::Facing;
    }
    return continuous ? DisplayMode::Continuous : DisplayMode::SinglePage;
}

// Fit Width / Fit Visible (or Fit Height in a rotated horizontal stack) always
// fills a single automatic column, undoing the facing view Automatic Columns is
// turned on in. Keep the zoom it has now instead.
void KeepZoomForAutomaticColumns(MainWindow* win) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return;
    }
    float zoom = dm->GetZoomVirtual();
    Rect vp = dm->GetViewPort();
    bool fitsCrossAxis = dm->ContentScrollHorizontal() ? (kZoomFitHeight == zoom)
                                                       : (kZoomFitWidth == zoom || kZoomFitVisible == zoom ||
                                                          (kZoomFitByOrientation == zoom && vp.dx > vp.dy));
    if (!fitsCrossAxis) {
        return;
    }
    float zoomNow = dm->ZoomForAutomaticColumns();
    if (zoomNow >= kZoomMin && zoomNow <= kZoomMax) {
        SmartZoom(win, zoomNow, nullptr, false);
    }
}

bool ConfigureViewState::Load(MainWindow* win) {
    DisplayModel* dm = IsMainWindowValidAndNotClosing(win) ? win->AsFixed() : nullptr;
    if (!dm) {
        return false;
    }
    DisplayMode mode = dm->GetDisplayMode();
    continuous = IsContinuous(mode);
    automatic = dm->UsesAutomaticColumns();
    columns = IsSingle(mode) ? 1 : std::max(2, dm->GetColumns());
    step = dm->GetFacingStepOne();
    book = IsBookView(mode);
    manga = dm->GetDisplayR2L();
    return true;
}

void ConfigureViewState::Apply(MainWindow* win) const {
    ConfigureViewState current;
    if (!current.Load(win)) {
        return;
    }
    if (automatic && !current.automatic) {
        KeepZoomForAutomaticColumns(win);
    }
    // Automatic mode promotes single page to facing but remembers the selected box.
    DisplayMode mode = LayoutDisplayMode(automatic ? 2 : columns, book, continuous);
    SwitchPageLayout(win, mode, columns > 2 ? columns : 0, automatic);
    win->AsFixed()->SetFacingStepOne(step);
    if (manga != current.manga) {
        ToggleMangaMode(win);
    }
}

bool ConfigureViewPreview::Begin(MainWindow* win, ConfigureViewState& draft) {
    if (!initial.Load(win)) {
        return false;
    }
    draft = initial;
    model = win->AsFixed();
    initialZoom = zoom = model->GetZoomVirtual();
    restoreScroll = model->GetScrollState();
    restoreStartPage = model->startPage;
    restoreAnchor = model->automaticAnchorPage;
    WindowTab* tab = win->CurrentTab();
    prevZoomVirtual = tab->prevZoomVirtual;
    prevDisplayMode = tab->prevDisplayMode;
    prevColumns = tab->prevColumns;
    prevAutomaticColumns = tab->prevAutomaticColumns;
    changed = false;
    return true;
}

void ConfigureViewPreview::Update(MainWindow* win, const ConfigureViewState& draft) {
    if ((!changed && draft == initial) || !IsMainWindowValidAndNotClosing(win) || win->AsFixed() != model) {
        return;
    }
    changed = true;
    draft.Apply(win);
    // Enabling automatic columns can turn Fit Width into a percentage.
    zoom = model->GetZoomVirtual();
}

void ConfigureViewPreview::SetZoom(MainWindow* win, float level) {
    if (level == zoom || !IsMainWindowValidAndNotClosing(win) || win->AsFixed() != model) {
        return;
    }
    changed = true;
    SmartZoom(win, level, nullptr, false);
    zoom = model->GetZoomVirtual();
}

void ConfigureViewPreview::Cancel(MainWindow* win) {
    if (!changed || !IsMainWindowValidAndNotClosing(win) || win->AsFixed() != model) {
        return;
    }
    changed = false;
    initial.Apply(win);
    if (model->GetZoomVirtual() != initialZoom) {
        SmartZoom(win, initialZoom, nullptr, false);
    }
    if (model->StepsOnePage() && model->ValidPageNo(restoreStartPage)) {
        // RowStartForPage keeps the current row if restoreScroll.page falls inside it.
        model->landOnPage = true;
        model->GoToPage(restoreStartPage, 0);
    }
    model->SetScrollState(restoreScroll);
    // Restoring the scroll position navigates to the first visible page,
    // which can differ from the page the next zoom should follow.
    model->automaticAnchorPage = restoreAnchor;
    // previewing another layout forgets what unchecking Fit Page goes back to
    WindowTab* tab = win->CurrentTab();
    if (!tab || tab->AsFixed() != model) {
        return;
    }
    tab->prevZoomVirtual = prevZoomVirtual;
    tab->prevDisplayMode = prevDisplayMode;
    tab->prevColumns = prevColumns;
    tab->prevAutomaticColumns = prevAutomaticColumns;
}
