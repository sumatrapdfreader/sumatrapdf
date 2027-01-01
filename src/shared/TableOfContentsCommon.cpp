/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/UITask.h"
#if !defined(SUMATRA_NG)
#include "base/Win.h"
#endif
#include "gui/UIModels.h"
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
#include "Commands.h"
#include "Translations.h"
#include "Tabs.h"
#include "Menu.h"
#include "Accelerators.h"
#include "Theme.h"
#include "FilterUtil.h"
#include "PagePosition.h"
#include "TableOfContents.h"
#include "TableOfContentsCommon.h"
#include "SumatraDialogs.h"
#include "Toolbar.h"
#include "Notifications.h"
#if defined(SUMATRA_NG)
#include "gui/Sidebar.h"
#endif

// When true, multi-highlight every TOC item that matches the current page
// (issue #4642). Easy to flip for comparison with single-selection behavior.
bool gShowAllMatchingTOC = true;

static void ApplySidebarVisibility(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    bool top = tab && (win->InPresentation() ? tab->showTocPresentation : tab->showToc);
    SetTocVisibility(win, top, SidebarResizeFrame::Adjust);
}

bool RestoreHiddenSidebar(MainWindow* win) {
    if (!win->sidebarHidden) {
        return false;
    }
    win->sidebarHidden = false;
    ApplySidebarVisibility(win);
    return true;
}

void ToggleSidebar(MainWindow* win) {
    if (!win->IsDocLoaded()) {
        return;
    }
    if (IsSidebarVisible(win)) {
        win->sidebarHidden = true;
        ApplySidebarVisibility(win);
        return;
    }
    RestoreHiddenSidebar(win);
    ShowSidebarForToggle(win);
}

static Kind kindTocFavorite = "TocFavorite";
constexpr int kTocFavoritesGroupId = INT32_MIN;
constexpr int kTocAttachmentsGroupId = INT32_MIN + 1;

bool HasTocFavoritesGroup(TocTree* tree) {
    return tree && tree->root && tree->root->child && tree->root->child->id == kTocFavoritesGroupId;
}

static bool IsTocFavorite(TocItem* item) {
    return item && (item->id == kTocFavoritesGroupId || (item->dest && item->dest->GetKind() == kindTocFavorite));
}

static PdfBookmarkEdit BookmarkEditForCommand(int cmd) {
    switch (cmd) {
        case CmdAddPdfBookmarkChild:
            return PdfBookmarkEdit::AddChild;
        case CmdRenamePdfBookmark:
            return PdfBookmarkEdit::Rename;
        case CmdDeletePdfBookmark:
            return PdfBookmarkEdit::Delete;
        case CmdSetPdfBookmarkPage:
            return PdfBookmarkEdit::SetPage;
        case CmdMovePdfBookmarkUp:
            return PdfBookmarkEdit::MoveUp;
        case CmdMovePdfBookmarkDown:
            return PdfBookmarkEdit::MoveDown;
        case CmdIndentPdfBookmark:
            return PdfBookmarkEdit::Indent;
        case CmdOutdentPdfBookmark:
            return PdfBookmarkEdit::Outdent;
        default:
            return PdfBookmarkEdit::Add;
    }
}

const int gPdfBookmarkCmds[] = {
    CmdAddPdfBookmark,     CmdAddPdfBookmarkChild,        CmdRenamePdfBookmark,     CmdDeletePdfBookmark,
    CmdSetPdfBookmarkPage, CmdMovePdfBookmarkUp,          CmdMovePdfBookmarkDown,   CmdIndentPdfBookmark,
    CmdOutdentPdfBookmark, CmdDeleteSelectedPdfBookmarks, CmdDeleteAllPdfBookmarks,
};
const int gPdfBookmarkCmdsCount = dimofi(gPdfBookmarkCmds);

bool IsPdfBookmarkCommand(int cmd) {
    for (int c : gPdfBookmarkCmds) {
        if (c == cmd) {
            return true;
        }
    }
    return false;
}

void ClearPdfBookmarkSelection(MainWindow* win) {
    VecReset(win->tocBookmarkSelection);
    win->tocBookmarkAnchor = 0;
}

bool IsPdfBookmarkSelected(MainWindow* win, TocItem* item) {
    return item && item->id > 0 && item->id < len(win->tocBookmarkSelection) && win->tocBookmarkSelection[item->id];
}

// Only the embedded outline has IDs 1..n. Favorites, attachments and
// temporary headings can share the pane but are never part of a batch.
static int SelectableBookmarkCount(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    return tab && !win->tocFilteredTree && CanAccessDisk() ? EnginePdfBookmarkCount(tab->GetEngine()) : 0;
}

static bool InitBookmarkSelection(Vec<u8>& selected, int count, bool all) {
    if (count < 1 || !VecResize(selected, count + 1)) {
        return false;
    }
    selected[0] = 0;
    memset(selected.els + 1, all ? 1 : 0, count);
    return true;
}

bool SelectAllPdfBookmarks(MainWindow* win) {
    if (!InitBookmarkSelection(win->tocBookmarkSelection, SelectableBookmarkCount(win), true)) {
        return false;
    }
    win->tocBookmarkAnchor = 1;
    return true;
}

