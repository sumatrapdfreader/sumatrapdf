/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "gui/UIModels.h"
#include "gui/BrowserView.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "EngineBase.h"
#include "AppSettings.h"
#include "PagePosition.h"
#include "DocController.h"

// lets the app drop raw pointers it keeps to a controller (e.g. for DDE)
Func1<DocController*> gOnDocControllerDestroyed;

static AtomicInt gNextDocControllerLifetimeId = 0;

DocController::DocController(DocControllerCallback* cb) : cb(cb) {
    ReportIf(!cb);
    lifetimeId = AtomicIntInc(&gNextDocControllerLifetimeId);
}

DocController::~DocController() {
    gOnDocControllerDestroyed.Call(this);
}

Location DocController::CurrentLocation() {
    return LocFromPageNo(CurrentPageNo());
}

IPageDestination* NewBrowserDestination(Arena* arena, Str url, int pageNo, BrowserUrlType type) {
    if (len(url) == 0) {
        return nullptr;
    }

    IPageDestination* dest = nullptr;
    if (type == BrowserUrlType::External) {
        dest = arena ? New<PageDestinationURL>(arena, url) : new PageDestinationURL(url);
    } else {
        auto* scrollDest = arena ? New<PageDestination>(arena) : new PageDestination();
        scrollDest->kind = kindDestinationScrollTo;
        scrollDest->name = str::Dup(url);
        dest = scrollDest;
    }
    dest->pageNo = pageNo;
    dest->rect = RectF(kDestUseDefault, kDestUseDefault, kDestUseDefault, kDestUseDefault);
    return dest;
}

TocItem* NewBrowserTocItem(Arena* arena, Str title, int pageNo, Str url, BrowserUrlType type) {
    TocItem* item = AllocTocItem(arena, title, pageNo);
    item->dest = NewBrowserDestination(arena, url, pageNo, type);
    return item;
}

TocTree* BuildBrowserTocTree(Arena* arena, Vec<BrowserTocTraceItem>& trace) {
    if (len(trace) == 0) {
        return nullptr;
    }

    TocItem* root = nullptr;
    TocItem** nextChild = &root;
    Vec<TocItem*> levels;
    int idCounter = 0;
    for (BrowserTocTraceItem& ti : trace) {
        ReportIf(ti.level < 1);
        TocItem* item = NewBrowserTocItem(arena, ti.title, ti.pageNo, ti.url, ti.urlType);
        item->id = ++idCounter;
        if (ti.level <= len(levels)) {
            VecRemoveAtN(levels, ti.level, len(levels) - ti.level);
            VecLast(levels)->next = item;
            VecLast(levels) = item;
        } else {
            *nextChild = item;
            VecAppend(levels, item);
        }
        nextChild = &item->child;
    }

    TocItem* realRoot = AllocTocItem(arena, {}, 0);
    realRoot->child = root;
    return AllocTocTree(arena, realRoot);
}

void DocController::GoToLocation(Location loc, bool addNavPoint) {
    GoToPage(loc.page, addNavPoint);
}

Location DocController::LocationFromPageNo(int pageNo) {
    return LocFromPageNo(pageNo);
}

int DocController::PageNoFromLocation(Location loc) {
    return loc.page;
}

// default: dest->loc if valid else LocFromPageNo(dest->pageNo)
Location DocController::ResolveDest(IPageDestination* dest) {
    if (!dest) {
        return kInvalidLocation;
    }
    return dest->loc.IsValid() ? dest->loc : LocFromPageNo(dest->pageNo);
}

// default: no chapters, no engine bookmark
TempStr DocController::MakeBookmarkTemp(__unused Location loc) {
    return {};
}

Location DocController::LookupBookmark(__unused Str s) {
    return kInvalidLocation;
}

// default: single-chapter, clamp page into [1, PageCount()]
Location DocController::ClampLocation(Location loc) {
    return {1, limitValue(loc.page, 1, PageCount())};
}

BrowserDocController::BrowserDocController(DocControllerCallback* cb) : DocController(cb), initZoom(kInvalidZoom) {}

struct BrowserDocController::CacheEntry {
    Str url;
    Str data;

    ~CacheEntry() {
        str::Free(url);
        str::Free(data);
    }
};

