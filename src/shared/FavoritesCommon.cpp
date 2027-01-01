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
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "FileHistory.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "AppSettings.h"
#include "Menu.h"
#include "SumatraDialogs.h"
#include "Translations.h"
#include "Accelerators.h"
#include "Tabs.h"
#include "Theme.h"
#include "PagePosition.h"
#include "FilterUtil.h"
#include "Favorites.h"

FavTreeItem::~FavTreeItem() {
    str::Free(text);
    DeleteVecMembers(children);
}

FavTreeModel::~FavTreeModel() {
    delete root;
}

TreeItem FavTreeModel::Root() {
    return (TreeItem)root;
}

Str FavTreeModel::Text(TreeItem ti) {
    auto* fti = (FavTreeItem*)ti;
    return fti->text;
}

TreeItem FavTreeModel::Parent(TreeItem ti) {
    auto* fti = (FavTreeItem*)ti;
    return (TreeItem)fti->parent;
}

int FavTreeModel::ChildCount(TreeItem ti) {
    auto* fti = (FavTreeItem*)ti;
    if (!fti) {
        return 0;
    }
    int n = len(fti->children);
    return n;
}

TreeItem FavTreeModel::ChildAt(TreeItem ti, int idx) {
    auto* fti = (FavTreeItem*)ti;
    auto* res = fti->children[idx];
    return (TreeItem)res;
}

bool FavTreeModel::IsExpanded(TreeItem ti) {
    auto* fti = (FavTreeItem*)ti;
    return fti->isExpanded;
}

void FavTreeModel::SetUserData(TreeItem ti, uintptr_t userData) {
    ReportIf(ti == TreeModel::kNullItem);
    FavTreeItem* treeItem = (FavTreeItem*)ti;
    treeItem->userData = userData;
}

uintptr_t FavTreeModel::GetUserData(TreeItem ti) {
    ReportIf(ti == TreeModel::kNullItem);
    FavTreeItem* treeItem = (FavTreeItem*)ti;
    return treeItem->userData;
}

FileState* GetByFavorite(Favorite* fn) {
    FileState* ds;
    for (int i = 0; (ds = FileHistoryGet(i)) != nullptr; i++) {
        if (VecContains(*ds->favorites, fn)) {
            return ds;
        }
    }
    return nullptr;
}

static int idxCache = -1;

FileState* GetFavByFilePath(Str filePath) {
    // it's likely that we'll ask about the info for the same
    // file as in previous call, so use one element cache
    FileState* fs = FileHistoryGet(idxCache);
    if (fs && str::Eq(fs->filePath, filePath)) {
        return fs;
    }
    // Full paths only: FindByPath avoids basename collisions (two files named
    // the same in different folders must not share favorites).
    fs = FileHistoryFindByPath(filePath);
    idxCache = -1;
    if (fs && FileHistoryStates()) {
        int n = len(*FileHistoryStates());
        for (int i = 0; i < n; i++) {
            if ((*FileHistoryStates())[i] == fs) {
                idxCache = i;
                break;
            }
        }
    }
    return fs;
}

// Positions and names may coincide, and sorting can change the index. Never
// retain a Favorite pointer in a controller or a posted navigation task.
int FavoriteId(Favorite* fav) {
    static int nextId = 0;
    if (!fav->runtimeId) {
        fav->runtimeId = ++nextId;
    }
    return fav->runtimeId;
}

Favorite* FindFavoriteById(FileState* fs, int id) {
    if (fs && fs->favorites && id) {
        for (Favorite* f : *fs->favorites) {
            if (f->runtimeId == id) {
                return f;
            }
        }
    }
    return nullptr;
}

static void StopTrackingFavorite(FileState* fs, int onlyId = 0) {
    // A second view of this file must not keep writing to the old thread.
    for (MainWindow* win : gWindows) {
        for (int i = 0; i < win->TabCount(); i++) {
            DisplayModel* other = win->GetTab(i)->AsFixed();
            int id = other ? other->floatingFavoriteId : 0;
            if (id && (onlyId ? id == onlyId : FindFavoriteById(fs, id) != nullptr)) {
                other->floatingFavoriteId = 0;
            }
        }
    }
}

static void ActivateFavorite(DisplayModel* dm, FileState* fs, int id) {
    StopTrackingFavorite(fs);
    if (dm) {
        dm->floatingFavoriteId = id;
    }
}

PointF CurrentFavoriteScrollPos(MainWindow* win, int pageNo) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return PointF(-1, -1);
    }
    ScrollState ss = dm->GetScrollState();
    if (ss.page != pageNo) {
        return PointF(-1, -1);
    }
    return PointF((float)ss.x, (float)ss.y);
}

// Restore the favorite's page and the stored position on it. addNavPt so
// Navigate Back returns to wherever we jumped from.
bool ApplyFavoriteView(MainWindow* win, Str pageNoStr, PointF scrollPos, bool addNavPt) {
    if (!win || !win->IsDocLoaded() || !win->ctrl) {
        return false;
    }
    StoredPagePos pos = ParseStoredPagePos(pageNoStr);
    int pageNo = pos.pageNo;
    if (pos.bookmark || win->ctrl->HasChapters()) {
        Location loc =
            pos.bookmark ? win->ctrl->LookupBookmark(pos.bookmark) : LocationFromFlatPageNo(win->ctrl, pageNo);
        if (!loc.IsValid()) {
            return false;
        }
        if (!win->AsFixed() || (scrollPos.x == -1 && scrollPos.y == -1)) {
            win->ctrl->GoToLocation(loc, addNavPt);
            return true;
        }
        pageNo = win->ctrl->PageNoFromLocation(loc);
    }
    if (!win->ctrl->ValidPageNo(pageNo)) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (dm) {
        if (addNavPt) {
            dm->AddNavPoint();
        }
        dm->SetScrollState(ScrollState(pageNo, scrollPos.x, scrollPos.y));
        return true;
    }
    win->ctrl->GoToPage(pageNo, addNavPt);
    return true;
}