// Shift spans expanded rows in the pane. Ctrl toggles a row or adds a range.
bool SelectPdfBookmarks(MainWindow* win, TocItem* current, TocItem* clicked, bool toggle, const Vec<int>* visible) {
    auto& selected = win->tocBookmarkSelection;
    int n = len(selected) ? len(selected) - 1 : SelectableBookmarkCount(win);
    if (!clicked || clicked->id <= 0 || clicked->id > n) {
        return false;
    }
    if (!len(selected)) {
        if (!InitBookmarkSelection(selected, n, false)) {
            return false;
        }
        if (current && current->id > 0 && current->id <= n) {
            win->tocBookmarkAnchor = current->id;
            selected[current->id] = 1;
        }
    }
    if (!visible) {
        win->tocBookmarkAnchor = clicked->id;
        selected[clicked->id] ^= 1;
        return true;
    }
    if (!toggle) {
        memset(selected.els, 0, n + 1);
    }
    if (!win->tocBookmarkAnchor || !VecContains(*visible, win->tocBookmarkAnchor)) {
        win->tocBookmarkAnchor = clicked->id;
    }
    int first = std::min(win->tocBookmarkAnchor, clicked->id);
    int last = std::max(win->tocBookmarkAnchor, clicked->id);
    for (int id : *visible) {
        if (id >= first && id <= last) {
            selected[id] = 1;
        }
    }
    return true;
}

bool CanEditPdfBookmark(MainWindow* win, TocItem* item, int cmd) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    int id = item && !IsTocFavorite(item) ? item->id : 0;
    if (cmd == CmdDeleteAllPdfBookmarks) {
        return tab && !win->tocFilteredTree && CanAccessDisk() &&
               EngineCanEditBookmark(tab->GetEngine(), id, PdfBookmarkEdit::Delete);
    }
    if (cmd == CmdDeleteSelectedPdfBookmarks) {
        return tab && CanAccessDisk() && IsPdfBookmarkSelected(win, item);
    }
    if (win && len(win->tocBookmarkSelection) && cmd != CmdAddPdfBookmark) {
        return false;
    }
    return tab && CanAccessDisk() && EngineCanEditBookmark(tab->GetEngine(), id, BookmarkEditForCommand(cmd));
}

struct PdfBookmarkInput {
    WindowTab* tab;
    EngineBase* engine;
    PdfBookmarkEdit edit;
    int id;
    int page;
    // where on the page the view is (page coordinates; negative: unset)
    PointF pos;
    int revision;
    int targetId = 0;
    Vec<u8> selection{};
    ~PdfBookmarkInput() { SafeEngineRelease(&engine); }
};

static void ApplyPdfBookmarkInput(PdfBookmarkInput* data, Str title) {
    AutoDelete cleanup(data);
    WindowTab* tab = data->tab;
    if (!IsWindowTabValid(tab) || !tab->win || tab != tab->win->CurrentTab() || tab->GetEngine() != data->engine ||
        EnginePdfBookmarkRevision(data->engine) != data->revision) {
        return;
    }
    PdfBookmarkEdit edit = data->edit;
    if ((edit == PdfBookmarkEdit::Add || edit == PdfBookmarkEdit::AddChild || edit == PdfBookmarkEdit::Rename) &&
        str::IsEmptyOrWhiteSpace(title)) {
        return;
    }
    MainWindow* win = tab->win;
    bool ok = len(data->selection)
                  ? EngineDeletePdfBookmarks(data->engine, data->selection)
                  : EngineEditPdfBookmark(data->engine, data->id, edit, title, data->page, data->pos, data->targetId);
    if (!ok) {
        ShowTemporaryNotification(win, Tr("Could not edit bookmark"), kNotif5SecsTimeOut);
        return;
    }
    DisplayModel* dm = tab->AsFixed();
    auto notify = [](DisplayModel* controller) { controller->cb->TocChanged(controller); };
    EngineRefreshPdfBookmarks(data->engine, MkFunc0<DisplayModel>(notify, dm));
    if (edit == PdfBookmarkEdit::Add) {
        SetTocVisibility(win, true);
    }
    ToolbarUpdateStateForWindow(win, true);
}

bool CanDragPdfBookmark(MainWindow* win, TocItem* item) {
    auto* tab = win->CurrentTab();
    return tab && !win->tocFilteredTree && item && !IsTocFavorite(item) && CanAccessDisk() &&
           EngineCanEditBookmark(tab->GetEngine(), item->id, PdfBookmarkEdit::MoveInto);
}

bool CanDropPdfBookmark(TocItem* source, TocItem* target, PdfBookmarkEdit edit) {
    if (!source || !target || source->id <= 0 || target->id <= 0 || IsTocFavorite(source) || IsTocFavorite(target)) {
        return false;
    }
    for (auto* p = target; p; p = p->parent) {
        if (p == source) {
            return false;
        }
    }
    if (edit == PdfBookmarkEdit::MoveBefore) {
        return source->next != target;
    }
    if (edit == PdfBookmarkEdit::MoveAfter) {
        return target->next != source;
    }
    return edit == PdfBookmarkEdit::MoveInto && (source->parent != target || source->next);
}