BrowserDocController::~BrowserDocController() {
    ClearDataCache();
    str::Free(currentPageUrl);
    str::Free(pendingFindTerm);
}

int BrowserDocController::PageCount() const {
    return len(pages);
}

int BrowserDocController::CurrentPageNo() const {
    return currentPageNo;
}

bool BrowserDocController::CanNavigate(int dir) const {
    return dir < 0 ? BrowserViewCanGoBack(docView) : BrowserViewCanGoForward(docView);
}

void BrowserDocController::Navigate(int dir) {
    if (!docView) {
        return;
    }

    while (dir < 0 && CanNavigate(dir)) {
        BrowserViewGoBack(docView);
        dir++;
    }
    while (dir > 0 && CanNavigate(dir)) {
        BrowserViewGoForward(docView);
        dir--;
    }
}

void BrowserDocController::SetDisplayMode(DisplayMode, bool) {}

DisplayMode BrowserDocController::GetDisplayMode() const {
    return DisplayMode::SinglePage;
}

void BrowserDocController::SetInPresentation(bool) {}

void BrowserDocController::SetViewPortSize(Size) {}

void BrowserDocController::ScrollTo(int pageNo, RectF rect, float zoom) {
    if (IsValidZoom(zoom)) {
        SetZoomVirtual(zoom, nullptr);
    }
    if (rect.x >= 0 || rect.y >= 0) {
        htmlScrollPos = PointF(rect.x, rect.y);
        restoreHtmlScrollPos = true;
        SaveHtmlScrollPosForPage(pageNo);
    }
    GoToPage(pageNo, false);
}

bool BrowserDocController::HandleLink(IPageDestination* link, ILinkHandler* linkHandler) {
    Kind kind = link->GetKind();
    // a ToC entry for an external url (NewBrowserDestination) opens in the browser
    if (kind == kindDestinationLaunchURL && linkHandler) {
        linkHandler->GotoLink(link);
        return true;
    }
    if (kind != kindDestinationScrollTo) {
        logf("BrowserDocController::HandleLink: unsupported kind '%s'\n", Str(kind));
        ReportIf(kind != kindDestinationScrollTo);
    }

    Str url = link->GetName();
    if (OpenLinkedDocument(url) || DisplayPage(url)) {
        return true;
    }
    GoToPage(PageDestGetPageNo(link), false);
    return true;
}

void BrowserDocController::SetZoomVirtual(float zoom, Point*) {
    if (zoom > 0) {
        zoom = limitValue(zoom, kZoomMin, kZoomMax);
    }
    // fit modes (kZoomFitPage etc.) are negative and mean nothing to a browser
    if (zoom <= 0 || !IsValidZoom(zoom)) {
        zoom = 100.0f;
    }
    BrowserViewSetZoomPercent(docView, (int)zoom);
    zoomVirtual = zoom;
    initZoom = zoom;
}

float BrowserDocController::GetZoomVirtual(bool) const {
    return docView ? (float)BrowserViewGetZoomPercent(docView) : zoomVirtual;
}

float BrowserDocController::GetNextZoomStep(float towardsLevel) const {
    float currZoom = GetZoomVirtual(true);
    if (MaybeGetNextZoomByIncrement(&currZoom, towardsLevel)) {
        if ((int)currZoom == (int)GetZoomVirtual(true)) {
            currZoom += 1.f;
        }
        return currZoom;
    }

    int nZoomLevels;
    float* zoomLevels = GetDefaultZoomLevels(&nZoomLevels);
    int curr = (int)currZoom;
    int next = (int)towardsLevel;
    if (currZoom < towardsLevel) {
        for (int i = 0; i < nZoomLevels; i++) {
            if ((int)zoomLevels[i] > curr) {
                next = (int)zoomLevels[i];
                break;
            }
        }
    } else if (currZoom > towardsLevel) {
        for (int i = nZoomLevels - 1; i >= 0; i--) {
            if ((int)zoomLevels[i] < curr) {
                next = (int)zoomLevels[i];
                break;
            }
        }
    }
    return (float)next;
}

void BrowserDocController::PrintCurrentPage(bool showUI) const {
    if (allowsPrinting) {
        BrowserViewPrint(docView, showUI);
    }
}

void BrowserDocController::FindInCurrentPage() const {
    BrowserViewFindInPageUI(docView);
}

