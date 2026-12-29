/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/UITask.h"
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "Annotation.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "Theme.h"
#include "Translations.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "Toolbar.h"
#include "FilterUtil.h"
#include "AnnotSearch.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "AppHelpersCommon.h"
#include "AnnotFilterToolbarCommon.h"
#include "AnnotationsExport.h"

WindowTab* FilterTab(AnnotFilterToolbarBase* f) {
    return f && f->win ? f->win->CurrentTab() : nullptr;
}

void LoadAnnotations(AnnotFilterToolbarBase* f) {
    VecReset(f->annotations);
    WindowTab* tab = FilterTab(f);
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return;
    }
    EngineMupdfGetLoadedAnnotations(engine, f->annotations);
    if (!tab->reviewSort && !tab->reviewDescending && !tab->reviewFilter) return;
    Vec<AnnotRow> rows;
    for (auto* a : f->annotations) {
        AnnotRow row;
        row.annot = a;
        row.status = GetReviewStatus(a);
        row.type = Type(a);
        row.pageNo = PageNo(a);
        if (tab->reviewSort == 2) row.author = Author(a);
        VecAppend(rows, row);
    }
    OrderReviewRows(rows, tab->reviewSort, tab->reviewDescending, tab->reviewFilter);
    VecReset(f->annotations);
    for (const auto& row : rows) VecAppend(f->annotations, row.annot);
}

Annotation* VisibleAnnotAt(AnnotFilterToolbarBase* f, int idx) {
    if (!f || !VecIsValidIndex(f->visibleAnnots, idx)) {
        return nullptr;
    }
    return f->visibleAnnots[idx];
}

// right-click on a row: the same copy / edit / delete as on the page (#6365).
void AnnotListMenuItems(Annotation* annot, int nSel, Vec<AnnotListMenuItem>& out) {
    VecReset(out);
    if (!annot) {
        return;
    }
    AnnotListMenuItem copy;
    copy.id = AnnotListMenu::CopyComment;
    copy.title = Tr("Copy Comment");
    copy.disabled = str::IsEmptyOrWhiteSpace(Contents(annot));
    VecAppend(out, copy);

    AnnotationType type = Type(annot);
    if (nSel == 1 && type != AnnotationType::Widget) {
        AnnotListMenuItem edit;
        edit.id = AnnotListMenu::Edit;
        edit.title = type == AnnotationType::FreeText ? Tr("Edit Text") : Tr("Edit Note");
        VecAppend(out, edit);
    }

    AnnotListMenuItem del;
    del.id = AnnotListMenu::Delete;
    del.title = nSel > 1 ? fmt(Tr("Delete %d Annotations").s, nSel) : Tr("Delete Annotation");
    VecAppend(out, del);

    if (nSel == 1 && type != AnnotationType::Widget && type != AnnotationType::Popup) {
        for (int i = 0; i < (int)ReviewStatus::Count; i++) {
            AnnotListMenuItem state;
            state.id = (AnnotListMenu)((int)AnnotListMenu::Unreviewed + i);
            state.title = fmt(Tr("Mark as %s").s, ReviewLabel((ReviewStatus)i));
            state.disabled = GetReviewStatus(annot) == (ReviewStatus)i;
            VecAppend(out, state);
        }
    }
}

// Browsing the list leaves Edit PDF alone. Only an explicit edit needs the
// annotation toolbar and a page selection for its editor (#6807).
void EditAnnotationFromList(WindowTab* tab, Annotation* annot) {
    if (!tab || !AnnotationIsLive(annot) || Type(annot) == AnnotationType::Widget) {
        return;
    }
    EnablePdfAnnotationsToolbar(tab->win);
    SetSelectedAnnotation(tab, annot);
    PostForWindow(tab->win, StartSelectedAnnotContentsEdit, "StartAnnotContentsEdit");
}

bool RunReviewMenu(WindowTab* tab, Annotation* annot, AnnotListMenu id) {
    int index = (int)id - (int)AnnotListMenu::Unreviewed;
    if (index < 0 || index >= (int)ReviewStatus::Count) return false;
    if (SetReviewStatus(annot, (ReviewStatus)index)) {
        NotifyAnnotationsChanged(tab);
        RefreshAnnotationLists(tab);
        ToolbarUpdateStateForWindow(tab->win, true);
    }
    return true;
}