void DropPdfBookmark(MainWindow* win, TocItem* source, TocItem* target, PdfBookmarkEdit edit) {
    if (!CanDropPdfBookmark(source, target, edit) || !CanDragPdfBookmark(win, source) ||
        !CanDragPdfBookmark(win, target)) {
        return;
    }
    auto* tab = win->CurrentTab();
    auto* engine = tab->GetEngine();
    auto* data =
        new PdfBookmarkInput{tab, engine, edit, source->id, 0, {}, EnginePdfBookmarkRevision(engine), target->id};
    engine->AddRef();
    ApplyPdfBookmarkInput(data, {});
}

// The top-left of the view on `page`, so a bookmark goes back to where the
// reader was, not just to the page (#6678). y is 0 while the page top is in
// view; x is unset (-1) unless the page is scrolled horizontally.
static PointF PdfBookmarkViewPos(WindowTab* tab, int page) {
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    if (!dm || !dm->GetPageInfo(page)) {
        return PointF(-1, -1);
    }
    PointF pt = dm->CvtFromScreen(Point(0, 0), page);
    float x = pt.x > 0 ? pt.x : -1;
    float y = std::max(pt.y, 0.f);
    return PointF(x, y);
}

static void OnDeleteBookmarksAnswer(PdfBookmarkInput* data, int answer) {
#if defined(SUMATRA_NG)
    WindowTab* tab = data->tab;
    if (IsWindowTabValid(tab) && tab->win && tab == tab->win->CurrentTab()) {
        SidebarFocusBookmarks(tab->win);
    }
    bool yes = answer == MbRetYes;
#else
    bool yes = answer == IDYES;
#endif
    if (yes) {
        ApplyPdfBookmarkInput(data, {});
    } else {
        delete data;
    }
}

static void ConfirmDeleteBookmarks(MainWindow* win, bool all) {
    WindowTab* tab = win->CurrentTab();
    auto* engine = tab->GetEngine();
    auto* data =
        new PdfBookmarkInput{tab, engine, PdfBookmarkEdit::Delete, 0, 0, {}, EnginePdfBookmarkRevision(engine)};
    engine->AddRef();
    if (all) {
        if (!InitBookmarkSelection(data->selection, EnginePdfBookmarkCount(engine), true)) {
            delete data;
            return;
        }
    } else {
        data->selection = win->tocBookmarkSelection;
    }
    int count = EnginePdfBookmarkCount(engine, &data->selection);
    if (!count) {
        delete data;
        return;
    }
    Str title = all ? Tr("Delete All Bookmarks") : Tr("Delete Selected Bookmarks");
    Str msg = count == 1 ? Tr("Delete this bookmark?") : fmt(Tr("Delete %d bookmarks from this PDF?").s, count);
#if defined(SUMATRA_NG)
    MsgBox(win, msg, title, MbYesNo | MbIconQuestion, MkFunc1(OnDeleteBookmarksAnswer, data));
#else
    OnDeleteBookmarksAnswer(
        data, MsgBox(win->hwndFrame, msg, title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MbRtlReadingMaybe()));
#endif
}

bool DeletePdfBookmarkSelection(MainWindow* win, TocItem* current) {
    if (len(win->tocBookmarkSelection)) {
        if (CanAccessDisk() && win->CurrentTab()) {
            ConfirmDeleteBookmarks(win, false);
        }
        return true;
    }
    if (!CanEditPdfBookmark(win, current, CmdDeletePdfBookmark)) {
        return false;
    }
    RunPdfBookmarkCommand(win, current, CmdDeletePdfBookmark);
    return true;
}

void RunPdfBookmarkCommand(MainWindow* win, TocItem* item, int cmd) {
    if (!CanEditPdfBookmark(win, item, cmd)) {
        return;
    }
    if (cmd == CmdDeleteAllPdfBookmarks || cmd == CmdDeleteSelectedPdfBookmarks) {
        ConfirmDeleteBookmarks(win, cmd == CmdDeleteAllPdfBookmarks);
        return;
    }
    WindowTab* tab = win->CurrentTab();
    EngineBase* engine = tab->GetEngine();
    auto edit = BookmarkEditForCommand(cmd);
    int page = win->ctrl->CurrentPageNo();
    int id = item && !IsTocFavorite(item) ? item->id : 0;
    PointF pos = PdfBookmarkViewPos(tab, page);
    auto* data = new PdfBookmarkInput{tab, engine, edit, id, page, pos, EnginePdfBookmarkRevision(engine)};
    engine->AddRef();
    if (edit == PdfBookmarkEdit::Add || edit == PdfBookmarkEdit::AddChild || edit == PdfBookmarkEdit::Rename) {
        Str title = edit == PdfBookmarkEdit::Rename ? Tr("Rename bookmark") : Tr("Add PDF bookmark");
        Str initial =
            edit == PdfBookmarkEdit::Rename ? item->title : fmt(Tr("Page %s").s, win->ctrl->GetPageLabelTemp(page));
        ShowDocumentTextDialog(win, title, Tr("Name"), initial, MkFunc1(ApplyPdfBookmarkInput, data), true);
    } else {
        ApplyPdfBookmarkInput(data, {});
    }
}