bool BrowserDocController::CanFindInPage() const {
    return BrowserViewCanFindInPage(docView);
}

void BrowserDocController::FindStart(Str term, bool matchCase, bool wholeWord, int gen) {
    BrowserViewFindStart(docView, term, matchCase, wholeWord, gen, -1);
}

void BrowserDocController::FindGoto(int idx) {
    BrowserViewFindGoto(docView, idx);
}

void BrowserDocController::GoToPageWithFind(int pageNo, Str term, bool matchCase, bool wholeWord, int idx, int gen) {
    if (!ValidPageNo(pageNo)) {
        return;
    }
    str::ReplaceWithCopy(&pendingFindTerm, term);
    pendingFindMatchCase = matchCase;
    pendingFindWholeWord = wholeWord;
    pendingFindIdx = idx;
    pendingFindGen = gen;
    hasPendingFind = true;
    GoToPage(pageNo, false);
}

void BrowserDocController::FindClear() {
    BrowserViewFindClear(docView);
}

void BrowserDocController::SelectAll() const {
    BrowserViewSelectAll(docView);
}

void BrowserDocController::CopySelection() const {
    BrowserViewCopySelection(docView);
}

LRESULT BrowserDocController::PassUIMsg(UINT msg, WPARAM wp, LPARAM lp) const {
    if (!docView || sendingBrowserMsg) {
        return 0;
    }
    sendingBrowserMsg = true;
    LRESULT res = BrowserViewPassUIMsg(docView, msg, wp, lp);
    sendingBrowserMsg = false;
    return res;
}

void BrowserDocController::FinishPendingFind() {
    if (!hasPendingFind || !docView) {
        return;
    }
    BrowserViewFindStart(docView, pendingFindTerm, pendingFindMatchCase, pendingFindWholeWord, pendingFindGen,
                         pendingFindIdx);
    hasPendingFind = false;
    str::FreePtr(&pendingFindTerm);
}

void BrowserDocController::FinishDocumentLoad(int pageNo) {
    BrowserViewSetZoomPercent(docView, (int)zoomVirtual);
    RestoreHtmlScrollPos();
    if (cb && pageNo > 0) {
        cb->PageNoChanged(this, pageNo);
    }
    FinishPendingFind();
}

void BrowserDocController::OnFindResult(int gen, int current, int total) {
    cb->FindResultReceived(gen, current, total);
}

void BrowserDocController::OnFindAllResult(Str payload) {
    cb->FindAllResultReceived(payload);
}

void BrowserDocController::DownloadData(Str url, Str data) {
    if (cb) {
        cb->SaveDownload(url, data);
    }
}

void BrowserDocController::OnLButtonDown() {
    if (cb) {
        cb->FocusFrame(true);
    }
}

BrowserView* BrowserDocController::CreateView(MainWindow* win, HWND hwndParent) {
    return BrowserViewCreate(win, hwndParent, this, BrowserVirtualHost());
}

bool BrowserDocController::SetParentWindow(MainWindow* win, HWND hwndParent) {
    if (docView) {
        if (BrowserViewWindow(docView) == win) {
            BrowserViewSetVisible(docView, true);
            return true;
        }
        BrowserViewDelete(docView);
        docView = nullptr;
    }

    docView = CreateView(win, hwndParent);
    if (!docView) {
        return false;
    }
    BrowserViewSetVisible(docView, true);
    if (len(currentPageUrl) > 0) {
        DisplayPage(currentPageUrl);
    } else if (len(pages) > 0) {
        DisplayPage(ScrollUrlForPageTemp(currentPageNo));
    }
    return true;
}

void BrowserDocController::RemoveParentWindow() {
    if (!docView) {
        return;
    }
    SaveHtmlScrollPos();
    restoreHtmlScrollPos = true;
    BrowserViewSetVisible(docView, false);
}

void BrowserDocController::DestroyParentWindow() {
    if (!docView) {
        return;
    }
    SaveHtmlScrollPos();
    restoreHtmlScrollPos = true;
    BrowserViewDelete(docView);
    docView = nullptr;
}

// Called by the derived destructors while the browser can still use the model.
void BrowserDocController::CloseBrowser() {
    docAccess.Lock();
    BrowserViewDelete(docView);
    docView = nullptr;
    ClearDataCache();
    docAccess.Unlock();
}

