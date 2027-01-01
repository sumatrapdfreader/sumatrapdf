/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "gui/Dpi.h"
#include "base/File.h"
#include "base/UITask.h"
#include "base/Win.h"
#include <vssym32.h>

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"

#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "DisplayModel.h"
#include "Favorites.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "resource.h"
#include "Commands.h"
#include "Translations.h"
#include "Tabs.h"
#include "Menu.h"
#include "Accelerators.h"
#include "Theme.h"
#include "FilterHighlightDraw.h"
#include "PageThumbnails.h"
#include "SidebarPanel.h"
#include "SignatureUICommon.h"
#include "SignatureUI.h"
#include "LayersUI.h"
#include "TableOfContents.h"
#include "TableOfContentsCommon.h"
#include "MenuDefs.h"

// set tooltip for this item but only if the text isn't fully shown
// TODO: I might have lost something in translation
// returns false for a destination kind it doesn't know
static bool TocTooltipText(TocItem* tocItem, str::Builder& infotip) {
    IPageDestination* link = tocItem->dest;
    if (!link) {
        return true;
    }
    Str path = link->GetValue();
    if (len(path) == 0) {
        path = tocItem->title;
    }
    if (len(path) == 0) {
        return true;
    }
    const auto* k = link->GetKind();
    // TODO: TocItem from Chm contain other types
    // we probably shouldn't set TocItem::dest there
    if (k == kindDestinationScrollTo) {
        return true;
    }
    if (k == kindDestinationNone) {
        return true;
    }

    bool isOk = IsLaunchLinkKind(k) || (k == kindDestinationLaunchEmbedded) || (k == kindDestinationMupdf) ||
                (k == kindDestinationDjVu) || (k == kindDestinationAttachment) || (k == kindDestinationJsMenu) ||
                IsTocFavoriteDest(link);
    if (!isOk) {
        return false;
    }

    if (kindDestinationLaunchEmbedded == k || kindDestinationAttachment == k) {
        TempStr tmp = fmt(Tr("Attachment: %s").s, path);
        infotip.Append(tmp);
    } else {
        infotip.Append(path);
    }
    return true;
}

static void TocCustomizeTooltip(TreeView::GetTooltipEvent* ev) {
    TocItem* tocItem = (TocItem*)ev->treeItem;
    str::Builder infotip;
    bool isOk = TocTooltipText(tocItem, infotip);
    ReportIf(!isOk);
    if (len(infotip) == 0) {
        return;
    }
    auto* nm = ev->info;
    str::BufSet(nm->pszText, nm->cchTextMax, ToStr(infotip));
}

// Deferred TOC navigation must not hold raw TocItem* / IPageDestination*
// pointers: the TOC tree can be rebuilt or freed before the uitask runs
// (while tab->ctrl still matches), which caused UAF in HandleLink
// (crash 8bfe7adb1000001: EngineMupdf::HandleLink / dest->GetKind).

#if IS_DEBUG
bool TableOfContents_UnitTestSnapshotNamedDest() {
    PageDestination source;
    source.kind = kindDestinationScrollTo;
    source.pageNo = 1;
    source.rect = RectF(2, 3, 4, 5);
    source.zoom = 125;
    source.value = str::Dup(StrL("value"));
    source.name = str::Dup(StrL("https://sumatrapdf.md/issue-5842.html#target-heading"));

    IPageDestination* snapshot = SnapshotDestForDeferredNav(&source, 7);
    bool ok = snapshot && snapshot->GetKind() == kindDestinationScrollTo && PageDestGetPageNo(snapshot) == 1 &&
              snapshot->GetRect() == source.rect && snapshot->GetZoom() == source.zoom &&
              str::Eq(snapshot->GetValue(), source.value) && str::Eq(snapshot->GetName(), source.name);
    delete snapshot;
    return ok;
}

bool TableOfContents_UnitTestFavoriteTooltip() {
    TocItem* item = AllocTocItem(nullptr, StrL("My favorite"), 3);
    item->dest = NewTocFavoriteDest(StrL("3"), PointF(), 3);
    str::Builder infotip;
    bool ok = TocTooltipText(item, infotip) && str::Eq(ToStr(infotip), StrL("My favorite"));
    FreeTocItemRec(nullptr, item);
    return ok;
}
#endif

void GoToTocLink(GoToTocLinkData* d) {
    AutoDelete delData(d);

    auto* tab = d->tab;
    auto* ctrl = d->ctrl;

    // validate tab before dereferencing — it may have been freed
    // while this task was queued (e.g. user closed the tab/window)
    if (!IsWindowTabValid(tab)) {
        return;
    }
    MainWindow* win = tab->win;
    // destination snapshot is invalid if the DocController has been replaced
    if (!ctrl || !IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab) || tab->ctrl != ctrl) {
        return;
    }

    // make sure that the tree item that the user selected
    // isn't unselected in UpdateTocSelection right again
    win->tocKeepSelection = true;
    if (d->dest) {
        if (!FollowTocFavorite(win, d->dest)) {
            ctrl->HandleLink(d->dest, win->linkHandler);
        }
    } else if (d->pageNo > 0) {
        ctrl->GoToPage(d->pageNo, true);
    }
    win->tocKeepSelection = false;

    // when driven from the command palette the tree wasn't the source of the
    // navigation, so the page-based UpdateTocSelection was suppressed above and
    // the tree still shows the old item. Move the selection to this item now
    // (programmatic SelectItem doesn't re-navigate -- see TocTreeSelectionChanged).
    if (d->selectInTree && win->tocLoaded && win->tocTreeView) {
        TocTree* tree = tab->currToc;
        TocItem* tocItem = nullptr;
        if (tree && tree->root) {
            tocItem = FindTocItemByTitlePage(tree->root, d->title, d->pageNo);
        }
        if (tocItem) {
            TreeView* treeView = win->tocTreeView;
            HTREEITEM hi = treeView->GetHandleByTreeItem((TreeItem)tocItem);
            if (hi) {
                TreeView_EnsureVisible(treeView->hwnd, hi);
            }
            treeView->SelectItem((TreeItem)tocItem);
        }
    }
}

void ClearTocBox(MainWindow* win) {
    ClearPdfBookmarkSelection(win);
    if (!win->tocLoaded) {
        return;
    }

    // set tocLoaded to false before SetText("") because SetText triggers
    // EN_CHANGE synchronously which calls ApplyTocFilter() re-entrantly
    // and we need it to bail out early
    win->tocLoaded = false;

    win->tocTreeView->Clear();
    VecReset(win->tocMatchingItems);

    // clear filter state
    delete win->tocFilteredTree;
    win->tocFilteredTree = nullptr;
    if (win->tocFilterEdit) {
        win->tocFilterEdit->SetText(StrL(""));
    }

    win->currPageNo = 0;
}

// Fill win->tocMatchingItems with every entry that should look "current" for
// bestMatch: all TOC items on the same page, plus the ancestor chain (so a
// nested 6 / 6.1 / 6.1.1 path all highlight together). TreeView still has only
// one selection; extras are painted in OnTocCustomDraw when gShowAllMatchingTOC.
static void SetTocMultiHighlight(MainWindow* win, TreeView* treeView, TocItem* bestMatch) {
    Vec<TocItem*> next;
    if (gShowAllMatchingTOC && bestMatch && treeView) {
        // All bookmarks that point at the same page as the best match (the issue's
        // "subsequent" same-page entries that TreeView single-select cannot show).
        if (bestMatch->pageNo >= 1 && treeView->treeModel) {
            CollectTocItemsOnPage(treeView->treeModel, bestMatch->pageNo, next);
        }

        // Ancestor chain (chapter → section → subsection), including bestMatch.
        for (TocItem* p = bestMatch; p; p = p->parent) {
            if (!TocMatchingItemsContains(next, p)) {
                VecAppend(next, p);
            }
        }
    }

    // RelayoutFrame calls this on every resize. Re-invalidating an unchanged
    // set blanks the tree via WM_ERASEBKGND.
    if (TocMatchingItemsEq(win->tocMatchingItems, next)) {
        return;
    }
    win->tocMatchingItems = next;
    if (treeView && treeView->hwnd) {
        HwndInvalidate(treeView->hwnd, false);
    }
}