void JumpToFavorite(MainWindow* win, Favorite* fav) {
    if (!win || !fav) {
        return;
    }
    FileState* fs = GetByFavorite(fav);
    int id = fav->floating ? FavoriteId(fav) : 0;
    if (ApplyFavoriteView(win, fav->pageNo, fav->scrollPos, true)) {
        ActivateFavorite(win->AsFixed(), fs, id);
    }
    win->Focus();
}

// identity for a chaptered doc's favorite: a flat pageNo shifts as chapters
// lay out, so a bookmarked favorite is matched by its (chapter, page) hint
// instead, when the caller has a Location to compare against
bool IsPageInFavorites(Str filePath, int pageNo, DocController* ctrl) {
    FileState* fav = GetFavByFilePath(filePath);
    if (!fav || !fav->favorites) {
        return false;
    }
    Location loc = (ctrl && ctrl->HasChapters() && pageNo >= 1) ? ctrl->LocationFromPageNo(pageNo) : kInvalidLocation;
    for (int i = 0; i < len(*fav->favorites); i++) {
        Favorite* fn = (*fav->favorites)[i];
        StoredPagePos pos = ParseStoredPagePos(fn->pageNo);
        if (pos.bookmark && loc.IsValid()) {
            if (BookmarkLocationHint(pos.bookmark) == loc) {
                return true;
            }
            continue;
        }
        if (pageNo == pos.pageNo) {
            return true;
        }
    }
    return false;
}

// tuple order: chapter first, then page within chapter
static bool LocLess(Location a, Location b) {
    if (a.chapter != b.chapter) {
        return a.chapter < b.chapter;
    }
    return a.page < b.page;
}

// navigate to the nearest favorite (bookmark) page after / before the current
// page in the open document (issue #3744)
void GoToNextFavorite(MainWindow* win, bool forward) {
    if (!win || !win->IsDocLoaded()) {
        return;
    }
    FileState* fs = GetFavByFilePath(win->ctrl->GetFilePath());
    if (!fs || len(*fs->favorites) == 0) {
        return;
    }
    DocController* ctrl = win->ctrl;
    int cur = win->currPageNo;
    // chaptered docs: compare by (chapter, page) hint, not the flat pageNo,
    // which shifts as chapters lay out
    if (ctrl->HasChapters()) {
        Location curLoc = ctrl->CurrentLocation();
        Favorite* bestFav = nullptr;
        Location bestLoc{};
        for (Favorite* fav : *fs->favorites) {
            StoredPagePos pos = ParseStoredPagePos(fav->pageNo);
            Location favLoc = pos.bookmark ? BookmarkLocationHint(pos.bookmark) : ctrl->LocationFromPageNo(pos.pageNo);
            if (!favLoc.IsValid()) {
                continue;
            }
            if (forward) {
                if (LocLess(curLoc, favLoc) && (!bestFav || LocLess(favLoc, bestLoc))) {
                    bestFav = fav;
                    bestLoc = favLoc;
                }
            } else {
                if (LocLess(favLoc, curLoc) && (!bestFav || LocLess(bestLoc, favLoc))) {
                    bestFav = fav;
                    bestLoc = favLoc;
                }
            }
        }
        if (bestFav) {
            JumpToFavorite(win, bestFav);
        }
        return;
    }
    // pick the favorite page closest to the current page in the requested
    // direction (no wrap-around)
    Favorite* bestFav = nullptr;
    int bestPage = 0;
    for (int i = 0; i < len(*fs->favorites); i++) {
        Favorite* fav = (*fs->favorites)[i];
        int p = ParseStoredPagePos(fav->pageNo).pageNo;
        if (forward) {
            if (p > cur && (!bestFav || p < bestPage)) {
                bestFav = fav;
                bestPage = p;
            }
        } else {
            if (p < cur && (!bestFav || p > bestPage)) {
                bestFav = fav;
                bestPage = p;
            }
        }
    }
    if (bestFav) {
        JumpToFavorite(win, bestFav);
    }
}

static Favorite* FindByPage(FileState* ds, Str storedPagePos, Location loc = kInvalidLocation, Str pageLabel = {}) {
    if (!ds || !ds->favorites) {
        return nullptr;
    }
    auto* favs = ds->favorites;
    int n = len(*favs);
    if (pageLabel) {
        for (int i = 0; i < n; i++) {
            auto* fav = (*favs)[i];
            if (!fav->floating && str::Eq(fav->pageLabel, pageLabel)) {
                return fav;
            }
        }
    }
    StoredPagePos pos = ParseStoredPagePos(storedPagePos);
    for (int i = 0; i < n; i++) {
        auto* fav = (*favs)[i];
        if (fav->floating) {
            continue;
        }
        StoredPagePos favPos = ParseStoredPagePos(fav->pageNo);
        if (favPos.bookmark && loc.IsValid()) {
            if (BookmarkLocationHint(favPos.bookmark) == loc) {
                return fav;
            }
            continue;
        }
        if (pos.bookmark && favPos.bookmark) {
            if (str::Eq(pos.bookmark, favPos.bookmark)) {
                return fav;
            }
            continue;
        }
        if (pos.pageNo == favPos.pageNo) {
            return fav;
        }
    }
    return nullptr;
}