struct TocFavoriteDest : IPageDestination {
    int favoriteId = 0;
    Str storedPage;
    PointF scrollPos;

    TocFavoriteDest(Str storedPage, PointF scrollPos, int page)
        : storedPage(str::Dup(storedPage)), scrollPos(scrollPos) {
        kind = kindTocFavorite;
        pageNo = page;
    }

    ~TocFavoriteDest() override { str::Free(storedPage); }
};

IPageDestination* NewTocFavoriteDest(Str storedPage, PointF scrollPos, int page) {
    return new TocFavoriteDest(storedPage, scrollPos, page);
}

bool IsTocFavoriteDest(IPageDestination* dest) {
    return dest && dest->GetKind() == kindTocFavorite;
}

static FileState* TocFavoriteState(WindowTab* tab) {
    return tab && tab->ctrl ? GetFavByFilePath(tab->ctrl->GetFilePath()) : nullptr;
}

bool HasTocForTab(WindowTab* tab) {
    if (!tab || !tab->ctrl) {
        return false;
    }
    if (tab->ctrl->HasToc()) {
        return true;
    }
    FileState* fs = TocFavoriteState(tab);
    return fs && len(*fs->favorites) > 0;
}

static TocItem* CopyTocItem(TocItem* item) {
    auto* copy = AllocTocItem(nullptr, item->title, item->pageNo);
    copy->loc = item->loc;
    copy->id = item->id;
    copy->fontFlags = item->fontFlags;
    copy->color = item->color;
    copy->dest = item->dest;
    copy->destNotOwned = true;
    copy->isOpenDefault = item->isOpenDefault;
    copy->isOpenToggled = item->isOpenToggled;
    return copy;
}

static TocItem** CopyTocChildren(TocItem* parent, TocItem* item, TocItem** next, TocItem* stop = nullptr) {
    for (; item != stop; item = item->next) {
        TocItem* copy = CopyTocItem(item);
        copy->parent = parent;
        *next = copy;
        next = &copy->next;
        CopyTocChildren(copy, item->child, &copy->child);
    }
    return next;
}

static TocItem* MakeFavoritesGroup(FileState* fs) {
    TocItem* group = AllocTocItem(nullptr, Tr("Favorites"), -1);
    group->id = kTocFavoritesGroupId;
    group->isOpenDefault = true;
    TocItem** next = &group->child;
    for (Favorite* fav : *fs->favorites) {
        int page = ParseStoredPagePos(fav->pageNo).pageNo;
        TocItem* item = AllocTocItem(nullptr, FavReadableNameTemp(fav), page);
        item->parent = group;
        auto* dest = new TocFavoriteDest(fav->pageNo, fav->scrollPos, page);
        dest->favoriteId = FavoriteId(fav);
        item->dest = dest;
        *next = item;
        next = &item->next;
    }
    return group;
}

// PDF and OFD engines append attachments after the outline, including generated headings.
// Group them only in the sidebar so the engine's bookmark IDs and attachment indices stay intact.
TocTree* LoadSidebarToc(WindowTab* tab) {
    delete tab->sidebarToc;
    tab->sidebarToc = nullptr;
    TocTree* original = tab->ctrl ? tab->ctrl->GetToc() : nullptr;
    TocItem* first = original && original->root ? original->root->child : nullptr;
    TocItem* attachments = first;
    while (attachments && (!attachments->dest || attachments->dest->GetKind() != kindDestinationAttachment)) {
        attachments = attachments->next;
    }
    FileState* fs = TocFavoriteState(tab);
    bool favorites = fs && len(*fs->favorites) > 0;
    if (!favorites && !attachments) {
        return original;
    }

    TocItem* root = AllocTocItem(nullptr, {}, -1);
    TocItem** next = &root->child;
    if (favorites) {
        *next = MakeFavoritesGroup(fs);
        next = &(*next)->next;
    }
    next = CopyTocChildren(nullptr, first, next, attachments);
    if (attachments) {
        auto* group = AllocTocItem(nullptr, fmt(Tr("Attachments (%d)").s, ListLen(attachments)), -1);
        group->id = kTocAttachmentsGroupId;
        group->isOpenDefault = first == attachments;
        CopyTocChildren(group, attachments, &group->child);
        *next = group;
    }
    tab->sidebarToc = new TocTree(root);
    return tab->sidebarToc;
}

bool FollowTocFavorite(MainWindow* win, IPageDestination* dest) {
    if (!dest || dest->GetKind() != kindTocFavorite) {
        return false;
    }
    auto* fav = (TocFavoriteDest*)dest;
    if (fav->favoriteId) {
        Favorite* live = FindFavoriteById(TocFavoriteState(win->CurrentTab()), fav->favoriteId);
        if (live) {
            JumpToFavorite(win, live);
        }
    } else {
        ApplyFavoriteView(win, fav->storedPage, fav->scrollPos, true);
    }
    return true;
}