// TODO: I can't use TreeItem->IsExpanded() because it's not in sync with
// the changes user makes to TreeCtrl
static TocItem* FindVisibleParentTreeItem(TreeView* treeView, TocItem* ti) {
    if (!ti) {
        return nullptr;
    }
    while (true) {
        auto* parent = ti->parent;
        if (parent == nullptr) {
            // ti is a root node
            return ti;
        }
        if (treeView->IsExpanded((TreeItem)parent)) {
            return ti;
        }
        ti = parent;
    }
    return nullptr;
}

void UpdateTocSelection(MainWindow* win, int currPageNo) {
    if (win->pageThumbs && win->pageThumbs->active) {
        win->pageThumbs->SetCurrentPage(currPageNo);
    }
    auto* treeView = win->tocTreeView;
    if (!win->tocLoaded || !IsSidebarViewShown(win, SidebarView::Bookmarks) || !treeView) {
        return;
    }

    // Browser (WebView2) markdown/HTML docs render a whole file as a single
    // "page" and we can't detect which heading is scrolled into view, so a
    // page-based update would select/highlight every heading in the file. Skip
    // it and leave the TOC selection wherever the user's last click put it.
    if (win->ctrl && win->ctrl->AsMarkdown()) {
        return;
    }

    TocItem* item = nullptr;
    if (win->ctrl && win->ctrl->HasChapters()) {
        item = TreeItemForChapter(treeView->treeModel, win->ctrl->CurrentLocation().chapter, currPageNo);
    }
    if (!item) {
        item = TreeItemForPageNo(treeView->treeModel, currPageNo);
    }
    if (win->tocKeepSelection) {
        // the tree selection is deliberately left alone: the user clicked a
        // bookmark and GoToTocLink set tocKeepSelection so the page change
        // doesn't move the selection off it. The multi-match "current page"
        // highlight is a different thing though and must still follow the page,
        // otherwise the previous page's highlight stays until the sidebar is
        // rebuilt.
        SetTocMultiHighlight(win, treeView, item);
        return;
    }

    // only select the items that are visible i.e. are top nodes or
    // children of expanded node
    TreeItem toSelect = (TreeItem)FindVisibleParentTreeItem(treeView, item);
    treeView->SelectItem(toSelect);
    SetTocMultiHighlight(win, treeView, item);
}

static bool HasTocFilter(MainWindow* win);

// expand the table of contents tree down to the entry matching the current
// page, then select and scroll to it (issue #1998, like Explorer's
// "Expand to current folder")
void ExpandTocToCurrentPage(MainWindow* win) {
    if (!win || !win->IsDocLoaded()) {
        return;
    }
    // make sure the bookmarks (table of contents) are showing
    ShowSidebarView(win, SidebarView::Bookmarks);
    if (!win->tocLoaded || !IsSidebarViewShown(win, SidebarView::Bookmarks)) {
        return;
    }
    TreeView* treeView = win->tocTreeView;
    WindowTab* tab = win->CurrentTab();
    TocTree* toc = tab ? tab->currToc : nullptr;
    if (!toc) {
        return;
    }
    int currPageNo = win->ctrl->CurrentPageNo();
    TocItem* item = nullptr;
    if (win->ctrl->HasChapters()) {
        // unresolved chaptered items keep pageNo == -1; match by chapter first
        item = TreeItemForChapter(toc, win->ctrl->CurrentLocation().chapter, currPageNo);
    }
    if (!item) {
        item = TreeItemForPageNo(toc, currPageNo);
    }
    if (!item) {
        return;
    }
    // a filter can hide the item
    if (HasTocFilter(win)) {
        win->tocFilterEdit->SetText(StrL(""));
    }
    if (treeView->treeModel != toc) {
        TocFilterChanged(win);
    }
    HTREEITEM hi = treeView->GetHandleByTreeItem((TreeItem)item);
    if (!hi) {
        return;
    }
    // TreeView_EnsureVisible expands any collapsed ancestors and scrolls the
    // item into view, which is exactly the "expand to current page" behavior
    TreeView_EnsureVisible(treeView->hwnd, hi);
    treeView->SelectItem((TreeItem)item);
    SetTocMultiHighlight(win, treeView, item);
    HwndSetFocus(treeView->hwnd);
}

static void UpdateDocTocExpansionStateRecur(TreeView* treeView, Vec<int>& tocState, TocItem* tocItem) {
    while (tocItem) {
        // items without children cannot be toggled
        if (tocItem->child) {
            // Query loaded items; unloaded ones retain their saved model state.
            bool isExpanded = tocItem->IsExpanded();
            if (tocItem->userData) {
                isExpanded = treeView->IsExpanded((TreeItem)tocItem);
            }
            bool wasToggled = isExpanded != tocItem->isOpenDefault;
            if (wasToggled) {
                VecAppend(tocState, tocItem->id);
            }
            UpdateDocTocExpansionStateRecur(treeView, tocState, tocItem->child);
        }
        tocItem = tocItem->next;
    }
}

void UpdateTocExpansionState(Vec<int>& tocState, TreeView* treeView, TocTree* docTree) {
    if (treeView->treeModel != docTree) {
        // CrashMe();
        return;
    }
    VecReset(tocState);
    TocItem* tocItem = docTree->root->child;
    UpdateDocTocExpansionStateRecur(treeView, tocState, tocItem);
}

static void SaveAttachment(WindowTab* tab, Str fileName, int attachmentNo) {
    EngineBase* engine = tab->AsFixed()->GetEngine();
    Str data = EngineMupdfLoadAttachment(engine, attachmentNo);
    if (len(data) == 0) {
        return;
    }
    TempStr dir = path::GetDirTemp(tab->filePath);
    fileName = path::GetBaseNameTemp(fileName);
    TempStr dstPath = path::JoinTemp(dir, fileName);
    SaveDataToFile(tab->win->hwndFrame, dstPath, data);
    str::Free(data);
}

static void OpenEmbeddedFile(WindowTab* tab, IPageDestination* dest) {
    ReportIf(!tab || !dest);
    if (!tab || !dest) {
        return;
    }
    MainWindow* win = tab->win;
    PageDestinationFile* destFile = (PageDestinationFile*)dest;
    Str path = destFile->path;
    Str tabPath = tab->filePath;
    if (!str::StartsWith(path, tabPath)) {
        return;
    }
    LoadArgs args(path, win);
    args.activateExisting = true;
    args.activateExistingInWindow = true;
    LoadDocument(&args);
}

static void SaveEmbeddedFile(WindowTab* tab, Str srcPath, Str fileName) {
    Str data = LoadEmbeddedPDFFile(srcPath);
    if (len(data) == 0) {
        // TODO: show an error message
        return;
    }
    TempStr dir = path::GetDirTemp(tab->filePath);
    fileName = path::GetBaseNameTemp(fileName);
    TempStr dstPath = path::JoinTemp(dir, fileName);
    SaveDataToFile(tab->win->hwndFrame, dstPath, data);
    str::Free(data);
}

// Expand outline nodes whose depth is < maxDepth (depth 1 = top-level rows).
// Call after a full collapse so the tree ends at exactly that level.
static void TocExpandItemsToDepth(HWND hwnd, HTREEITEM item, int depth, int maxDepth) {
    while (item) {
        if (depth < maxDepth) {
            TreeView_Expand(hwnd, item, TVE_EXPAND);
            HTREEITEM child = TreeView_GetChild(hwnd, item);
            if (child) {
                TocExpandItemsToDepth(hwnd, child, depth + 1, maxDepth);
            }
        }
        item = TreeView_GetNextSibling(hwnd, item);
    }
}

// Expand outline only through `level` (1 = top-level rows collapsed, 2 = expand
// top-level once, 3 = two levels deep). Issue #5239.
static void TocExpandToLevel(TreeView* tv, int level) {
    if (!tv || !tv->hwnd || level < 1) {
        return;
    }
    HWND hwnd = tv->hwnd;
    tv->SuspendRedraw();
    HTREEITEM root = TreeView_GetRoot(hwnd);
    TreeViewExpandRecursively(hwnd, root, TVE_COLLAPSE, false);
    if (level > 1) {
        TocExpandItemsToDepth(hwnd, root, 1, level);
    }
    tv->ResumeRedraw();
}