static int SortByPageNo(Favorite* const* a, Favorite* const* b) {
    Favorite* na = *a;
    Favorite* nb = *b;
    StoredPagePos pa = ParseStoredPagePos(na->pageNo);
    StoredPagePos pb = ParseStoredPagePos(nb->pageNo);
    if (pa.bookmark && pb.bookmark) {
        Location la = BookmarkLocationHint(pa.bookmark);
        Location lb = BookmarkLocationHint(pb.bookmark);
        if (la != lb) {
            return LocLess(la, lb) ? -1 : 1;
        }
    }
    return pa.pageNo - pb.pageNo;
}

// Sort by user name if set, else page label; page number breaks ties and is
// the only key when neither favorite has a name/label (issue #2277).
static int SortByName(Favorite* const* a, Favorite* const* b) {
    Favorite* na = *a;
    Favorite* nb = *b;
    Str sa = na->name;
    if (len(sa) == 0) {
        sa = na->pageLabel;
    }
    Str sb = nb->name;
    if (len(sb) == 0) {
        sb = nb->pageLabel;
    }
    if (sa || sb) {
        if (len(sa) == 0) {
            return 1;
        }
        if (len(sb) == 0) {
            return -1;
        }
        int n = str::CmpNatural(sa, sb);
        if (n != 0) {
            return n;
        }
    }
    return SortByPageNo(a, b);
}

bool FavoritesSortedByName() {
    return str::EqI(gSettings->favoritesOrder, StrL("name"));
}

static void SortFileFavorites(FileState* fs) {
    if (!fs || !fs->favorites || len(*fs->favorites) < 2) {
        return;
    }
    // the order set in Edit Favorites
    if (str::EqI(gSettings->favoritesOrder, StrL("manual"))) {
        return;
    }
    if (FavoritesSortedByName()) {
        VecSort(*fs->favorites, SortByName);
    } else {
        VecSort(*fs->favorites, SortByPageNo);
    }
}

static void SortAllFavorites() {
    FileState* fs;
    for (int i = 0; (fs = FileHistoryGet(i)) != nullptr; i++) {
        SortFileFavorites(fs);
    }
}

// toggle alphabetical order, re-sort, refresh trees, and save settings
void ToggleSortFavoritesByName() {
    str::ReplaceWithCopy(&gSettings->favoritesOrder, FavoritesSortedByName() ? StrL("page") : StrL("name"));
    SortAllFavorites();
    RememberFavTreeExpansionStateForAllWindows();
    UpdateFavoritesTreeForAllWindows();
    ScheduleSaveSettings();
}

// The Edit Favorites list: each file with favorites, sorted like the Favorites
// tree, followed by its favorites.
void BuildFavEditRows(Vec<FavEditRow>& rows) {
    VecReset(rows);
    StrVec paths;
    GetSortedFilePaths(paths);
    for (int i = 0; i < len(paths); i++) {
        FileState* fs = GetFavByFilePath(paths[i]);
        if (!fs || !fs->favorites || len(*fs->favorites) == 0) {
            continue;
        }
        SortFileFavorites(fs);
        VecAppend(rows, FavEditRow{fs, nullptr});
        for (Favorite* fav : *fs->favorites) {
            VecAppend(rows, FavEditRow{fs, fav});
        }
    }
}

// a file row is its file name, a favorite row is indented under it
TempStr FavEditRowTextTemp(const FavEditRow& row) {
    if (!row.fav) {
        return path::GetBaseNameTemp(row.fs->filePath);
    }
    return str::JoinTemp(StrL("      "), FavReadableNameTemp(row.fav));
}

static void FavoritesEdited() {
    RememberFavTreeExpansionStateForAllWindows();
    UpdateFavoritesTreeForAllWindows();
    ScheduleSaveSettings();
}

bool CanUpdateFavorite(MainWindow* win, FileState* fs, Favorite* fav) {
    return win && fav && !fav->isTemporary && fs && IsMainWindowValidAndNotClosing(win) && win->ctrl &&
           GetFavByFilePath(win->ctrl->GetFilePath()) == fs;
}

// Return whether the visible page label/order needs refreshing. Preserve
// the precise offset even if the first page is only partially visible.
static bool StoreFavoritePosition(DocController* ctrl, Favorite* fav, const ScrollState& ss) {
    fav->scrollPos = PointF((float)ss.x, (float)ss.y);
    TempStr page = StoredPagePosForPageTemp(ctrl, ss.page);
    if (str::Eq(fav->pageNo, page)) {
        return false;
    }
    str::ReplaceWithCopy(&fav->pageNo, page);
    Str label;
    if (!ctrl->HasChapters()) {
        label = ctrl->GetPageLabelTemp(ss.page);
        if (str::Eq(label, fmt("%d", ss.page))) {
            label = {};
        }
    }
    str::ReplaceWithCopy(&fav->pageLabel, label);
    return true;
}

void UpdateFavoritePosition(MainWindow* win, FileState* fs, Favorite* fav) {
    if (!CanUpdateFavorite(win, fs, fav)) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    ScrollState ss = dm ? dm->GetScrollState() : ScrollState(win->ctrl->CurrentPageNo(), -1, -1);
    StoreFavoritePosition(win->ctrl, fav, ss);
    if (fav->floating) {
        ActivateFavorite(dm, fs, FavoriteId(fav));
    }
    SortFileFavorites(fs);
    FavoritesEdited();
}