// Own a stable copy of the destination at post time. Engine-private kinds
// that hold fz_outline/fz_link (mupdf) are converted to scrollTo with
// page/rect/zoom already resolved on the TocItem/dest.
IPageDestination* SnapshotDestForDeferredNav(IPageDestination* dest, int tocPageNo) {
    if (!dest) {
        return nullptr;
    }
    Kind k = dest->GetKind();
    if (k == kindTocFavorite) {
        auto* fav = (TocFavoriteDest*)dest;
        auto* copy = new TocFavoriteDest(fav->storedPage, fav->scrollPos, tocPageNo);
        copy->favoriteId = fav->favoriteId;
        return copy;
    }
    if (k == kindDestinationLaunchURL) {
        Str url = ((PageDestinationURL*)dest)->url;
        if (len(url) == 0) {
            url = dest->GetValue();
        }
        return url ? new PageDestinationURL(url) : nullptr;
    }
    if (k == kindDestinationLaunchFile) {
        auto* f = (PageDestinationFile*)dest;
        auto* copy = new PageDestinationFile(f->path, f->dest);
        copy->openInNewWindow = f->openInNewWindow;
        copy->rect = f->rect;
        return copy;
    }
    if (k == kindDestinationLaunchEmbedded || k == kindDestinationAttachment) {
        auto* p = (PageDestination*)dest;
        auto* copy = new PageDestination();
        copy->kind = k;
        copy->pageNo = p->pageNo;
        copy->rect = p->rect;
        copy->zoom = p->zoom;
        copy->value = str::Dup(p->value);
        copy->name = str::Dup(p->name);
        copy->embedObjNum = p->embedObjNum;
        return copy;
    }
    if (k == kindDestinationScrollTo) {
        int pageNo = PageDestGetPageNo(dest);
        if (pageNo <= 0) {
            pageNo = tocPageNo;
        }
        if (pageNo < 1) {
            logf("SnapshotDestForDeferredNav: skip scrollTo pageNo=%d (tocPageNo=%d)\n", PageDestGetPageNo(dest),
                 tocPageNo);
            return nullptr;
        }
        auto* copy = new PageDestination();
        copy->kind = k;
        copy->pageNo = pageNo;
        copy->rect = dest->GetRect();
        copy->zoom = dest->GetZoom();
        copy->value = str::Dup(dest->GetValue());
        copy->name = str::Dup(dest->GetName());
        copy->loc = dest->loc;
        return copy;
    }
    // mupdf, djvu, none → page navigation snapshot
    int pageNo = PageDestGetPageNo(dest);
    if (pageNo <= 0) {
        pageNo = tocPageNo;
    }
    if (pageNo < 1) {
        Str val = dest->GetValue();
        if (val && IsExternalUrl(val)) {
            return new PageDestinationURL(val);
        }
        logf("SnapshotDestForDeferredNav: skip dest kind pageNo=%d (tocPageNo=%d)\n", PageDestGetPageNo(dest),
             tocPageNo);
        return nullptr;
    }
    RectF r = dest->GetRect();
    float zoom = dest->GetZoom();
    if (k == kindDestinationMupdf) {
        // Prefer resolved anchor; outline x/y can be 0 and scroll to the wrong place
        RectF pt = PageDestGetDestPoint(dest);
        if ((r.dx == 0 && r.dy == 0) || (r.dx == kDestUseDefault && r.dy == kDestUseDefault)) {
            if (pt.x != 0 || pt.y != 0 || r.IsEmpty()) {
                r = RectF{pt.x, pt.y, kDestUseDefault, kDestUseDefault};
            }
        }
        zoom = dest->GetZoom();
    }
    IPageDestination* copy = NewSimpleDest(pageNo, r, zoom);
    copy->loc = dest->loc;
    return copy;
}

TocItem* FindTocItemByTitlePage(TocItem* item, Str title, int pageNo) {
    for (; item; item = item->next) {
        if (pageNo > 0 && item->pageNo != pageNo) {
            // keep searching children; same page can nest under different titles
        } else if (title && item->title && str::Eq(title, item->title)) {
            if (pageNo <= 0 || item->pageNo == pageNo) {
                return item;
            }
        } else if (len(title) == 0 && pageNo > 0 && item->pageNo == pageNo) {
            return item;
        }
        TocItem* found = FindTocItemByTitlePage(item->child, title, pageNo);
        if (found) {
            return found;
        }
    }
    return nullptr;
}

// URL / file / embedded targets keep pageNo = -1 by design; only page-nav dests need pageNo >= 1.
static bool DestNeedsValidPageNo(IPageDestination* dest) {
    if (!dest) {
        return false;
    }
    Kind k = dest->GetKind();
    return !IsLaunchLinkKind(k) && k != kindDestinationLaunchEmbedded && k != kindDestinationAttachment;
}