// Collapse all; if there is a single top-level entry with children (typical
// Word-export TOC), expand it one level so Collapse All is useful (#5239).
static void TocCollapseAll(TreeView* tv) {
    if (!tv || !tv->hwnd) {
        return;
    }
    TocExpandToLevel(tv, 1);
    HWND hwnd = tv->hwnd;
    HTREEITEM root = TreeView_GetRoot(hwnd);
    if (root && !TreeView_GetNextSibling(hwnd, root) && tv->treeModel->ChildCount(tv->GetTreeItemByHandle(root)) > 0) {
        TreeView_Expand(hwnd, root, TVE_EXPAND);
    }
}

// Collapse every outline row that shares the parent of `ti` (same nesting level
// / siblings). If `ti` is null, use the current selection; if still none, all
// top-level rows. Issue #1895.
static void TocCollapseSameLevel(TreeView* tv, TreeItem ti) {
    if (!tv || !tv->hwnd) {
        return;
    }
    HWND hwnd = tv->hwnd;
    HTREEITEM hItem = TreeModel::kNullItem != ti ? tv->GetHandleByTreeItem(ti) : nullptr;
    if (!hItem) {
        hItem = TreeView_GetSelection(hwnd);
    }
    HTREEITEM first = nullptr;
    if (hItem) {
        HTREEITEM parent = TreeView_GetParent(hwnd, hItem);
        first = parent ? TreeView_GetChild(hwnd, parent) : TreeView_GetRoot(hwnd);
    } else {
        first = TreeView_GetRoot(hwnd);
    }
    if (!first) {
        return;
    }
    tv->SuspendRedraw();
    for (HTREEITEM sibling = first; sibling; sibling = TreeView_GetNextSibling(hwnd, sibling)) {
        if (TreeView_GetChild(hwnd, sibling)) {
            TreeView_Expand(hwnd, sibling, TVE_COLLAPSE);
        }
    }
    tv->ResumeRedraw();
}

// Expand or collapse `ti` and everything under it, leaving other chapters alone.
static void TocSetChapterExpanded(TreeView* tv, TreeItem ti, uint flag) {
    if (!tv || !tv->hwnd) {
        return;
    }
    HTREEITEM hItem = tv->GetHandleByTreeItem(ti);
    if (!hItem) {
        return;
    }
    tv->SuspendRedraw();
    TreeViewExpandRecursively(tv->hwnd, hItem, flag, true);
    tv->ResumeRedraw();
}

static void TocContextMenu(ContextMenuEvent* ev) {
    MainWindow* win = FindMainWindowByHwnd(ev->w->hwnd);
    if (!win || !win->ctrl) {
        return;
    }
    DocController* ctrl = win->ctrl;
    Str filePath = ctrl->GetFilePath();

    Point pt{};

    TreeItem ti = GetOrSelectTreeItemAtPos(ev, pt);
    if (ti == TreeModel::kNullItem) {
        pt = {ev->mouseScreen.x, ev->mouseScreen.y};
    }
    int pageNo = 0;
    TocItem* dti = (TocItem*)ti;
    if (len(win->tocBookmarkSelection) && !IsPdfBookmarkSelected(win, dti)) {
        ClearPdfBookmarkSelection(win);
        InvalidateRect(win->tocTreeView->hwnd, nullptr, FALSE);
    }
    IPageDestination* dest = dti ? dti->dest : nullptr;
    if (dest) {
        pageNo = PageDestGetPageNo(dti->dest);
    }

    WindowTab* tab = win->CurrentTab();
    HMENU popup = BuildMenuFromDef(menuDefContextToc, CreatePopupMenu(), nullptr);
    int bookmarkRevision = tab ? EnginePdfBookmarkRevision(tab->GetEngine()) : 0;
    for (int i = 0; i < gPdfBookmarkCmdsCount; i++) {
        int cmd = gPdfBookmarkCmds[i];
        if (!CanEditPdfBookmark(win, dti, cmd)) {
            MenuRemove(popup, cmd);
        }
    }
    if (!dti || !dti->child) {
        MenuRemove(popup, CmdTocExpandChapter);
        MenuRemove(popup, CmdTocCollapseChapter);
    }

    Str path;
    Str fileName;
    Kind destKind = dest ? dest->GetKind() : nullptr;

    // TODO: this is pontentially not used at all
    if (destKind == kindDestinationLaunchEmbedded) {
        auto* embeddedFile = (PageDestinationFile*)dest;
        // this is a path to a file on disk, e.g. a path to opened PDF
        // with the embedded stream number
        path = embeddedFile->path;
        // this is name of the file as set inside PDF file
        fileName = dest->GetName();
        bool canOpenEmbedded = str::EndsWithI(fileName, StrL(".pdf"));
        if (!canOpenEmbedded) {
            MenuRemove(popup, CmdOpenEmbeddedPDF);
        }
    } else {
        // TODO: maybe move this to BuildMenuFromMenuDef
        MenuRemove(popup, CmdSaveEmbeddedFile);
        MenuRemove(popup, CmdOpenEmbeddedPDF);
    }

    int attachmentNo = -1;
    if (destKind == kindDestinationAttachment) {
        auto* attachment = (PageDestination*)dest;
        // this is a path to a file on disk, e.g. a path to opened PDF
        // with the embedded stream number
        path = attachment->value;
        // this is name of the file as set inside PDF file
        fileName = dest->GetName();
        attachmentNo = attachment->attachmentNo;
        bool canOpenEmbedded = str::EndsWithI(fileName, StrL(".pdf"));
        if (!canOpenEmbedded) {
            MenuRemove(popup, CmdOpenAttachment);
        }
    } else {
        // TODO: maybe move this to BuildMenuFromMenuDef
        MenuRemove(popup, CmdSaveAttachment);
        MenuRemove(popup, CmdOpenAttachment);
    }

    if (pageNo > 0) {
        bool isBookmarked = IsPageInFavorites(filePath, pageNo, win->ctrl);

        TempStr addText;
        TempStr delText;
        if (win->ctrl->HasChapters()) {
            Location loc = win->ctrl->LocationFromPageNo(pageNo);
            addText = fmt(Tr("Add Chapter %d Page %d to Favorites").s, loc.chapter, loc.page);
            delText = fmt(Tr("Remove Chapter %d Page %d from Favorites").s, loc.chapter, loc.page);
        } else {
            TempStr pageLabel = win->ctrl->GetPageLabelTemp(pageNo);
            addText = fmt(Tr("Add Page %s to Favorites").s, pageLabel);
            delText = fmt(Tr("Remove Page %s from Favorites").s, pageLabel);
        }

        if (isBookmarked) {
            MenuRemove(popup, CmdFavoriteAdd);
            MenuSetText(popup, CmdFavoriteDel, delText);
        } else {
            MenuRemove(popup, CmdFavoriteDel);
            TempStr s = AppendAccelKeyToMenuStringTemp(addText, CmdFavoriteAdd);
            MenuSetText(popup, CmdFavoriteAdd, s);
        }
    } else {
        MenuRemove(popup, CmdFavoriteAdd);
        MenuRemove(popup, CmdFavoriteDel);
    }
    RemoveBadMenuSeparators(popup);
    uint flags = TPM_RETURNCMD | TPM_RIGHTBUTTON;
    int cmd = TrackPopupMenu(popup, flags, pt.x, pt.y, 0, win->hwndFrame, nullptr);
    DestroyMenu(popup);
    // the menu runs a message loop: DDE or a reload can close or replace the
    // document meanwhile, freeing filePath, dti, dest and tab
    if (!IsMainWindowValidAndNotClosing(win) || win->ctrl != ctrl || win->CurrentTab() != tab) {
        return;
    }
    if (IsPdfBookmarkCommand(cmd)) {
        if (tab && bookmarkRevision == EnginePdfBookmarkRevision(tab->GetEngine())) {
            RunPdfBookmarkCommand(win, dti, cmd);
        }
        return;
    }
    switch (cmd) {
        case CmdExpandAll:
            win->tocTreeView->ExpandAll();
            break;
        case CmdCollapseAll:
            TocCollapseAll(win->tocTreeView);
            break;
        case CmdTocExpandToLevel1:
            TocExpandToLevel(win->tocTreeView, 1);
            break;
        case CmdTocExpandToLevel2:
            TocExpandToLevel(win->tocTreeView, 2);
            break;
        case CmdTocExpandToLevel3:
            TocExpandToLevel(win->tocTreeView, 3);
            break;
        case CmdTocCollapseSameLevel:
            TocCollapseSameLevel(win->tocTreeView, ti);
            break;
        case CmdTocExpandChapter:
            TocSetChapterExpanded(win->tocTreeView, ti, TVE_EXPAND);
            break;
        case CmdTocCollapseChapter:
            TocSetChapterExpanded(win->tocTreeView, ti, TVE_COLLAPSE);
            break;
        case CmdExpandToCurrentPage:
            ExpandTocToCurrentPage(win);
            break;
        case CmdFavoriteAdd:
            AddFavoriteFromToc(win, dti);
            break;
        case CmdFavoriteDel:
            DelFavorite(filePath, pageNo, win->ctrl);
            break;
        case CmdSaveEmbeddedFile: {
            SaveEmbeddedFile(tab, path, fileName);
        } break;
        case CmdOpenEmbeddedPDF:
            // TODO: maybe also allow for a fileName hint
            OpenEmbeddedFile(tab, dest);
            break;
        case CmdSaveAttachment: {
            SaveAttachment(tab, fileName, attachmentNo);
            break;
        }
        case CmdOpenAttachment: {
            OpenAttachment(tab, fileName, attachmentNo);
        }
    }
}