// the Save button's label names the file. A long name is cut in the middle so
// it can't widen the list window off screen (#6582):
// "Save changes to Samsung A175F…rus.pdf"
TempStr AnnotSaveLabelTemp(WindowTab* tab) {
    constexpr int kMaxNameChars = 28;
    TempStr name = tab ? path::GetBaseNameTemp(tab->filePath) : TempStr{};
    if (len(name) == 0) {
        return str::DupTemp(Tr("Save changes to existing PDF"));
    }
    int n = Utf8CodepointCount(name);
    if (n > kMaxNameChars) {
        int nEnd = kMaxNameChars / 2;
        int nStart = kMaxNameChars - nEnd - 1;
        Str start = Utf8SliceByCodepoints(name, 0, nStart);
        Str end = Utf8SliceByCodepoints(name, n - nEnd, nEnd);
        name = fmt("%s…%s", start, end);
    }
    return fmt(Tr("Save changes to %s").s, name);
}

// Closing a document frees the cached annotations before the next tab is
// known. Clear them now and refresh once the close has finished.
void ClearAnnotFilterAnnotations(MainWindow* win) {
    if (win && win->annotFilterToolbar) {
        ResetAnnotFilterList(win);
        PostForWindow(win, PostedRefreshAnnots, "RefreshAnnotFilterAnnots");
    }
}

void AnnotFilterTabChanged(MainWindow* win) {
    if (!IsFloatingAnnotListVisible(win)) {
        return;
    }
    // Keep the filter and the window, but no selection or pending action
    // from the previous document. Already loaded pages may have no callback.
    ResetAnnotFilterList(win);
    StartLoadingAnnotationsForUi(win->CurrentTab());
    RefreshAnnotFilterAnnotations(win);
}

void ToggleFloatingAnnotList(MainWindow* win) {
    if (!win) {
        return;
    }
    if (WindowTab* tab = win->CurrentTab()) {
        tab->pendingAutoOpenAnnotList = false;
    }
    if (IsFloatingAnnotListVisible(win)) {
        HideAnnotFilterWindow(win);
        return;
    }
    ShowAnnotFilterWindow(win);
}

void StartAutoOpenAnnotList(WindowTab* tab) {
    tab->pendingAutoOpenAnnotList = false;
    if (!gSettings->showAnnotationWindowOnOpen) {
        return;
    }

    MainWindow* win = tab->win;
    if (IsFloatingAnnotListVisible(win)) {
        HideAnnotFilterWindow(win);
    }
    if (!EngineSupportsAnnotations(tab->GetEngine())) {
        return;
    }

    tab->pendingAutoOpenAnnotList = true;
    StartLoadingAnnotationsForUi(tab);
    // The priority pages may already contain an annotation, with no callback pending.
    PostForTab(tab, MaybeAutoOpenAnnotList, "AutoOpenAnnotList");
}

void MaybeAutoOpenAnnotList(WindowTab* tab) {
    MainWindow* win = tab->win;
    if (!tab->pendingAutoOpenAnnotList || !IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab)) {
        return;
    }

    EngineBase* engine = tab->GetEngine();
    if (!gSettings->showAnnotationWindowOnOpen || !EngineSupportsAnnotations(engine)) {
        tab->pendingAutoOpenAnnotList = false;
        return;
    }

    Vec<Annotation*> annots;
    EngineMupdfGetLoadedAnnotations(engine, annots);
    if (len(annots) == 0) {
        tab->pendingAutoOpenAnnotList = !EngineMupdfAnnotsLoadDone(engine);
        return;
    }

    tab->pendingAutoOpenAnnotList = false;
    if (!IsFloatingAnnotListVisible(win)) {
        ShowAnnotFilterWindow(win);
    }
}

// for tests: AnnotationsWindowFollowPage, the row at the top of the list and
// what the first rows show after their type (the comment or the marked text)
TempStr AnnotFilterFollowStateTemp(AnnotFilterToolbarBase* f, int topRow) {
    str::Builder out;
    out.Append(fmt("follow=%d topRow=%d rowText=", gSettings->annotationsWindowFollowPage ? 1 : 0, topRow));
    int n = f ? std::min(len(f->visibleAnnots), 8) : 0;
    for (int i = 0; i < n; i++) {
        TempStr text = str::NormalizeWSTemp(AnnotListRowTextTemp(f->visibleAnnots[i]));
        out.Append(fmt(i > 0 ? "|%s" : "%s", str::ReplaceTemp(text, StrL("|"), StrL("/"))));
    }
    out.Append(StrL("\n"));
    return ToStrTemp(out);
}