GoToTocLinkData* NewGoToTocLinkData(MainWindow* win, TocItem* tocItem, bool selectInTree) {
    DocController* ctrl = win->ctrl;
    WindowTab* tab = win->CurrentTab();
    if (!ctrl || !tab || tab->ctrl != ctrl) {
        return nullptr;
    }

    int pageNo = tocItem->pageNo;
    IPageDestination* origDest = tocItem->dest;
    if (origDest && pageNo < 1) {
        // chaptered docs: pageNo stays -1 until the target chapter lays out.
        // Resolve now, on the UI thread, so ResolveDest can cache the real
        // page/loc on origDest before it gets snapshotted below -- otherwise
        // SnapshotDestForDeferredNav has nothing but pageNo == -1 to go on
        // and drops the destination.
        Location loc = ctrl->ResolveDest(origDest);
        if (loc.IsValid()) {
            pageNo = ctrl->PageNoFromLocation(loc);
        }
    }
    IPageDestination* dest = SnapshotDestForDeferredNav(origDest, pageNo);

    // drop page-navigation destinations that still have no valid page and no
    // chapter to resolve lazily (see DocController::ResolveDest)
    if (dest && DestNeedsValidPageNo(dest) && PageDestGetPageNo(dest) < 1 && dest->loc.chapter < 1) {
        logf("NewGoToTocLinkData: skip dest with pageNo=%d\n", PageDestGetPageNo(dest));
        delete dest;
        dest = nullptr;
    }

    // nothing to navigate to: no dest and no valid page number
    if (!dest && pageNo < 1) {
        logf("NewGoToTocLinkData: skip toc item pageNo=%d title='%s'\n", pageNo, tocItem->title);
        return nullptr;
    }

    auto* data = new GoToTocLinkData;
    data->ctrl = ctrl;
    data->tab = tab;
    data->pageNo = pageNo;
    data->dest = dest;
    data->selectInTree = selectInTree;
    if (selectInTree && tocItem->title) {
        data->title = str::Dup(tocItem->title);
    }
    return data;
}

static bool IsScrollToLink(IPageDestination* link) {
    if (!link) {
        return false;
    }
    const auto* kind = link->GetKind();
    return kind == kindDestinationScrollTo || kind == kindTocFavorite;
}

// the bookmarks that point at pageNo, in tree order
void CollectTocItemsOnPage(TreeModel* tm, int pageNo, Vec<TocItem*>& out) {
    for (TreeItem ti : TreeModelItems(tm)) {
        auto* tocItem = (TocItem*)ti;
        if (tocItem && tocItem->pageNo == pageNo && pageNo >= 1) {
            VecAppend(out, tocItem);
        }
    }
}

bool TocMatchingItemsContains(const Vec<TocItem*>& items, TocItem* item) {
    for (TocItem* t : items) {
        if (t == item) {
            return true;
        }
    }
    return false;
}