void SetFavoriteFloating(FileState* fs, Favorite* fav, bool floating) {
    if (!fs || !fav || fav->isTemporary || fav->floating == floating) {
        return;
    }
    fav->floating = floating;
    // Invalidate any previous activation, including a toggle off and on
    // without an intervening scroll.
    if (!floating && fav->runtimeId) {
        StopTrackingFavorite(fs, fav->runtimeId);
    }
    FavoritesEdited();
}

void UpdateFloatingFavorite(DisplayModel* dm) {
    FileState* fs = GetFavByFilePath(dm->GetFilePath());
    Favorite* fav = FindFavoriteById(fs, dm->floatingFavoriteId);
    if (!fav || !fav->floating) {
        dm->floatingFavoriteId = 0;
        return;
    }
    // Same-page scrolls need no tree rebuild or settings write per tick.
    // The new offset is part of the next regular settings save.
    if (StoreFavoritePosition(dm, fav, dm->GetScrollState())) {
        SortFileFavorites(fs);
        uitask::Post(MkFunc0Void(FavoritesEdited), "FloatingFavoritePageChanged");
    }
}

// an empty name shows the page instead
void RenameFavorite(FileState* fs, Favorite* fav, Str name) {
    if (!fs || !fav) {
        return;
    }
    TempStr s = str::DupTemp(name);
    str::TrimWSInPlace(s, str::TrimOpt::Both);
    str::ReplaceWithCopy(&fav->name, len(s) > 0 ? Str(s) : Str{});
    SortFileFavorites(fs);
    FavoritesEdited();
}

bool CanMoveFavorite(FileState* fs, Favorite* fav, FavMove dir) {
    if (!fs || !fs->favorites || !fav) {
        return false;
    }
    int idx = VecFind(*fs->favorites, fav);
    if (idx < 0) {
        return false;
    }
    return dir == FavMove::Up ? idx > 0 : idx < len(*fs->favorites) - 1;
}

// Moving a favorite keeps the order from then on (FavoritesOrder = manual).
void MoveFavorite(FileState* fs, Favorite* fav, FavMove dir) {
    if (!CanMoveFavorite(fs, fav, dir)) {
        return;
    }
    Vec<Favorite*>& favs = *fs->favorites;
    int idx = VecFind(favs, fav);
    int other = dir == FavMove::Up ? idx - 1 : idx + 1;
    favs[idx] = favs[other];
    favs[other] = fav;
    str::ReplaceWithCopy(&gSettings->favoritesOrder, StrL("manual"));
    FavoritesEdited();
}

void AddOrReplaceFav(Str filePath, Str storedPagePos, Str name, Str pageLabel, PointF scrollPos,
                     Location loc = kInvalidLocation) {
    FileState* fav = GetFavByFilePath(filePath);
    if (!fav) {
        // we were asked to add a favorite for current file but couldn't find
        // history for this file
        fav = NewFileState(filePath);
        FileHistoryAppend(fav);
    }

    Favorite* fn = FindByPage(fav, storedPagePos, loc, pageLabel);
    if (fn) {
        str::ReplaceWithCopy(&fn->name, name);
        ReportIf(fn->pageLabel && !str::Eq(fn->pageLabel, pageLabel));
        fn->scrollPos = scrollPos;
        str::ReplaceWithCopy(&fn->pageNo, storedPagePos);
        SortFileFavorites(fav);
    } else {
        fn = NewFavorite(storedPagePos, name, pageLabel);
        fn->scrollPos = scrollPos;
        VecAppend(*fav->favorites, fn);
        SortFileFavorites(fav);
    }
}

// Name used for the Sioyek-style "search start" mark (issue #5726).
static Str SearchStartFavName() {
    return StrL("/");
}

static Favorite* FindByName(FileState* ds, Str name) {
    if (!ds || !ds->favorites || len(name) == 0) {
        return nullptr;
    }
    for (Favorite* fav : *ds->favorites) {
        if (str::Eq(fav->name, name)) {
            return fav;
        }
    }
    return nullptr;
}

// Silently set/update favorite "/" to the current page so the user can jump
// back after searching (command palette $ Favorites, or the Favorites sidebar).
// Session-only: isTemporary is true so SerializeStruct skips the entry when
// writing settings (issue #5862).
void SetSearchStartFavorite(MainWindow* win) {
    if (!win || !win->IsDocLoaded() || !win->ctrl) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || len(tab->filePath) == 0) {
        return;
    }
    int pageNo = win->currPageNo;
    if (pageNo < 1) {
        pageNo = win->ctrl->CurrentPageNo();
    }
    if (!win->ctrl->ValidPageNo(pageNo)) {
        return;
    }

    Str path = tab->filePath;
    TempStr pageLabel = win->ctrl->GetPageLabelTemp(pageNo);
    TempStr plainLabel = fmt("%d", pageNo);
    bool needsLabel = pageLabel && !str::Eq(plainLabel, pageLabel) && !win->ctrl->HasChapters();
    Str pl = needsLabel ? pageLabel : Str{};

    FileState* fs = GetFavByFilePath(path);
    if (!fs) {
        fs = NewFileState(path);
        FileHistoryAppend(fs);
    }

    Str markName = SearchStartFavName();
    Favorite* fn = FindByName(fs, markName);
    PointF scrollPos = CurrentFavoriteScrollPos(win, pageNo);
    TempStr storedPos = StoredPagePosForPageTemp(win->ctrl, pageNo);
    if (fn) {
        if (fn->isTemporary && str::Eq(fn->pageNo, storedPos) && str::Eq(fn->pageLabel, pl) &&
            fn->scrollPos.x == scrollPos.x && fn->scrollPos.y == scrollPos.y) {
            return; // already marks this view
        }
        str::ReplaceWithCopy(&fn->pageNo, storedPos);
        str::ReplaceWithCopy(&fn->pageLabel, pl);
        fn->scrollPos = scrollPos;
        // mark as session-only even if a prior build persisted a "/" entry
        fn->isTemporary = true;
        SortFileFavorites(fs);
    } else {
        fn = NewFavorite(storedPos, markName, pl);
        fn->isTemporary = true;
        fn->scrollPos = scrollPos;
        VecAppend(*fs->favorites, fn);
        SortFileFavorites(fs);
    }
    UpdateFavoritesTreeForAllWindows();
}