static void OnTocCustomDraw(TreeView::CustomDrawEvent* /*ev*/);

static void OnTocMeasureLines(TreeView::MeasureLinesEvent* ev);

void LoadTocTree(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        ReportIf(true);
        return;
    }

    if (win->tocLoaded && win->tocTreeView && win->tocTreeView->treeModel) {
        return;
    }

    // clear filter when loading new toc
    // null out currToc first so that SetText("") callback doesn't use stale pointer
    delete win->tocFilteredTree;
    win->tocFilteredTree = nullptr;
    tab->currToc = nullptr;
    if (win->tocFilterEdit) {
        win->tocFilterEdit->SetText(StrL(""));
    }

    auto* tocTree = LoadSidebarToc(tab);
    if (!tocTree || !tocTree->root || !tocTree->root->child) {
        return;
    }

    tab->currToc = tocTree;
    win->tocLoaded = true;

    // consider a ToC tree right-to-left if a more than half of the
    // alphabetic characters are in a right-to-left script
    int l2r = 0, r2l = 0;
    TocItem* first = tocTree->root->child;
    TocItem* outline = HasTocFavoritesGroup(tocTree) ? first->next : first;
    GetLeftRightCounts(outline ? outline : first, l2r, r2l);
    bool isRTL = r2l > l2r;

    TreeView* treeView = win->tocTreeView;
    HWND hwnd = treeView->hwnd;
    HwndSetRtl(hwnd, isRTL);

    UpdateControlsColors(win);
    SetInitialExpandState(tocTree->root, tab->tocState);
    AutoExpandTopLevelItems(outline);

    treeView->onCustomDraw = MkFunc1Void(OnTocCustomDraw);
    treeView->onMeasureLines = MkFunc1Void(OnTocMeasureLines);
    treeView->SetWrapText(gSettings->tocWrapText);
    treeView->SetTreeModel(tocTree);
    if (SidebarPanel* p = SidebarPanelShowing(win, SidebarView::Bookmarks)) {
        RelayoutSidebarPanel(p);
    }
}

// TreeView items inserted while the sidebar is hidden or 0-sized stay blank
// until the native control is rebuilt at a real size (resize used to unstick it).
void RefreshTocTreeIfNeeded(MainWindow* win) {
    if (!win || !win->tocLoaded || !win->tocTreeView) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->currToc || !tab->currToc->root) {
        return;
    }
    SidebarPanel* p = SidebarPanelShowing(win, SidebarView::Bookmarks);
    if (!p || HwndClientRect(p->hwnd).IsEmpty() || !HwndIsVisible(p->hwnd)) {
        return;
    }
    win->tocTreeView->SetTreeModel(tab->currToc);
}

// The controller swapped in a different TocTree (the markdown / html TOC is
// built in the background, see MarkdownModel). Show the new one, keeping the
// selection on the same entry when it's still there.
// Must not return while anything still points into the old tree: the caller
// deletes it as soon as we're done.
void ReloadTocTree(WindowTab* tab) {
    MainWindow* win = tab ? tab->win : nullptr;
    if (!win) {
        return;
    }
    // the tree view only ever shows the current tab; another tab picks up the
    // new tree when it's switched to
    if (!IsCurrentTab(win, tab) || !win->tocLoaded) {
        tab->currToc = nullptr;
        return;
    }

    // the items are about to be freed, so remember the selection the way the
    // user sees it rather than by pointer
    TreeView* treeView = win->tocTreeView;
    TempStr selTitle;
    int selPageNo = 0;
    if (treeView) {
        auto* sel = (TocItem*)treeView->GetSelection();
        if (sel) {
            selTitle = str::DupTemp(sel->title);
            selPageNo = sel->pageNo;
        }
    }
    int currPageNo = win->currPageNo;

    ClearTocBox(win);
    win->currPageNo = currPageNo;
    LoadTocTree(win);

    if (!treeView || !tab->currToc) {
        return;
    }
    TocItem* toSelect = nullptr;
    if (selTitle) {
        toSelect = FindTocItemByTitleAndPage(tab->currToc->root, selTitle, selPageNo);
    }
    if (toSelect) {
        treeView->SelectItem((TreeItem)toSelect);
        SetTocMultiHighlight(win, treeView, toSelect);
        return;
    }
    // nothing matched (or nothing was selected): fall back to the current page
    UpdateTocSelection(win, currPageNo);
}

void RefreshTocFavorites(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->ctrl || (!win->tocLoaded && !IsSidebarViewShown(win, SidebarView::Bookmarks))) {
        return;
    }
    FileState* fs = GetFavByFilePath(tab->ctrl->GetFilePath());
    if (!HasTocFavoritesGroup(tab->sidebarToc) && (!fs || len(*fs->favorites) == 0)) {
        return;
    }
    if (tab->currToc) {
        UpdateTocExpansionState(tab->tocState, win->tocTreeView, tab->currToc);
    }
    TempStr filter = win->tocFilterEdit ? win->tocFilterEdit->GetTextTemp() : Str{};
    ReloadTocTree(tab);
    if (len(filter) && win->tocFilterEdit && win->tocLoaded) {
        win->tocFilterEdit->SetText(filter);
    }
}

// TODO: use https://docs.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-getobject?redirectedfrom=MSDN
// to get LOGFONT from existing font and then create a derived font
static PlatformFont* UpdateFont(HDC hdc, int fontFlags) {
    bool italic = bit::IsSet(fontFlags, kFontBitItalic);
    bool bold = bit::IsSet(fontFlags, kFontBitBold);
    PlatformFont* font = GetAppTreeFontEx(bold, italic);
    SelectObject(hdc, font->GetHFont());
    return font;
}

static void GetTocFilterWords(MainWindow* win, StrVec& wordsOut) {
    wordsOut.Reset();
    if (!win || !win->tocFilterEdit) {
        return;
    }
    TempStr filter = win->tocFilterEdit->GetTextTemp();
    if (filter) {
        SplitFilterToWords(filter, wordsOut);
    }
}

static bool HasTocFilter(MainWindow* win) {
    StrVec words;
    GetTocFilterWords(win, words);
    return len(words) > 0;
}

constexpr int kTocPageGapDx = 8;
// titleRect.Inflate(-2, -1) in DrawTocItemPostPaint
constexpr int kTocTitleInsetDx = 4;
// a pathological title doesn't get an unbounded row
constexpr int kTocMaxLines = 20;

// the width the page number takes at the right of a bookmark, with its gap
static int TocPageReserveDx(MainWindow* win, TocItem* tocItem, Gfx& gfx, PlatformFont* font) {
    if (!gSettings->showTocPageNumbers || !win || !win->ctrl || tocItem->pageNo <= 0) {
        return 0;
    }
    TempStr label = win->ctrl->GetPageLabelTemp(tocItem->pageNo);
    if (len(label) == 0) {
        return 0;
    }
    return gfx.MeasureText(label, font).dx + DpiScale(kTocPageGapDx);
}