bool TocMatchingItemsEq(const Vec<TocItem*>& a, const Vec<TocItem*>& b) {
    if (len(a) != len(b)) {
        return false;
    }
    for (int i = 0; i < len(a); i++) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

bool TocItemIsMultiHighlight(MainWindow* win, TocItem* item) {
    if (!gShowAllMatchingTOC || !win || !item || len(win->tocBookmarkSelection)) {
        return false;
    }
    return TocMatchingItemsContains(win->tocMatchingItems, item);
}

static bool inRange(WCHAR c, WCHAR low, WCHAR hi) {
    return (low <= c) && (c <= hi);
}

// copied from mupdf/fitz/dev_text.c
// clang-format off
static bool isLeftToRightChar(WCHAR c) {
    return (
        inRange(c, 0x0041, 0x005A) ||
        inRange(c, 0x0061, 0x007A) ||
        inRange(c, 0xFB00, 0xFB06)
    );
}

static bool isRightToLeftChar(WCHAR c) {
    return (
        inRange(c, 0x0590, 0x05FF) ||
        inRange(c, 0x0600, 0x06FF) ||
        inRange(c, 0x0750, 0x077F) ||
        inRange(c, 0xFB50, 0xFDFF) ||
        inRange(c, 0xFE70, 0xFEFE)
    );
}

// Keep the document's hue when possible, but respect system selection and
// high-contrast colors. Resolve at paint time so a theme change takes effect.
Color TocItemTextColor(const TocItem* item, Color bg, Color text, bool focusedSelection) {
    if (item->color == kColorUnset || focusedSelection || ThemeUsesHighContrastColors()) {
        return text;
    }
    if (IsSpecialColor(bg)) {
        bg = ThemeControlBackgroundColor();
    }
    return EnsureContrastRatio(item->color, bg, 4.5f);
}

void GetLeftRightCounts(TocItem* node, int& l2r, int& r2l) {
next:
    if (!node || node->id == kTocAttachmentsGroupId) {
        return;
    }
    // short-circuit because this could overflow the stack due to recursion
    // (happened in doc from https://github.com/sumatrapdfreader/sumatrapdf/issues/1795)
    if (l2r + r2l > 1024) {
        return;
    }
    if (node->title) {
        TempWStr ws = ToWStrTemp(node->title);
        for (int i = 0; i < ws.len; i++) {
            WCHAR c = ws.s[i];
            if (isLeftToRightChar(c)) {
                l2r++;
            } else if (isRightToLeftChar(c)) {
                r2l++;
            }
        }
    }
    GetLeftRightCounts(node->child, l2r, r2l);
    // could be: GetLeftRightCounts(node->next, l2r, r2l);
    // but faster if not recursive
    node = node->next;
    goto next;
}

void SetInitialExpandState(TocItem* item, Vec<int>& tocState) {
    while (item) {
        item->isOpenToggled = VecContains(tocState, item->id);
        SetInitialExpandState(item->child, tocState);
        item = item->next;
    }
}

void AddFavoriteFromToc(MainWindow* win, TocItem* dti) {
    int pageNo = 0;
    if (!dti) {
        return;
    }
    if (dti->dest) {
        pageNo = PageDestGetPageNo(dti->dest);
    }
    Str name = dti->title;
    TempStr pageLabel = win->ctrl->GetPageLabelTemp(pageNo);
    AddFavoriteWithLabelAndName(win, pageNo, pageLabel, name);
}

// auto-expand root level ToC nodes if there are at most two
void AutoExpandTopLevelItems(TocItem* root) {
    int count = 0;
    for (auto* item = root; item && item->id != kTocAttachmentsGroupId; item = item->next) {
        if (++count > 2) {
            return;
        }
    }
    for (int i = 0; i < count; i++, root = root->next) {
        if (!root->IsExpanded()) {
            root->isOpenToggled = !root->isOpenToggled;
        }
    }
}

TocItem* FindTocItemByTitleAndPage(TocItem* item, Str title, int pageNo) {
    while (item) {
        if (item->pageNo == pageNo && str::Eq(item->title, title)) {
            return item;
        }
        if (TocItem* found = FindTocItemByTitleAndPage(item->child, title, pageNo)) {
            return found;
        }
        item = item->next;
    }
    return nullptr;
}

// Append a TocItem linked list onto resultFirst/resultLast (updates last).
static void AppendTocSiblingList(TocItem*& resultFirst, TocItem*& resultLast, TocItem* list) {
    if (!list) {
        return;
    }
    if (!resultFirst) {
        resultFirst = list;
    } else {
        resultLast->next = list;
    }
    resultLast = list;
    while (resultLast->next) {
        resultLast = resultLast->next;
    }
}

// Recursively build a filtered copy of the TocItem tree.
// Multi-word filter (command palette style): every word must appear in the
// item's own title to keep that node. Non-matching ancestors are omitted and
// matching descendants are promoted so only fully-matching rows are shown.
// Returns nullptr if nothing matches.
TocItem* FilterTocItemRec(TocItem* item, const StrVec& words) {
    if (!item) {
        return nullptr;
    }
    TocItem* resultFirst = nullptr;
    TocItem* resultLast = nullptr;
    for (TocItem* si = item; si; si = si->next) {
        TocItem* filteredChildren = FilterTocItemRec(si->child, words);
        bool titleMatches = si->title && FilterMatches(si->title, words);
        if (titleMatches) {
            // keep this node; only fully-matching children stay nested under it
            auto* copy = CopyTocItem(si);
            copy->isOpenDefault = true;
            copy->isOpenToggled = false;
            copy->child = filteredChildren;
            for (TocItem* c = copy->child; c; c = c->next) {
                c->parent = copy;
            }
            AppendTocSiblingList(resultFirst, resultLast, copy);
        } else if (filteredChildren) {
            // title does not match every word: drop this node, promote children
            for (TocItem* c = filteredChildren; c; c = c->next) {
                c->parent = nullptr;
            }
            AppendTocSiblingList(resultFirst, resultLast, filteredChildren);
        }
    }
    return resultFirst;
}

// navigate to a TocItem regardless of whether it points to a page in this
// document or to an external destination (used by the command palette, where
// the user explicitly picked the item so we always honor it)
// navigate to a TocItem (used by the command palette's TOC mode)
void GoToTocItem(MainWindow* win, TocItem* tocItem) {
    if (!win || !tocItem) {
        return;
    }
    auto* data = NewGoToTocLinkData(win, tocItem, true);
    if (!data) {
        return;
    }
    auto fn = MkFunc0<GoToTocLinkData>(GoToTocLink, data);
    uitask::Post(fn, "TaskGoToTocFromPalette");
}

// Where a ToC item points, as {chapter, page}. Page 0 means "somewhere in that
// chapter": chaptered documents resolve an item only once its chapter is laid
// out, and resolving every chapter here would lay out the whole book.
static Location TocItemLocation(DocController* ctrl, TocItem* item, int currChapter) {
    Location loc = item->loc;
    if (loc.chapter < 1) {
        return item->pageNo >= 1 ? LocFromPageNo(item->pageNo) : kInvalidLocation;
    }
    if (loc.page < 1 && loc.chapter == currChapter && item->dest) {
        Location resolved = ctrl->ResolveDest(item->dest);
        if (resolved.IsValid()) {
            return resolved;
        }
    }
    return loc;
}

static int CmpLocation(Location a, Location b) {
    if (a.chapter != b.chapter) {
        return a.chapter < b.chapter ? -1 : 1;
    }
    if (a.page != b.page) {
        return a.page < b.page ? -1 : 1;
    }
    return 0;
}

struct AdjacentTocItem {
    DocController* ctrl = nullptr;
    Location curr;
    bool next = true;
    TocItem* best = nullptr;
    Location bestLoc;
};

// Next: the first item after the current page. Previous: the last one before
// it, so from inside a chapter it goes to that chapter's start, like a media
// player. Items on the same page tie; the first one in the tree wins.
static void FindAdjacentTocItemRec(AdjacentTocItem& d, TocItem* item) {
    for (; item; item = item->next) {
        Location loc = TocItemLocation(d.ctrl, item, d.curr.chapter);
        if (loc.chapter >= 1) {
            int cmp = CmpLocation(loc, d.curr);
            bool candidate = d.next ? cmp > 0 : cmp < 0;
            if (candidate && d.best) {
                int cmpBest = CmpLocation(loc, d.bestLoc);
                candidate = d.next ? cmpBest < 0 : cmpBest > 0;
            }
            if (candidate) {
                d.best = item;
                d.bestLoc = loc;
            }
        }
        FindAdjacentTocItemRec(d, item->child);
    }
}

// CmdGoToPrevChapter / CmdGoToNextChapter: go to the previous / next ToC entry.
// Returns false when there is none.
bool GoToAdjacentChapter(MainWindow* win, bool next) {
    DocController* ctrl = win ? win->ctrl : nullptr;
    if (!ctrl || ctrl->AsMarkdown()) {
        return false;
    }
    TocTree* tree = ctrl->GetToc();
    if (!tree || !tree->root) {
        return false;
    }
    AdjacentTocItem d;
    d.ctrl = ctrl;
    d.curr = ctrl->CurrentLocation();
    d.next = next;
    FindAdjacentTocItemRec(d, tree->root->child);
    if (!d.best) {
        return false;
    }
    GoToTocItem(win, d.best);
    return true;
}

// find the closest item in tree view to a given page number
TocItem* TreeItemForPageNo(TreeModel* tm, int pageNo) {
    if (!tm) {
        return nullptr;
    }
    TocItem* bestMatch = nullptr;
    int bestMatchPageNo = 0;
    int nItems = 0;
    for (TreeItem ti : TreeModelItems(tm)) {
        auto* tocItem = (TocItem*)ti;
        if (!tocItem || IsTocFavorite(tocItem)) {
            continue;
        }
        if (!bestMatch) {
            // if nothing else matches, match the root node
            bestMatch = tocItem;
        }
        ++nItems;
        int page = tocItem->pageNo;
        if ((page <= pageNo) && (page >= bestMatchPageNo) && (page >= 1)) {
            bestMatch = tocItem;
            bestMatchPageNo = page;
            if (pageNo == bestMatchPageNo) {
                // we can stop earlier if we found the exact match
                break;
            }
        }
    }
    // if there's only one item, we want to unselect it so that it can
    // be selected by the user
    if (nItems < 2) {
        return nullptr;
    }
    return bestMatch;
}

// closest item (in tree order) whose loc.chapter matches, preferring an exact
// pageNo match; chaptered docs need chapter-first matching because unresolved
// items all share pageNo == -1, so TreeItemForPageNo can't tell them apart
TocItem* TreeItemForChapter(TreeModel* tm, int chapter, int pageNo) {
    if (!tm || chapter < 1) {
        return nullptr;
    }
    TocItem* match = nullptr;
    int matchPageNo = 0;
    for (TreeItem ti : TreeModelItems(tm)) {
        auto* tocItem = (TocItem*)ti;
        if (!tocItem || tocItem->loc.chapter != chapter) {
            continue;
        }
        if (!match) {
            match = tocItem;
            matchPageNo = tocItem->pageNo;
        }
        int page = tocItem->pageNo;
        if (page >= 1 && page <= pageNo && page >= matchPageNo) {
            match = tocItem;
            matchPageNo = page;
            if (page == pageNo) {
                break;
            }
        }
    }
    return match;
}

void OpenAttachment(WindowTab* tab, Str fileName, int attachmentNo) {
    if (!tab || !tab->AsFixed()) {
        return;
    }
    EngineBase* engine = tab->AsFixed()->GetEngine();
    Str data = EngineMupdfLoadAttachment(engine, attachmentNo);
    if (len(data) == 0) {
        return;
    }
    OpenDocumentFromMemory(tab->win, data, fileName);
    str::Free(data);
}

void GoToTocTreeItem(MainWindow* win, TocItem* tocItem, bool allowExternal) {
    if (!tocItem) {
        return;
    }
    bool validPage = (tocItem->pageNo > 0);
    bool isScroll = IsScrollToLink(tocItem->dest);
    bool hasChapterDest = tocItem->dest && tocItem->dest->loc.chapter >= 1;
    if (validPage || allowExternal || isScroll || hasChapterDest) {
        // delay changing the page until the tree messages have been handled
        auto* data = NewGoToTocLinkData(win, tocItem, false);
        if (!data) {
            return;
        }
        auto fn = MkFunc0<GoToTocLinkData>(GoToTocLink, data);
        uitask::Post(fn, "TaskGoToTocTreeItem");
    }
}