static void RemoveFav(Str filePath, int pageNo, Location loc = kInvalidLocation) {
    FileState* fav = GetFavByFilePath(filePath);
    if (!fav || !fav->favorites) {
        return;
    }
    for (int i = 0; i < len(*fav->favorites); i++) {
        Favorite* fn = (*fav->favorites)[i];
        StoredPagePos pos = ParseStoredPagePos(fn->pageNo);
        if (pos.bookmark && loc.IsValid()) {
            if (BookmarkLocationHint(pos.bookmark) == loc) {
                VecRemove(*fav->favorites, fn);
                DeleteFavorite(fn);
                break;
            }
            continue;
        }
        if (pageNo == pos.pageNo) {
            VecRemove(*fav->favorites, fn);
            DeleteFavorite(fn);
            break;
        }
    }

    if (!SettingsRememberOpenedFiles() && 0 == len(*fav->favorites)) {
        FileHistoryRemove(fav);
        DeleteFileState(fav);
    }
}

void RemoveAllFavForFile(Str filePath) {
    FileState* fav = GetFavByFilePath(filePath);
    if (!fav) {
        return;
    }

    for (int i = 0; i < len(*fav->favorites); i++) {
        DeleteFavorite((*fav->favorites)[i]);
    }
    VecReset(*fav->favorites);

    if (!SettingsRememberOpenedFiles()) {
        FileHistoryRemove(fav);
        DeleteFileState(fav);
    }
}

bool HasFavorites() {
    FileState* ds;
    for (int i = 0; (ds = FileHistoryGet(i)) != nullptr; i++) {
        if (len(*ds->favorites) > 0) {
            return true;
        }
    }
    return false;
}

// caller has to free() the result
// shared with CommandPalette.cpp (favorites mode)
static TempStr FavLabelTemp(Favorite* fn) {
    StoredPagePos pos = ParseStoredPagePos(fn->pageNo);
    bool isChaptered = len(pos.bookmark) > 0;
    bool showChapter = isChaptered && gSettings && gSettings->showChaptersInEbooks;
    int chapter = 0, page = 0;
    if (isChaptered) {
        Location loc = BookmarkLocationHint(pos.bookmark);
        chapter = loc.chapter;
        page = loc.page;
    }

    Str label = fn->pageLabel;
    if (len(label) == 0 && !isChaptered) {
        label = fmt("%d", pos.pageNo);
    }
    // no flat page was stored; the bookmark's page is the page within the chapter
    if (len(label) == 0 && isChaptered && !showChapter && page >= 1) {
        label = fmt("%d", page);
    }

    if (fn->name) {
        TempStr loc;
        if (showChapter) {
            loc = fmt(Tr("(chapter %d page %d)").s, chapter, page);
        } else {
            loc = fmt(Tr("(page %s)").s, label);
        }
        return str::JoinTemp(fn->name, StrL(" "), loc);
    }
    if (showChapter) {
        return fmt(Tr("Chapter %d Page %d").s, chapter, page);
    }
    return fmt(Tr("Page %s").s, label);
}

TempStr FavReadableNameTemp(Favorite* fn) {
    TempStr label = FavLabelTemp(fn);
    return fn->floating ? fmt("%s · %s", Tr("Floating"), label) : label;
}

TempStr FavCompactReadableNameTemp(FileState* fav, Favorite* fn, bool isCurrent) {
    TempStr rn = FavReadableNameTemp(fn);
    if (isCurrent) {
        return fmt("%s : %s", Tr("Current File"), rn);
    }
    TempStr fp = path::GetBaseNameTemp(fav->filePath);
    // Keep the favorite's name first in compact menu entries so a long file
    // name doesn't push the user's description out of view (fixes #829, #2236).
    return fmt("%s : %s", rn, fp);
}

// Compact rows in the Favorites tree lead with the bold source filename so
// single-favorite files line up with the file nodes used for grouped entries.
static TempStr FavTreeCompactReadableNameTemp(FileState* fav, Favorite* fn) {
    TempStr fp = path::GetBaseNameTemp(fav->filePath);
    TempStr rn = FavReadableNameTemp(fn);
    return fmt("%s : %s", fp, rn);
}

// A generated menu command follows an identity even after a move. User
// commands with an explicit page continue to resolve by page.
static const Str kFavoriteIdArg = StrL("favoriteId");