// TocWrapText (#1139): the rows a bookmark's title wraps to, next to its page number
static void OnTocMeasureLines(TreeView::MeasureLinesEvent* ev) {
    TocItem* tocItem = (TocItem*)ev->treeItem;
    TreeView* tv = ev->treeView;
    if (!tocItem || len(tocItem->title) == 0) {
        return;
    }
    MainWindow* win = FindMainWindowByHwnd(tv->hwnd);
    HDC hdc = GetDC(tv->hwnd);
    PlatformFont* font = tocItem->fontFlags != 0 ? UpdateFont(hdc, tocItem->fontFlags) : tv->GetFont();
    GfxHdc gfx(hdc);
    int dx = ev->availDx - kTocTitleInsetDx - TocPageReserveDx(win, tocItem, gfx, font);
    int lineDy = gfx.MeasureText(StrL("Ag"), font).dy;
    if (dx > 0 && lineDy > 0) {
        int textDy = HdcMeasureText(hdc, tocItem->title, dx, DT_WORDBREAK | DT_NOPREFIX, font->GetHFont()).dy;
        // rows are rowDy tall, lines lineDy; the first line is centered in its row
        int rowDy = std::max(TreeView_GetItemHeight(tv->hwnd), 1);
        int needDy = textDy + std::max(rowDy - lineDy, 0);
        ev->lines = limitValue((needDy + rowDy - 1) / rowDy, 1, kTocMaxLines);
    }
    ReleaseDC(tv->hwnd, hdc);
}

// POSTPAINT: redraw title (optional filter highlight), optional right-aligned
// page label, and multi-match "current page" highlight (issue #4642).
static void DrawTocItemPostPaint(TreeView::CustomDrawEvent* ev, MainWindow* win) {
    TocItem* tocItem = (TocItem*)ev->treeItem;
    if (!tocItem || len(tocItem->title) == 0) {
        return;
    }

    TreeView* tv = ev->treeView;
    Rect labelRect{};
    if (!tv->GetItemRect(ev->treeItem, true, labelRect)) {
        return;
    }
    Rect itemRect{};
    tv->GetItemRect(ev->treeItem, false, itemRect);

    NMTVCUSTOMDRAW* tvcd = ev->nm;
    HDC hdc = tvcd->nmcd.hdc;
    NMCUSTOMDRAW* cd = &tvcd->nmcd;
    if (cd->rc.right <= cd->rc.left || cd->rc.bottom <= cd->rc.top) {
        return;
    }

    // POSTPAINT often omits CDIS_SELECTED; also check the control selection.
    bool isTreeSelected = (cd->uItemState & CDIS_SELECTED) != 0;
    if (!isTreeSelected) {
        HTREEITEM hSel = TreeView_GetSelection(tv->hwnd);
        HTREEITEM hItem = tv->GetHandleByTreeItem(ev->treeItem);
        isTreeSelected = hSel && hItem && hSel == hItem;
    }
    if (len(win->tocBookmarkSelection)) {
        isTreeSelected = IsPdfBookmarkSelected(win, tocItem);
    }
    bool isMultiMatch = TocItemIsMultiHighlight(win, tocItem);
    // Treat multi-match rows like selected for fill/text colors so every
    // current bookmark is visible, not only the TreeView selection.
    bool isSelected = isTreeSelected || isMultiMatch;
    // Focus ring / highlight-text only for the real tree selection.
    bool hasFocus = isTreeSelected && (GetFocus() == tv->hwnd);
    Color bgCol, txtCol;
    ResolveTreeFilterItemColors(tv->bgColor, tv->textColor, isSelected, hasFocus, &bgCol, &txtCol);
    txtCol = TocItemTextColor(tocItem, bgCol, txtCol, hasFocus);

    // check win->ctrl directly, not IsDocLoaded(): a paint can arrive while
    // win->ctrl and CurrentTab()->ctrl transiently disagree (tab close/switch,
    // pending load) and IsDocLoaded() asserts on that mismatch
    bool showPage = gSettings->showTocPageNumbers && win && win->ctrl && tocItem->pageNo > 0;
    TempStr pageLabel{};
    if (showPage) {
        pageLabel = win->ctrl->GetPageLabelTemp(tocItem->pageNo);
        if (len(pageLabel) == 0) {
            showPage = false;
        }
    }

    StrVec words;
    GetTocFilterWords(win, words);
    bool filterActive = len(words) > 0;

    // Always repaint selected / multi-match rows so themed selection colors
    // replace Explorer's light inactive-selection face (issue #5848). Also
    // when page numbers or filter bars need drawing.
    // a wrapped title is several rows the tree only draws the first line of
    bool isWrapped = tv->wrapText && labelRect.dy > TreeView_GetItemHeight(tv->hwnd);
    if (!showPage && !filterActive && !isSelected && !isWrapped) {
        return;
    }

    // Label area extends to the visible right edge so the page number stays
    // right-aligned against the sidebar, not under a long title.
    RECT drawRc = ToRECT(labelRect);
    drawRc.right = std::min(itemRect.x + itemRect.dx, (int)cd->rc.right);
    if (drawRc.right <= drawRc.left) {
        return;
    }

    PlatformFont* font = tv->GetFont();
    if (tocItem->fontFlags != 0) {
        font = UpdateFont(hdc, tocItem->fontFlags);
    }
    GfxHdc gfx(hdc);

    Size pageSize{};
    int pageReserve = 0;
    if (showPage) {
        if (len(pageLabel) > 0) {
            pageSize = gfx.MeasureText(pageLabel, font);
            pageReserve = pageSize.dx + DpiScale(kTocPageGapDx);
        } else {
            showPage = false;
        }
    }
    // the page number and a title's first line sit in the first row
    int rowDy = isWrapped ? TreeView_GetItemHeight(tv->hwnd) : 0;

    Rect drawRect = ToRect(drawRc);
    gfx.FillRect(drawRect, bgCol);
    // Restore the Explorer hover background we just cleared along with the native
    // title. Use the whole row for the theme bounds but leave the tree glyphs alone.
    if (!isSelected && (cd->uItemState & CDIS_HOT)) {
        if (HTHEME theme = OpenThemeData(tv->hwnd, L"TreeView")) {
            RECT row = ToRECT(itemRect);
            DrawThemeBackground(theme, hdc, TVP_TREEITEM, TREIS_HOT, &row, &drawRc);
            CloseThemeData(theme);
        }
    }

    Rect titleRect = drawRect;
    titleRect.dx = std::max(0, titleRect.dx - pageReserve);
    titleRect.Inflate(-2, -1);

    if (isWrapped) {
        int lineDy = gfx.MeasureText(StrL("Ag"), font).dy;
        int pad = std::max(0, (rowDy - lineDy) / 2);
        Rect wrapRect = {titleRect.x, drawRect.y + pad, titleRect.dx, drawRect.dy - pad};
        gfx.DrawText(tocItem->title, wrapRect, gfxTextWrap | gfxTextEllipsis, font, txtCol);
    } else if (filterActive) {
        DrawTreeItemFilterHighlight(&gfx, titleRect, tocItem->title, words, bgCol, txtCol, font, false);
    } else {
        gfx.DrawText(tocItem->title, titleRect, gfxTextVCenter | gfxTextEllipsis, font, txtCol);
    }

    if (showPage && len(pageLabel) > 0) {
        Rect pageRect = drawRect;
        if (isWrapped) {
            pageRect.dy = rowDy;
        }
        pageRect.Inflate(-2, -1);
        int right = pageRect.x + pageRect.dx;
        pageRect.x = std::max(pageRect.x, right - pageSize.dx);
        pageRect.dx = right - pageRect.x;
        // Slightly muted vs title when not selected (keeps numbers secondary).
        Color pageCol = txtCol;
        if (!(isTreeSelected && hasFocus)) {
            pageCol =
                MkRgb((GetRValue(txtCol) * 2 + GetRValue(bgCol)) / 3, (GetGValue(txtCol) * 2 + GetGValue(bgCol)) / 3,
                      (GetBValue(txtCol) * 2 + GetBValue(bgCol)) / 3);
        }
        gfx.DrawText(pageLabel, pageRect, gfxTextVCenter | gfxTextRight, font, pageCol);
    }

    if ((cd->uItemState & CDIS_FOCUS) && isTreeSelected && hasFocus) {
        gfx.DrawFocusRect(drawRect);
    }
}