Str BrowserDocController::GetCachedData(Str url) const {
    for (CacheEntry* entry : dataCache) {
        if (str::Eq(entry->url, url)) {
            return entry->data;
        }
    }
    return {};
}

Str BrowserDocController::CacheData(Str url, Str data) {
    CacheEntry* entry = new CacheEntry{str::Dup(url), data};
    VecAppend(dataCache, entry);
    return entry->data;
}

// urls the browser view was served, for tests
void BrowserDocController::GetCachedUrls(StrVec& urls) {
    ScopedMutex scope(&docAccess);
    for (CacheEntry* entry : dataCache) {
        urls.Append(entry->url);
    }
}

void BrowserDocController::ClearDataCache() {
    DeleteVecMembers(dataCache);
    VecReset(dataCache);
}

void BrowserDocController::UpdateTheme() {
    {
        ScopedMutex scope(&docAccess);
        ClearDataCache();
    }
    if (!docView || len(currentPageUrl) == 0) {
        return;
    }
    logf("BrowserDocController::UpdateTheme: reloading '%s'\n", currentPageUrl);
    SaveHtmlScrollPos();
    restoreHtmlScrollPos = true;
    DisplayPage(currentPageUrl);
}

void BrowserDocController::SaveHtmlScrollPos() {
    if (!docView) {
        return;
    }
    Point pos = BrowserViewGetScrollPos(docView);
    if (pos.x < 0 && pos.y < 0) {
        return;
    }
    htmlScrollPos = PointF((float)pos.x, (float)pos.y);
    if (len(currentPageUrl) > 0) {
        SaveHtmlScrollPosForUrl(currentPageUrl, htmlScrollPos);
        return;
    }
    SaveHtmlScrollPosForPage(currentPageNo);
}

void BrowserDocController::SaveHtmlScrollPosForPage(int pageNo) {
    if (ValidPageNo(pageNo)) {
        SaveHtmlScrollPosForUrl(ScrollUrlForPageTemp(pageNo), htmlScrollPos);
    }
}

void BrowserDocController::SaveHtmlScrollPosForUrl(Str url, PointF pos) {
    if (len(url) == 0 || pos.x < 0 || pos.y < 0) {
        return;
    }

    TempStr plainUrl = NormalizeScrollUrlTemp(url);
    int idx = htmlScrollUrls.Find(plainUrl);
    if (idx >= 0) {
        htmlScrollPositions[idx] = pos;
        return;
    }
    htmlScrollUrls.Append(plainUrl);
    VecAppend(htmlScrollPositions, pos);
}

bool BrowserDocController::GetSavedHtmlScrollPosForUrl(Str url, PointF* pos) const {
    if (len(url) == 0 || !pos) {
        return false;
    }

    int idx = htmlScrollUrls.Find(NormalizeScrollUrlTemp(url));
    if (idx < 0) {
        return false;
    }
    *pos = htmlScrollPositions[idx];
    return pos->x >= 0 || pos->y >= 0;
}

void BrowserDocController::RestoreHtmlScrollPos() {
    if (!docView || !restoreHtmlScrollPos) {
        return;
    }
    restoreHtmlScrollPos = false;
    if (htmlScrollPos.x < 0 && htmlScrollPos.y < 0) {
        return;
    }
    BrowserViewSetScrollPos(docView, Point(std::max((int)htmlScrollPos.x, 0), std::max((int)htmlScrollPos.y, 0)));
}

void BrowserDocController::GetDisplayState(FileState* fs) {
    Str filePath = GetFilePath();
    if (len(fs->filePath) == 0 || !str::EqI(fs->filePath, filePath)) {
        SetFileStatePath(fs, filePath);
    }
    fs->useDefaultState = !gSettings->rememberStatePerDocument;
    str::ReplaceWithCopy(&fs->displayMode, DisplayModeToString(GetDisplayMode()));
    ZoomToString(&fs->zoom, GetZoomVirtual(), fs);
    str::ReplaceWithCopy(&fs->pageNo, StoredPagePosFromCtrlTemp(this));
    fs->pageCount = PageCount();
    fs->flatPageNo = 0;
    SaveHtmlScrollPos();
    fs->scrollPos = htmlScrollPos;
}