void SetFavCmdIds(Vec<FavMenuEntry>& favs) {
    Vec<CustomCommand*> cmds;
    GetCommandsWithOrigId(cmds, CmdFavorite);
    for (CustomCommand* cmd : cmds) {
        Str filePath = GetCommandStringArg(cmd, kCmdArgFilePath, {});
        int id = ParseInt(GetCommandStringArg(cmd, kFavoriteIdArg, {}));
        for (FavMenuEntry& fe : favs) {
            if (fe.cmdId == 0 && str::EqI(filePath, fe.filePath) && id == fe.favoriteId) {
                fe.cmdId = cmd->id;
                break;
            }
        }
    }

    for (FavMenuEntry& fe : favs) {
        if (fe.cmdId != 0) {
            continue;
        }
        CommandArg* args = NewStringArg(kCmdArgFilePath, fe.filePath);
        args->next = NewStringArg(kFavoriteIdArg, fmt("%d", fe.favoriteId));
        fe.cmdId = CreateCustomCommand(StrL("CmdFavorite"), CmdFavorite, args)->id;
    }
}

static bool SortByBaseFileName(Str s1, Str s2) {
    if (len(s1) == 0) {
        if (len(s2) == 0) {
            return false;
        }
        return true;
    }
    if (len(s2) == 0) {
        return false;
    }
    TempStr base1 = path::GetBaseNameTemp(s1);
    TempStr base2 = path::GetBaseNameTemp(s2);
    int n = str::CmpNatural(base1, base2);
    return n < 0;
}

void GetSortedFilePaths(StrVec& filePathsSortedOut, FileState* toIgnore) {
    FileState* fs;
    for (int i = 0; (fs = FileHistoryGet(i)) != nullptr; i++) {
        if (len(*fs->favorites) > 0 && fs != toIgnore) {
            filePathsSortedOut.Append(fs->filePath);
        }
    }
    Sort(&filePathsSortedOut, SortByBaseFileName);
}

// find the Favorites tab in this window, or nullptr
WindowTab* FindFavoritesTab(MainWindow* win) {
    if (!win) {
        return nullptr;
    }
    for (WindowTab* tab : win->Tabs()) {
        if (tab->IsFavoritesTab()) {
            return tab;
        }
    }
    return nullptr;
}

void GoToFavoritePage(GoToFavoritePageData* d) {
    MainWindow* win = d->win;
    if (IsMainWindowValidAndNotClosing(win) && win->ctrl) {
        FileState* fs = GetFavByFilePath(win->ctrl->GetFilePath());
        if (Favorite* fav = FindFavoriteById(fs, d->favoriteId)) {
            GoToFavoritePage(win, fav);
        }
    }
    delete d;
}

void GoToFavoriteByCmd(MainWindow* win, CustomCommand* cmd) {
    Str filePath = GetCommandStringArg(cmd, kCmdArgFilePath, {});
    Str pageNo = GetCommandStringArg(cmd, kCmdArgPage, {});
    FileState* fs = GetFavByFilePath(filePath);
    if (!fs) {
        return;
    }
    int id = ParseInt(GetCommandStringArg(cmd, kFavoriteIdArg, {}));
    for (Favorite* fn : *fs->favorites) {
        if (id ? fn->runtimeId == id : str::Eq(fn->pageNo, pageNo)) {
            GoToFavorite(win, fs, fn);
            return;
        }
    }
}

static FavTreeItem* MakeFavTopLevelItem(FileState* fs, bool isExpanded) {
    if (!fs->favorites || len(*fs->favorites) == 0) {
        return nullptr;
    }
    auto* res = new FavTreeItem();
    Favorite* fn = (*fs->favorites)[0];
    res->favorite = fn;

    bool isCollapsed = len(*fs->favorites) == 1;
    if (isCollapsed) {
        isExpanded = false;
    }
    res->isExpanded = isExpanded;

    TempStr baseName = path::GetBaseNameTemp(fs->filePath);
    TempStr text;
    if (isCollapsed) {
        text = FavTreeCompactReadableNameTemp(fs, fn);
    } else {
        text = baseName;
    }
    res->text = str::Dup(text);
    res->fileNameOffset = 0;
    res->fileNameLen = len(baseName);
    return res;
}

// true if every filter word appears in this favorite's searchable text
// (file base name + readable label / optional user name — same idea as palette)
static bool FavMatchesFilter(FileState* fs, Favorite* fn, const StrVec& words) {
    if (len(words) == 0) {
        return true;
    }
    TempStr compact = FavCompactReadableNameTemp(fs, fn);
    if (FilterMatches(compact, words)) {
        return true;
    }
    TempStr baseName = path::GetBaseNameTemp(fs->filePath);
    TempStr rn = FavReadableNameTemp(fn);
    TempStr hay = fmt("%s : %s", baseName, rn);
    return FilterMatches(hay, words);
}