// https://docs.microsoft.com/en-us/windows/win32/controls/about-custom-draw
// https://docs.microsoft.com/en-us/windows/win32/api/commctrl/ns-commctrl-nmtvcustomdraw
void OnTocCustomDraw(TreeView::CustomDrawEvent* ev) {
    ev->result = CDRF_DODEFAULT;
    NMTVCUSTOMDRAW* tvcd = ev->nm;
    NMCUSTOMDRAW* cd = &(tvcd->nmcd);

    if (cd->dwDrawStage == CDDS_PREPAINT) {
        ev->result = CDRF_NOTIFYITEMDRAW;
        return;
    }

    MainWindow* win = FindMainWindowByHwnd(ev->treeView->hwnd);
    bool filterActive = HasTocFilter(win);
    bool showPageNumbers = gSettings->showTocPageNumbers;
    bool multiHighlight = gShowAllMatchingTOC && win && len(win->tocMatchingItems) > 0;

    if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
        TocItem* tocItem = (TocItem*)ev->treeItem;
        if (!tocItem) {
            return;
        }
        TreeView* tv = ev->treeView;
        bool isTreeSelected = (cd->uItemState & CDIS_SELECTED) != 0;
        if (!isTreeSelected) {
            HTREEITEM hSel = TreeView_GetSelection(tv->hwnd);
            HTREEITEM hItem = tv->GetHandleByTreeItem(ev->treeItem);
            isTreeSelected = hSel && hItem && hSel == hItem;
        }
        if (win && len(win->tocBookmarkSelection)) {
            cd->uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS);
            isTreeSelected = IsPdfBookmarkSelected(win, tocItem);
        }
        bool isMultiMatch = TocItemIsMultiHighlight(win, tocItem);
        bool isSelected = isTreeSelected || isMultiMatch;
        bool hasFocus = isTreeSelected && (GetFocus() == tv->hwnd);

        LRESULT res = 0;
        if (isSelected || tocItem->color != kColorUnset) {
            Color bgCol, txtCol;
            ResolveTreeFilterItemColors(tv->bgColor, tv->textColor, isSelected, hasFocus, &bgCol, &txtCol);
            tvcd->clrText = TocItemTextColor(tocItem, bgCol, txtCol, hasFocus);
            if (isSelected) {
                // We paint the selection from the label onward. Suppress Explorer's
                // hot state too, or its highlight survives only in the indent.
                tvcd->clrTextBk = bgCol;
                cd->uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS | CDIS_HOT);
                res |= CDRF_NEWFONT;
            }
        }
        if (tocItem->fontFlags != 0) {
            UpdateFont(cd->hdc, tocItem->fontFlags);
            res |= CDRF_NEWFONT;
        }
        // POSTPAINT: selection colors (issue #5848), page numbers, filter, multi-match.
        bool needPost = isSelected || filterActive || (showPageNumbers && tocItem->pageNo > 0) ||
                        (multiHighlight && isMultiMatch) || tv->wrapText;
        if (needPost) {
            res |= CDRF_NOTIFYPOSTPAINT;
        }
        ev->result = res;
        return;
    }

    if (cd->dwDrawStage == CDDS_ITEMPOSTPAINT) {
        if (win) {
            DrawTocItemPostPaint(ev, win);
        }
        ev->result = CDRF_DODEFAULT;
        return;
    }
}

// set when a mouse click changed the tree selection (handled by
// TocTreeSelectionChanged), so the NM_CLICK that follows doesn't navigate again
static bool gTocSelChangedByMouseClick = false;

static void TocTreeClick(TreeView::ClickEvent* ev) {
    bool handledBySelChange = gTocSelChangedByMouseClick;
    gTocSelChangedByMouseClick = false;
    // A normal click changes the selection and is handled by
    // TocTreeSelectionChanged. Clicking the item that is already selected fires
    // no selection-change notification, so handle that here to let the user
    // re-click the current bookmark to jump back to its page (#2465).
    if (ev->isDblClick || !ev->treeItem || handledBySelChange) {
        return;
    }
    MainWindow* win = FindMainWindowByHwnd(ev->treeView->hwnd);
    if (!win) {
        ReportIf(true);
        return;
    }
    GoToTocTreeItem(win, (TocItem*)ev->treeItem, true);
}

static void TocTreeSelectionChanged(TreeView::SelectionChangedEvent* ev) {
    MainWindow* win = FindMainWindowByHwnd(ev->treeView->hwnd);
    if (!win) {
        ReportIf(true);
        return;
    }

    // When the focus is set to the toc window the first item in the treeview is automatically
    // selected and a TVN_SELCHANGEDW notification message is sent with the special code pnmtv->action ==
    // 0x00001000. We have to ignore this message to prevent the current page to be changed.
    // The case pnmtv->action==TVC_UNKNOWN is ignored because
    // it corresponds to a notification sent by
    // the function TreeView_DeleteAllItems after deletion of the item.
    bool shouldHandle = ev->byKeyboard || ev->byMouse;
    if (!shouldHandle) {
        return;
    }
    if (len(win->tocBookmarkSelection)) {
        ClearPdfBookmarkSelection(win);
        InvalidateRect(ev->treeView->hwnd, nullptr, FALSE);
    }
    if (ev->byMouse) {
        // remember that this click already navigated, so the following
        // NM_CLICK (TocTreeClick) doesn't navigate a second time (#2465)
        gTocSelChangedByMouseClick = true;
    }
    bool allowExternal = ev->byMouse;
    GoToTocTreeItem(win, (TocItem*)ev->selectedItem, allowExternal);
}

// Tab / Ctrl+Tab focus movement (also reused by Favorites tree)
void TocTreeKeyDown2(TreeView::KeyDownEvent* ev);

static void FocusTocFilterEdit(MainWindow* win) {
    if (!win || !win->tocFilterEdit || !win->tocFilterEdit->hwnd) {
        return;
    }
    EditSetFocus(win->tocFilterEdit);
    EditSetCursorPosAtEnd(win->tocFilterEdit);
}

// Select the first top-level bookmark (Down from the search box).
static void SelectFirstTocTreeItem(MainWindow* win) {
    TreeView* tv = win ? win->tocTreeView : nullptr;
    if (!tv || !tv->treeModel || !tv->hwnd) {
        return;
    }
    TreeModel* tm = tv->treeModel;
    TreeItem root = tm->Root();
    if (tm->ChildCount(root) == 0) {
        return;
    }
    TreeItem first = tm->ChildAt(root, 0);
    tv->SelectItem(first);
    HTREEITEM h = tv->GetHandleByTreeItem(first);
    if (h) {
        TreeView_EnsureVisible(tv->hwnd, h);
    }
}

// TOC tree keyboard: Esc clears filter / focuses search; Up on first row returns
// to the search box. Tab (and Ctrl+Tab) stay in TocTreeKeyDown2 so Favorites can
// reuse that path.
static void TocTreeKeyDown(TreeView::KeyDownEvent* ev) {
    MainWindow* win = FindMainWindowByHwnd(ev->treeView->hwnd);
    if (ev->keyCode == VK_ESCAPE) {
        if (win && win->tocFilterEdit) {
            win->tocFilterEdit->SetText(StrL(""));
            FocusTocFilterEdit(win);
            ev->result = 1;
            return;
        }
    }
    if (ev->keyCode == VK_UP && win && win->tocFilterEdit) {
        TreeItem sel = ev->treeView->GetSelection();
        HTREEITEM hSel = sel ? ev->treeView->GetHandleByTreeItem(sel) : nullptr;
        HTREEITEM hFirst = TreeView_GetRoot(ev->treeView->hwnd);
        if (hSel && hFirst && hSel == hFirst) {
            FocusTocFilterEdit(win);
            ev->result = 1;
            return;
        }
    }
    TocTreeKeyDown2(ev);
}