// filter empty => full tree; multi-word (command palette style): every word must
// match. Only rows that match are shown — no "include all children of this file".
FavTreeModel* BuildFavTreeModel(MainWindow* win, Str filter) {
    StrVec words;
    if (filter) {
        SplitFilterToWords(filter, words);
    }
    bool filtering = len(words) > 0;
    auto* res = new FavTreeModel();
    res->root = new FavTreeItem();
    StrVec filePathsSorted;
    GetSortedFilePaths(filePathsSorted);
    for (int i = 0; i < len(filePathsSorted); i++) {
        Str path = filePathsSorted[i];
        FileState* fs = GetFavByFilePath(path);
        ReportIf(!fs);
        if (!fs || !fs->favorites || len(*fs->favorites) == 0) {
            continue;
        }
        // keep in-file order aligned with FavoritesOrder (issue #2277)
        SortFileFavorites(fs);
        TempStr baseName = path::GetBaseNameTemp(fs->filePath);
        int nFavs = len(*fs->favorites);

        if (nFavs == 1) {
            Favorite* fn = (*fs->favorites)[0];
            if (filtering && !FavMatchesFilter(fs, fn, words)) {
                continue;
            }
            FavTreeItem* ti = MakeFavTopLevelItem(fs, false);
            if (ti) {
                VecAppend(res->root->children, ti);
            }
            continue;
        }

        // multi-favorite file
        if (!filtering) {
            auto* parent = new FavTreeItem();
            parent->favorite = (*fs->favorites)[0];
            parent->text = str::Dup(baseName);
            parent->fileNameOffset = 0;
            parent->fileNameLen = len(baseName);
            parent->isExpanded = VecContains(win->expandedFavorites, fs);
            for (int j = 0; j < nFavs; j++) {
                Favorite* fn = (*fs->favorites)[j];
                auto* ti = new FavTreeItem();
                ti->text = str::Dup(FavReadableNameTemp(fn));
                ti->parent = parent;
                ti->favorite = fn;
                VecAppend(parent->children, ti);
            }
            VecAppend(res->root->children, parent);
            continue;
        }

        // filtering: only favorites that match every word, as top-level compact
        // rows so each visible label itself contains all matched terms (nesting
        // under a file parent would show child labels that often lack them).
        for (int j = 0; j < nFavs; j++) {
            Favorite* fn = (*fs->favorites)[j];
            if (!FavMatchesFilter(fs, fn, words)) {
                continue;
            }
            auto* ti = new FavTreeItem();
            ti->favorite = fn;
            ti->text = str::Dup(FavTreeCompactReadableNameTemp(fs, fn));
            ti->fileNameOffset = 0;
            ti->fileNameLen = len(baseName);
            ti->isExpanded = false;
            VecAppend(res->root->children, ti);
        }
    }
    return res;
}

void UpdateFavoritesTreeForAllWindows() {
    for (MainWindow* win : gWindows) {
        UpdateFavoritesTree(win);
    }
}

TocItem* TocItemForPageNo(TocItem* item, int pageNo) {
    TocItem* currItem = nullptr;

    for (; item; item = item->next) {
        if (1 <= item->pageNo && item->pageNo <= pageNo) {
            currItem = item;
        }
        if (item->pageNo >= pageNo) {
            break;
        }

        // find any child item closer to the specified page
        TocItem* subItem = TocItemForPageNo(item->child, pageNo);
        if (subItem) {
            currItem = subItem;
        }
    }

    return currItem;
}

void AddFavoriteWithLabelAndName(MainWindow* win, int pageNo, Str pageLabel, Str nameIn) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->CurrentTab()) {
        return;
    }
    ShowAddFavoriteDialog(win, win->CurrentTab()->filePath, pageNo, pageLabel, nameIn);
}

void AddFavoriteForCurrentPage(MainWindow* win) {
    if (!win->IsDocLoaded()) {
        return;
    }
    int pageNo = win->currPageNo;
    AddFavoriteForPage(win, pageNo);
}

void DelFavorite(Str filePath, int pageNo, DocController* ctrl) {
    if (len(filePath) == 0) {
        return;
    }
    RememberFavTreeExpansionStateForAllWindows();
    Location loc = (ctrl && ctrl->HasChapters() && pageNo >= 1) ? ctrl->LocationFromPageNo(pageNo) : kInvalidLocation;
    RemoveFav(filePath, pageNo, loc);
    UpdateFavoritesTreeForAllWindows();
    ScheduleSaveSettings();
}

void RememberFavTreeExpansionStateForAllWindows() {
    for (int i = 0; i < len(gWindows); i++) {
        RememberFavTreeExpansionState(gWindows[i]);
    }
}

void DelFavorite(FileState* fs, Favorite* fav) {
    if (!fs || !fs->favorites || !fav) {
        return;
    }
    RememberFavTreeExpansionStateForAllWindows();
    VecRemove(*fs->favorites, fav);
    DeleteFavorite(fav);
    if (!SettingsRememberOpenedFiles() && 0 == len(*fs->favorites)) {
        FileHistoryRemove(fs);
        DeleteFileState(fs);
    }
    UpdateFavoritesTreeForAllWindows();
    ScheduleSaveSettings();
}