void TocTreeKeyDown2(TreeView::KeyDownEvent* ev) {
    if (ev->keyCode != VK_TAB) {
        ev->result = 0;
        return;
    }

    MainWindow* win = FindMainWindowByHwnd(ev->treeView->hwnd);
    if (win->tabsVisible && IsCtrlPressed()) {
        TabsOnCtrlTab(win, IsShiftPressed());
        ev->result = 1;
        return;
    }
    AdvanceFocus(win);
    ev->result = 1;
}

static void ApplyTocFilter(MainWindow* win, Str filter) {
    ClearPdfBookmarkSelection(win);
    if (!win->tocLoaded) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->currToc) {
        return;
    }
    // free previous filtered tree
    delete win->tocFilteredTree;
    win->tocFilteredTree = nullptr;

    TreeView* treeView = win->tocTreeView;
    TocTree* origTree = tab->currToc;

    StrVec words;
    if (filter) {
        SplitFilterToWords(filter, words);
    }
    if (len(words) == 0) {
        // restore original tree
        SetInitialExpandState(origTree->root, tab->tocState);
        treeView->SetTreeModel(origTree);
        return;
    }

    TocItem* filteredItems = FilterTocItemRec(origTree->root, words);
    if (!filteredItems) {
        treeView->Clear();
        return;
    }
    // TreeView populates Root()'s children only (the root itself is invisible).
    // Promote-filter returns a sibling list of matching items, so wrap them in
    // a dummy root — same shape every engine uses for the unfiltered TocTree.
    auto* wrapRoot = AllocTocItem(nullptr, {}, 0);
    wrapRoot->child = filteredItems;
    for (TocItem* c = filteredItems; c; c = c->next) {
        c->parent = wrapRoot;
    }
    auto* filteredTree = new TocTree(wrapRoot);
    win->tocFilteredTree = filteredTree;
    treeView->SetTreeModel(filteredTree);
}

void TocFilterChanged(MainWindow* win) {
    Edit* edit = win->tocFilterEdit;
    if (!edit) {
        return;
    }
    TempStr filter = edit->GetTextTemp();
    ApplyTocFilter(win, filter);
}

static void OnTocFilterTextChanged(MainWindow* win) {
    TocFilterChanged(win);
}