// Persist a favorite after the Add Favorite dialog's OK (name may be empty).
void ApplyAddFavorite(MainWindow* win, Str filePath, int pageNo, Str pageLabel, Str name) {
    if (len(filePath) == 0 || !IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    DocController* ctrl = win->ctrl;
    TempStr plainLabel = fmt("%d", pageNo);
    bool needsLabel = !str::Eq(plainLabel, pageLabel) && !(ctrl && ctrl->HasChapters());

    RememberFavTreeExpansionStateForAllWindows();
    Str pl = needsLabel ? pageLabel : Str{};
    TempStr storedPos = StoredPagePosForPageTemp(ctrl, pageNo);
    Location loc = (ctrl && ctrl->HasChapters()) ? ctrl->LocationFromPageNo(pageNo) : kInvalidLocation;

    logf("ApplyAddFavorite: '%s' page %d label '%s' name '%s'\n", filePath, pageNo, pageLabel, name);
    AddOrReplaceFav(filePath, storedPos, name, pl, CurrentFavoriteScrollPos(win, pageNo), loc);
    // expand newly added favorites by default
    FileState* fav = GetFavByFilePath(filePath);
    if (fav && len(*fav->favorites) == 2) {
        VecAppend(win->expandedFavorites, fav);
    }
    UpdateFavoritesTreeForAllWindows();
    ScheduleSaveSettings();
}

// Going to a bookmark within current file scrolls to a given page.
// Going to a bookmark in another file, loads the file and scrolls to a page
// (similar to how invoking one of the recently opened files works)
void GoToFavorite(MainWindow* win, FileState* fs, Favorite* fav) {
    ReportIf(!fs || !fav);
    if (!fs || !fav) {
        return;
    }

    int id = FavoriteId(fav);
    Str fp = fs->filePath;
    MainWindow* target =
        win && win->ctrl && GetFavByFilePath(win->ctrl->GetFilePath()) == fs ? win : FindMainWindowByFile(fp, true);
    if (!target) {
        if (!CanAccessDisk()) {
            return;
        }
        // Open directly at the saved view where possible. Floating entries
        // still need the explicit activation once the controller is ready.
        bool restore = !fs->useDefaultState && gSettings->rememberStatePerDocument;
        bool floating = fav->floating;
        if (restore) {
            str::ReplaceWithCopy(&fs->pageNo, fav->pageNo);
            fs->scrollPos = fav->scrollPos;
        }
        target = LoadDocument(win, fp);
        if (!target || (restore && !floating)) {
            return;
        }
    }
    auto* data = new GoToFavoritePageData{target, id};
    auto fn = MkFunc0<GoToFavoritePageData>(GoToFavoritePage, data);
    uitask::Post(fn, "TaskGoToFavorite");
}

void AddFavoriteForPage(MainWindow* win, int pageNo) {
    Str name;
    auto* tab = win->CurrentTab();
    auto* ctrl = tab ? tab->ctrl : nullptr;
    if (!ctrl) {
        return;
    }
    if (ctrl->HasToc()) {
        // use the current ToC heading as default name
        auto* docTree = ctrl->GetToc();
        TocItem* root = docTree ? docTree->root : nullptr;
        TocItem* item = TocItemForPageNo(root, pageNo);
        if (item) {
            name = item->title;
        }
    }
    TempStr pageLabel;
    if (ShowChapterUi(ctrl)) {
        Location loc = ctrl->LocationFromPageNo(pageNo);
        pageLabel = fmt("%d/%d", loc.chapter, loc.page);
    } else {
        pageLabel = ctrl->GetPageLabelTemp(pageNo);
    }
    AddFavoriteWithLabelAndName(win, pageNo, pageLabel, name);
}

void AppendFavMenuItems(MenuRef m, FileState* f, Vec<FavMenuEntry>& favs, int& idx, bool combined, bool isCurrent) {
    ReportIf(!f);
    if (!f) {
        return;
    }
    for (int i = 0; i < len(*f->favorites); i++) {
        if (i >= kMaxFavMenus) {
            return;
        }
        Favorite* fn = (*f->favorites)[i];
        int cmdId = favs[idx++].cmdId;
        TempStr s;
        if (combined) {
            s = FavCompactReadableNameTemp(f, fn, isCurrent);
        } else {
            s = FavReadableNameTemp(fn);
        }
        MenuAppendString(m, s, cmdId);
    }
}

// Called when a user opens "Favorites" top-level menu. We need to construct
// the menu:
// - disable add/remove menu items if no document is opened
// - if a document is opened and the page is already bookmarked,
//   disable "add" menu item and enable "remove" menu item
// - if a document is opened and the page is not bookmarked,
//   enable "add" menu item and disable "remove" menu item
void RebuildFavMenu(MainWindow* win, MenuRef menu) {
    if (!win->IsDocLoaded()) {
        MenuSetEnabled(menu, CmdFavoriteAdd, false);
        MenuSetEnabled(menu, CmdFavoriteDel, false);
        AppendFavMenus(menu, {});
    } else {
        DocController* ctrl = win->ctrl;
        int pageNo = win->currPageNo;
        bool isBookmarked = IsPageInFavorites(ctrl->GetFilePath(), pageNo, ctrl);

        TempStr addText;
        TempStr delText;
        if (ShowChapterUi(ctrl)) {
            Location loc = ctrl->LocationFromPageNo(pageNo);
            addText = fmt(Tr("Add Chapter %d Page %d to Favorites...").s, loc.chapter, loc.page);
            delText = fmt(Tr("Remove Chapter %d Page %d from Favorites").s, loc.chapter, loc.page);
        } else {
            TempStr label = ctrl->GetPageLabelTemp(pageNo);
            addText = fmt(Tr("Add Page %s to Favorites...").s, label);
            delText = fmt(Tr("Remove Page %s from Favorites").s, label);
        }

        if (isBookmarked) {
            // Floating positions can coincide. Allow adding another mark here.
            FileState* fs = GetFavByFilePath(ctrl->GetFilePath());
            Location loc = ctrl->HasChapters() ? ctrl->LocationFromPageNo(pageNo) : kInvalidLocation;
            bool canAdd = !FindByPage(fs, StoredPagePosForPageTemp(ctrl, pageNo), loc);
            MenuSetEnabled(menu, CmdFavoriteAdd, canAdd);
            MenuSetText(menu, CmdFavoriteDel, delText);
        } else {
            MenuSetEnabled(menu, CmdFavoriteDel, false);
            MenuSetText(menu, CmdFavoriteAdd, FavAddMenuTextTemp(addText));
        }
        AppendFavMenus(menu, ctrl->GetFilePath());
    }
    MenuSetEnabled(menu, CmdFavoriteToggle, HasFavorites());
    MenuSetEnabled(menu, CmdEditFavorites, HasFavorites());
}