static LRESULT CALLBACK WndProcTocFilterEdit(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR /*subclassId*/,
                                             DWORD_PTR data) {
    MainWindow* win = (MainWindow*)data;
    if (msg == WM_KEYDOWN) {
        if (wp == VK_DOWN) {
            // move into the tree: first top-level bookmark
            if (win && win->tocTreeView) {
                SelectFirstTocTreeItem(win);
                HwndSetFocus(win->tocTreeView->hwnd);
            }
            return 0;
        }
        if (wp == VK_ESCAPE) {
            Edit* edit = win ? win->tocFilterEdit : nullptr;
            if (edit) {
                TempStr txt = edit->GetTextTemp();
                if (txt && len(txt) > 0) {
                    edit->SetText(StrL(""));
                    // onTextChanged will fire and restore the tree
                    return 0;
                }
                // empty: move focus to the tree
                if (win->tocTreeView) {
                    SetFocus(win->tocTreeView->hwnd);
                }
                return 0;
            }
        }
        if (wp == VK_RETURN) {
            // prevent ding; navigation is done from the tree
            return 0;
        }
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == '\r' || wp == '\n')) {
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// Keep TVS_DISABLEDRAGDROP: the native drag detector runs a nested message
// loop. Capture editable rows ourselves and navigate only on a plain click.
struct BookmarkDrag {
    MainWindow* win;
    HTREEITEM source = nullptr;
    HTREEITEM target = nullptr;
    POINT start{};
    POINT pt{};
    bool dragging = false;
    PdfBookmarkEdit edit{};
    RECT mark{};
};

static void UpdateBookmarkDrop(HWND hwnd, BookmarkDrag* drag, bool scroll) {
    RECT client{};
    GetClientRect(hwnd, &client);
    auto* tv = drag->win->tocTreeView;
    HTREEITEM target = nullptr;
    RECT mark{};
    if (PtInRect(&client, drag->pt)) {
        int edge = TreeView_GetItemHeight(hwnd);
        if (scroll && (drag->pt.y < edge || drag->pt.y >= client.bottom - edge)) {
            SendMessageW(hwnd, WM_VSCROLL, drag->pt.y < edge ? SB_LINEUP : SB_LINEDOWN, 0);
        }
        TVHITTESTINFO hit{};
        hit.pt = drag->pt;
        auto h = TreeView_HitTest(hwnd, &hit);
        RECT row{};
        if (h && TreeView_GetItemRect(hwnd, h, &row, FALSE)) {
            int quarter = (row.bottom - row.top) / 4;
            auto edit = PdfBookmarkEdit::MoveInto;
            if (hit.pt.y < row.top + quarter) {
                edit = PdfBookmarkEdit::MoveBefore;
                row.bottom = row.top + 2;
            } else if (hit.pt.y >= row.bottom - quarter) {
                edit = PdfBookmarkEdit::MoveAfter;
                row.top = row.bottom - 2;
            }
            if (CanDropPdfBookmark((TocItem*)tv->GetTreeItemByHandle(drag->source),
                                   (TocItem*)tv->GetTreeItemByHandle(h), edit)) {
                target = h;
                mark = row;
                drag->edit = edit;
            }
        }
    }
    if (!EqualRect(&mark, &drag->mark)) {
        InvalidateRect(hwnd, &drag->mark, FALSE);
        InvalidateRect(hwnd, &mark, FALSE);
    }
    drag->mark = mark;
    drag->target = target;
    SetCursor(LoadCursorW(nullptr, target ? IDC_HAND : IDC_NO));
}

static LRESULT CALLBACK BookmarkDragProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    auto* drag = (BookmarkDrag*)data;
    auto* win = drag->win;
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, BookmarkDragProc, id);
        delete drag;
    } else if (msg == WM_KEYDOWN && !drag->source && !IsAltPressed()) {
        if (wp == 'A' && IsCtrlPressed() && !IsShiftPressed() && !HasTocFilter(win) && SelectAllPdfBookmarks(win)) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (wp == VK_DELETE && !IsCtrlPressed() && !IsShiftPressed() &&
            ((lp & (1 << 30)) || DeletePdfBookmarkSelection(win, (TocItem*)win->tocTreeView->GetSelection()))) {
            return 0;
        }
        if (len(win->tocBookmarkSelection) && (wp == VK_ESCAPE || (wp >= VK_PRIOR && wp <= VK_DOWN))) {
            ClearPdfBookmarkSelection(win);
            InvalidateRect(hwnd, nullptr, FALSE);
            if (wp == VK_ESCAPE) {
                return 0;
            }
        }
    } else if (msg == WM_LBUTTONDOWN && !HasTocFilter(win)) {
        TVHITTESTINFO hit{};
        hit.pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        auto h = TreeView_HitTest(hwnd, &hit);
        if (h && (hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT))) {
            auto* item = (TocItem*)win->tocTreeView->GetTreeItemByHandle(h);
            if (wp & (MK_SHIFT | MK_CONTROL)) {
                auto* tv = win->tocTreeView;
                Vec<int> visible;
                if (wp & MK_SHIFT) {
                    for (auto row = TreeView_GetRoot(hwnd); row; row = TreeView_GetNextVisible(hwnd, row)) {
                        auto* entry = (TocItem*)tv->GetTreeItemByHandle(row);
                        if (entry) {
                            VecAppend(visible, entry->id);
                        }
                    }
                }
                if (SelectPdfBookmarks(win, (TocItem*)tv->GetSelection(), item, (wp & MK_CONTROL) != 0,
                                       (wp & MK_SHIFT) ? &visible : nullptr)) {
                    SetFocus(hwnd);
                    TreeView_SelectItem(hwnd, h);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            if (CanDragPdfBookmark(win, item)) {
                if (len(win->tocBookmarkSelection)) {
                    ClearPdfBookmarkSelection(win);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                SetFocus(hwnd);
                drag->source = h;
                drag->start = hit.pt;
                SetCapture(hwnd);
                return 0;
            }
        }
        if (len(win->tocBookmarkSelection)) {
            ClearPdfBookmarkSelection(win);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (drag->source) {
        if (msg == WM_CANCELMODE || msg == WM_CAPTURECHANGED || msg == TVM_DELETEITEM ||
            (msg == WM_KEYDOWN && wp == VK_ESCAPE)) {
            KillTimer(hwnd, id);
            InvalidateRect(hwnd, &drag->mark, FALSE);
            *drag = BookmarkDrag{win};
            if (GetCapture() == hwnd) {
                ReleaseCapture();
            }
            if (msg == WM_KEYDOWN) {
                return 0;
            }
        } else if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP) {
            drag->pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (!drag->dragging && (abs(drag->pt.x - drag->start.x) >= GetSystemMetrics(SM_CXDRAG) ||
                                    abs(drag->pt.y - drag->start.y) >= GetSystemMetrics(SM_CYDRAG))) {
                drag->dragging = true;
                SetTimer(hwnd, id, 100, nullptr);
            }
            if (drag->dragging) {
                UpdateBookmarkDrop(hwnd, drag, false);
            }
            if (msg == WM_LBUTTONUP) {
                BookmarkDrag drop = *drag;
                ReleaseCapture(); // WM_CAPTURECHANGED clears the drag before the tree is rebuilt
                auto* tv = win->tocTreeView;
                auto* source = (TocItem*)tv->GetTreeItemByHandle(drop.source);
                if (!drop.dragging) {
                    TreeView_SelectItem(hwnd, drop.source);
                    GoToTocTreeItem(win, source, true);
                } else if (drop.target) {
                    DropPdfBookmark(win, source, (TocItem*)tv->GetTreeItemByHandle(drop.target), drop.edit);
                }
            }
            return 0;
        } else if (msg == WM_TIMER && wp == id && drag->dragging) {
            UpdateBookmarkDrop(hwnd, drag, true);
            return 0;
        } else if (msg == WM_PAINT && drag->target) {
            LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
            HDC dc = GetDC(hwnd);
            FrameRect(dc, &drag->mark, GetSysColorBrush(COLOR_HIGHLIGHT));
            ReleaseDC(hwnd, dc);
            return result;
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// The Bookmarks and Thumbnails views; a sidebar panel shows them (SidebarPanel.cpp)
// the visible bookmark rows, for tests: "OK rowDy=18 width=240 wrap=1", then
// "row y=0 dy=36 title=..." each (#1139)
TempStr TocRowsResultTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    TreeView* tv = win ? win->tocTreeView : nullptr;
    if (!tv || !tv->hwnd || !win->tocLoaded) {
        return str::DupTemp(StrL("NOTREADY no-toc\n"));
    }
    *exitCodeOut = 0;
    HWND hwnd = tv->hwnd;
    str::Builder out;
    int width = HwndClientRect(hwnd).dx;
    out.Append(fmt("OK rowDy=%d width=%d wrap=%d\n", TreeView_GetItemHeight(hwnd), width, tv->wrapText ? 1 : 0));
    for (HTREEITEM h = TreeView_GetFirstVisible(hwnd); h; h = TreeView_GetNextVisible(hwnd, h)) {
        RECT rc{};
        TreeView_GetItemRect(hwnd, h, &rc, FALSE);
        TocItem* item = (TocItem*)tv->GetTreeItemByHandle(h);
        out.Append(
            fmt("row y=%d dy=%d title=%s\n", (int)rc.top, (int)(rc.bottom - rc.top), item ? item->title : Str{}));
    }
    return ToStrTemp(out);
}

void CreateToc(MainWindow* win) {
    HWND parent = win->sidebarTop->hwnd;
    auto* filterEdit = new Edit();
    {
        Edit::CreateArgs eargs;
        eargs.parent = parent;
        eargs.withBorder = true;
        eargs.cueText = Tr("Search Bookmarks");
        eargs.font = GetAppFont();
        filterEdit->Create(eargs);
    }
    win->tocFilterEdit = filterEdit;
    filterEdit->onTextChanged = MkFunc0(OnTocFilterTextChanged, win);
    SetWindowSubclass(filterEdit->hwnd, WndProcTocFilterEdit, NextSubclassId(), (DWORD_PTR)win);

    auto* treeView = new TreeView();
    treeView->lazyChildren = true;
    TreeView::CreateArgs args;
    args.parent = parent;
    args.font = GetAppTreeFont();
    args.fullRowSelect = true;
    args.exStyle = 0;
    args.isRtl = IsUIRtl();

    auto fn = MkFunc1Void(TocContextMenu);
    treeView->onContextMenu = fn;
    treeView->onSelectionChanged = MkFunc1Void(TocTreeSelectionChanged);
    treeView->onKeyDown = MkFunc1Void(TocTreeKeyDown);
    treeView->onGetTooltip = MkFunc1Void(TocCustomizeTooltip);
    treeView->onClick = MkFunc1Void(TocTreeClick);

    treeView->Create(args);
    ReportIf(!treeView->hwnd);
    win->tocTreeView = treeView;
    SetWindowSubclass(treeView->hwnd, BookmarkDragProc, NextSubclassId(), (DWORD_PTR) new BookmarkDrag{win});

    // the filter edit over the tree, which takes the remaining height
    auto* vbox = new VBox();
    vbox->alignMain = MainAxisAlign::MainStart;
    vbox->alignCross = CrossAxisAlign::Stretch;
    vbox->AddChild(filterEdit);
    vbox->AddChild(new Spacer(0, 2)); // gap under the search field
    vbox->AddChild(treeView, 1);
    win->tocViewLayout = vbox;

    int dpi = DpiGetForHwnd(parent);
    win->pageThumbs = new PageThumbnailsCtrl(win, GetAppFont(), dpi, ThumbnailsHost::Sidebar);
    win->pageThumbs->SetIsVisible(false);
    CreateSignaturesCtrl(win);
    CreateLayersCtrl(win);

    UpdateControlsColors(win);
}

//--- Thumbnails view

bool CanShowThumbnails(WindowTab* tab) {
    return tab && tab->IsDocLoaded() && tab->AsFixed();
}

void UpdateSidebarColors(MainWindow* win) {
    if (!win->pageThumbs) {
        return;
    }
    win->pageThumbs->SetColor(kColListText, ThemeWindowTextColor());
    win->pageThumbs->SetColor(kColListBg, ThemeControlBackgroundColor());
    SignaturesCtrlColorsAndDpi(win, DpiGetForHwnd(win->hwndFrame));
    LayersCtrlColorsAndDpi(win, DpiGetForHwnd(win->hwndFrame));
    SigBarUpdate(win);
    UpdateSidebarPanelsIcons(win);
}

// the thumbnails render while a sidebar panel shows them
void UpdateSidebarThumbnails(MainWindow* win) {
    PageThumbnailsCtrl* thumbs = win->pageThumbs;
    if (!thumbs) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (!IsSidebarViewShown(win, SidebarView::Thumbnails) || !CanShowThumbnails(tab)) {
        thumbs->Deactivate();
        return;
    }
    DisplayModel* dm = tab->AsFixed();
    if (thumbs->tab != tab || thumbs->dm != dm || thumbs->pageCount != dm->PageCount()) {
        thumbs->SetTab(tab);
    }
    thumbs->Activate();
}

// Keys the focused thumbnails handle rather than the canvas: Up / Down. The
// message loop skips accelerators for them
bool ThumbnailsTakeKey(MainWindow* win, HWND hwnd, WPARAM key) {
    SidebarPanel* p = win ? SidebarPanelShowing(win, SidebarView::Thumbnails) : nullptr;
    if (!p || hwnd != p->hwnd || !CanShowThumbnails(win->CurrentTab())) {
        return false;
    }
    if (IsCtrlPressed() || IsAltPressed()) {
        return false;
    }
    return key == VK_UP || key == VK_DOWN;
}

// The document is going away: the thumbnails let go of it
void ClearSidebarThumbnails(MainWindow* win) {
    if (!win->pageThumbs) {
        return;
    }
    win->pageThumbs->Deactivate();
    win->pageThumbs->SetTab(nullptr);
}

// pages were moved, inserted or removed: the thumbnails start over
void SidebarPagesChanged(MainWindow* win) {
    PageThumbnailsCtrl* thumbs = win->pageThumbs;
    if (!thumbs || !IsCurrentTab(win, thumbs->tab)) {
        return;
    }
    thumbs->SetTab(thumbs->tab);
}
