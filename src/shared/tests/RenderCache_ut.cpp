/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/GuessFileType.h"
#include "base/Pixmap.h"

#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "CachedObjects.h"

struct RequestLockProbe {
    RecursiveMutex* mutex = nullptr;
    bool available = false;
};

static void ProbeRequestLock(RequestLockProbe* probe) {
    probe->available = probe->mutex->TryLock();
    if (probe->available) {
        probe->mutex->Unlock();
    }
}

class LockProbeAbortCookie : public AbortCookie {
  public:
    RecursiveMutex* mutex = nullptr;
    bool* available = nullptr;

    LockProbeAbortCookie(RecursiveMutex* mutex, bool* available) : mutex(mutex), available(available) {}
    ~LockProbeAbortCookie() override {
        RequestLockProbe probe{mutex};
        ThreadHandle thread = StartThread(MkFunc0(ProbeRequestLock, &probe), StrL("request-lock-probe"));
        if (!thread) {
            return;
        }
        JoinThread(&thread, -1);
        *available = probe.available;
    }

    void Abort() override {}
    void* GetData() override { return nullptr; }
};

bool RenderCache_UnitTestCookieUnlocked() {
    RenderCache cache;
    PageRenderRequest req;
    bool available = false;
    req.abortCookie = new LockProbeAbortCookie(&cache.requestAccess, &available);
    cache.curReqs[0] = &req;

    cache.ClearCurrentRequest(0);
    return available;
}

namespace {

struct NoopDocCb : DocControllerCallback {
    void PageNoChanged(DocController*, int) override {}
    void ZoomChanged(DocController*, float) override {}
    void GotoLink(IPageDestination*) override {}
    void Repaint() override {}
    void UpdateScrollbars(DisplayModel*, Size) override {}
    void RequestRendering(DisplayModel*, int) override {}
    void RequestPredictiveRendering(DisplayModel*, int, const int*, int) override {}
    void CleanUp(DisplayModel*) override {}
    void FocusFrame(bool) override {}
    void SaveDownload(Str, Str) override {}
    void FindResultReceived(int, int, int) override {}
    void FindAllResultReceived(Str) override {}
    void TocChanged(DocController*) override {}
    void PagesRenumbered(DisplayModel*) override {}
};

struct RowTestEngine : EngineBase {
    RowTestEngine() {
        pageCount = 24;
        fileDPI = 96;
    }
    EngineBase* Clone() override { return nullptr; }
    RectF PageMediabox(int p) override {
        float width = p <= 2 ? 400.f : (p == 3 || p >= 8 ? 800.f : 200.f);
        return RectF(0, 0, width, 600);
    }
    Pixmap* RenderPage(RenderPageArgs&) override { return nullptr; }
    Str GetFileData() override { return {}; }
    bool SaveFileAs(Str) override { return false; }
    TempStr GetPropertyTemp(DocProp) override { return {}; }
    Vec<IPageElement*> GetElements(int) override { return Vec<IPageElement*>(); }
    IPageElement* GetElementAtPos(int, PointF) override { return nullptr; }
};

struct PredictionProbe : NoopDocCb {
    int origin = 0;
    Vec<int> pages;
    void RequestPredictiveRendering(DisplayModel*, int anchor, const int* predicted, int count) override {
        origin = anchor;
        for (int i = 0; i < count; i++) {
            VecAppend(pages, predicted[i]);
        }
    }

    bool Check(DisplayModel* dm, int first, int last, std::initializer_list<int> expected) {
        VecReset(pages);
        origin = 0;
        for (int p = 1; p <= dm->PageCount(); p++) {
            PageInfo* info = dm->GetPageInfo(p);
            info->isShown = first <= p && p <= last;
            info->visibleRatio = info->isShown ? 1.f : 0.f;
        }
        dm->RenderVisibleParts();
        if (origin != last || len(pages) != (int)expected.size()) {
            return false;
        }
        int i = 0;
        for (int p : expected) {
            if (pages[i++] != p || !dm->PageVisibleNearby(p)) {
                return false;
            }
        }
        return true;
    }
};

// mupdf repairs the missing xref
const char* kOnePagePdf =
    "%PDF-1.4\n"
    "1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj\n"
    "2 0 obj <</Type/Pages/Kids[3 0 R]/Count 1>> endobj\n"
    "3 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 600 600]>> endobj\n"
    "trailer <</Root 1 0 R>>\n"
    "%%EOF\n";

int TileDistance(TilePosition a, TilePosition b) {
    int dr = abs((int)a.row - (int)b.row);
    int dc = abs((int)a.col - (int)b.col);
    return std::max(dr, dc);
}

} // namespace

bool RenderCache_UnitTestPredictiveRows() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    PredictionProbe cb;
    auto* dm = DisplayModel::Create(new RowTestEngine(), &cb);
    dm->SetInitialViewSettings(DisplayMode::ContinuousFacing, 1, {950, 800}, 96);
    dm->pageColumns = 8;
    bool ok = cb.Check(dm, 9, 16, {17, 18, 19, 20, 21, 22, 23, 24, 8, 7, 6, 5, 4, 3, 2, 1});
    dm->pageColumns = 3;
    dm->displayMode = DisplayMode::ContinuousBookView;
    ok &= cb.Check(dm, 1, 1, {2, 3, 4});
    ok &= cb.Check(dm, 3, 6, {8, 9, 10, 1});
    ok &= cb.Check(dm, 23, 24, {22, 21, 20});
    dm->displayMode = DisplayMode::Facing;
    dm->facingStepOne = true;
    dm->startPage = 5;
    ok &= cb.Check(dm, 5, 7, {8, 4});
    dm->displayMode = DisplayMode::BookView;
    dm->startPage = 1;
    ok &= cb.Check(dm, 1, 1, {2, 3, 4});

    // At 100% the first three automatic rows contain 2, 1 and 4 pages.
    dm->displayMode = DisplayMode::ContinuousFacing;
    dm->facingStepOne = false;
    dm->automaticColumns = true;
    dm->Relayout(100, 0);
    ok &= cb.Check(dm, 3, 3, {4, 5, 6, 7, 2, 1});
    delete dm;
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
    return ok;
}

bool RenderCache_UnitTestBitmapBudget() {
    constexpr u64 mib = 1024 * 1024;
    static_assert(RenderCacheBudget(0, 0) == 256 * mib);
    static_assert(RenderCacheBudget(128 * mib, 512 * mib) == 256 * mib);
    static_assert(RenderCacheBudget(2048 * mib, 0) == 1024 * mib);
    static_assert(RenderCacheBudget(2560 * mib, 512 * mib) == 1024 * mib);
    static_assert(RenderCacheBudget(16384 * mib, 4096 * mib) == 6144 * mib);

    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    NoopDocCb cb;
    auto* dm = DisplayModel::Create(new RowTestEngine(), &cb);
    dm->SetInitialViewSettings(DisplayMode::SinglePage, 1, {400, 300}, 96);
    dm->Relayout(25, 0);
    dm->GetPageInfo(1)->visibleRatio = 1.f;
    RenderCache cache;
    cache.maxRenderThreads = 0;
    cache.cacheBudgetOverride = 256;
    PageRenderRequest req;
    req.dm = dm;
    req.tile = TilePosition(0, 0, 0);
    req.darkModeEpoch = cache.darkModeEpoch;
    auto add = [&](int pageNo, Pixmap* bmp) {
        req.pageNo = pageNo;
        req.zoom = req.dm->GetRenderZoom(pageNo);
        cache.Add(req, bmp);
    };
    int count = 0;
    for (int p = 3; p <= 6; p++) {
        add(p, AllocPixmap(4, 4));
    }
    bool ok = cache.CacheBytes(count) == 256 && count == 4;
    // One visible bitmap displaces the three oldest small ones (FIFO).
    add(1, AllocPixmap(8, 6));
    ok &= cache.CacheBytes(count) == 256 && count == 2;
    ok &= !cache.Exists(dm, 3, 0, dm->GetRenderZoom(3), &req.tile) &&
          cache.Exists(dm, 6, 0, dm->GetRenderZoom(6), &req.tile);
    // Replace the same tile with a padded 24 bpp bitmap (16 bytes per row).
    add(1, AllocPixmap(5, 3, PixmapFormat::BGR8));
    ok &= cache.CacheBytes(count) == 112 && count == 2;
    // An oversized prediction must not evict anything. A visible page must
    // still render even when it alone exceeds the budget.
    add(2, AllocPixmap(10, 10));
    ok &= cache.CacheBytes(count) == 112 && count == 2;
    add(1, AllocPixmap(10, 10));
    ok &= cache.CacheBytes(count) == 400 && count == 1;
    add(2, AllocPixmap(4, 4));
    ok &= cache.CacheBytes(count) == 400 && count == 1;
    cache.FreeForDisplayModel(dm);

    // Preloading for this document must not displace another window's
    // displayed page. Once off screen, that page is a candidate again.
    auto* other = DisplayModel::Create(new RowTestEngine(), &cb);
    other->SetInitialViewSettings(DisplayMode::SinglePage, 1, {400, 300}, 96);
    other->Relayout(25, 0);
    other->GetPageInfo(1)->visibleRatio = 1.f;
    req.dm = other;
    add(1, AllocPixmap(8, 8));
    req.dm = dm;
    add(2, AllocPixmap(4, 4));
    ok &= cache.CacheBytes(count) == 256 && count == 1 && cache.cache[0]->dm == other;
    AtomicBoolSet(&other->backgroundTab, true);
    add(2, AllocPixmap(4, 4));
    ok &= cache.CacheBytes(count) == 64 && count == 1 && cache.cache[0]->dm == dm;
    cache.FreeForDisplayModel(other);
    delete other;
    cache.FreeForDisplayModel(dm);
    ok &= cache.CacheBytes(count) == 0 && count == 0;
    delete dm;
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
    return ok;
}

// A deeply zoomed single page fills the cache with its own tiles. Off-screen
// tiles of that visible page must be evicted to make room for visible ones.
bool RenderCache_UnitTestFullOfOneVisiblePage() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    EngineBase* engine = CreateEngineMupdfFromData(Str(kOnePagePdf), StrL("one-page.pdf"), nullptr);
    if (!engine) {
        return false;
    }

    NoopDocCb cb;
    auto* dm = DisplayModel::Create(engine, &cb);
    dm->SetInitialViewSettings(DisplayMode::Continuous, 1, {400, 300}, 96);
    dm->Relayout(1600, 0);

    bool ok = false;
    {
        RenderCache cache;
        cache.maxRenderThreads = 0;
        cache.cacheBudgetOverride = 320 * 4 * 4 * 4;
        cache.maxTileSize = {200, 200};
        PageRenderRequest visible;
        visible.dm = dm;
        visible.pageNo = 1;
        visible.zoom = dm->GetRenderZoom(1);
        visible.darkModeEpoch = cache.darkModeEpoch;

        // the tile under the viewport's top-left corner; rows count from the page bottom
        u16 res = cache.GetTileRes(dm, 1);
        Rect page = dm->GetPageInfo(1)->pageOnScreen;
        int nTiles = 1 << res;
        int col = std::max(0, -page.x) * nTiles / page.dx;
        int rowFromTop = std::max(0, -page.y) * nTiles / page.dy;
        visible.tile = TilePosition(res, (u16)(nTiles - 1 - rowFromTop), (u16)col);

        if (res >= 5) {
            for (int r = 0; r < nTiles && cache.cacheBytes < cache.cacheBudgetOverride; r++) {
                for (int c = 0; c < nTiles && cache.cacheBytes < cache.cacheBudgetOverride; c++) {
                    PageRenderRequest req = visible;
                    req.tile = TilePosition(res, (u16)r, (u16)c);
                    if (TileDistance(req.tile, visible.tile) < 4) {
                        continue;
                    }
                    cache.Add(req, AllocPixmap(4, 4));
                }
            }
            bool full = cache.cacheBytes == cache.cacheBudgetOverride && len(cache.cache) == 320;
            cache.Add(visible, AllocPixmap(4, 4));
            ok = full && cache.cacheBytes == cache.cacheBudgetOverride &&
                 cache.Exists(dm, 1, visible.rotation, visible.zoom, &visible.tile);
        }
        cache.AbortRendering(dm);
        cache.FreeForDisplayModel(dm);
    }

    delete dm;
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
    return ok;
}

// Tiles left from an earlier zoom must not crowd out tiles for the current
// zoom. Otherwise every finished render is dropped, the repaint re-requests it
// and rendering never stops (#6366).
bool RenderCache_UnitTestFullOfOldZoom() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    EngineBase* engine = CreateEngineMupdfFromData(Str(kOnePagePdf), StrL("one-page.pdf"), nullptr);
    if (!engine) {
        return false;
    }

    NoopDocCb cb;
    auto* dm = DisplayModel::Create(engine, &cb);
    dm->SetInitialViewSettings(DisplayMode::Continuous, 1, {400, 300}, 96);
    // the whole page is visible, so every tile of the old zoom is on screen
    dm->Relayout(25, 0);

    bool ok = false;
    {
        RenderCache cache;
        cache.maxRenderThreads = 0;
        cache.cacheBudgetOverride = 320 * 4 * 4 * 4;
        PageRenderRequest visible;
        visible.dm = dm;
        visible.pageNo = 1;
        visible.zoom = dm->GetRenderZoom(1);
        visible.darkModeEpoch = cache.darkModeEpoch;
        visible.tile = TilePosition(cache.GetTileRes(dm, 1), 0, 0);

        constexpr u16 kOldRes = 5;
        int nTiles = 1 << kOldRes;
        for (int r = 0; r < nTiles && cache.cacheBytes < cache.cacheBudgetOverride; r++) {
            for (int c = 0; c < nTiles && cache.cacheBytes < cache.cacheBudgetOverride; c++) {
                PageRenderRequest req = visible;
                req.zoom = visible.zoom * 8;
                req.tile = TilePosition(kOldRes, (u16)r, (u16)c);
                cache.Add(req, AllocPixmap(4, 4));
            }
        }
        bool full = cache.cacheBytes == cache.cacheBudgetOverride && len(cache.cache) == 320;
        cache.Add(visible, AllocPixmap(4, 4));
        ok = full && cache.cacheBytes == cache.cacheBudgetOverride &&
             cache.Exists(dm, 1, visible.rotation, visible.zoom, &visible.tile);
        cache.AbortRendering(dm);
        cache.FreeForDisplayModel(dm);
    }

    delete dm;
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
    return ok;
}

static int gAbortedRenders = 0;

static void CountAbortedRender(PageRenderRequest* req) {
    if (req->abort) {
        gAbortedRenders++;
    }
}

static bool IsCachedObjectRegistered(uintptr_t id) {
    for (auto& o : gCachedObjects) {
        if (o.id == id) {
            return true;
        }
    }
    return false;
}

// dropping every tile must unregister them (else the cache total stays
// inflated) and abort queued requests through their callback
bool RenderCache_UnitTestReduceTileSize() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    EngineBase* engine = CreateEngineMupdfFromData(Str(kOnePagePdf), StrL("one-page.pdf"), nullptr);
    if (!engine) {
        return false;
    }

    NoopDocCb cb;
    auto* dm = DisplayModel::Create(engine, &cb);
    dm->SetInitialViewSettings(DisplayMode::Continuous, 1, {400, 300}, 96);
    dm->Relayout(25, 0);

    bool ok = false;
    {
        RenderCache cache;
        cache.maxRenderThreads = 0;
        cache.maxTileSize = {400, 400};
        PageRenderRequest req;
        req.dm = dm;
        req.pageNo = 1;
        req.zoom = dm->GetRenderZoom(1);
        req.darkModeEpoch = cache.darkModeEpoch;
        req.tile = TilePosition(0, 0, 0);
        cache.Add(req, AllocPixmap(4, 4));
        uintptr_t id = (uintptr_t)cache.cache[0];

        cache.requests[0] = req;
        cache.requests[0].renderFinishedCb = MkFunc1Void(CountAbortedRender);
        cache.requestCount = 1;
        gAbortedRenders = 0;

        bool reduced = cache.ReduceTileSize();
        ok = reduced && len(cache.cache) == 0 && cache.cacheBytes == 0 && !IsCachedObjectRegistered(id) &&
             gAbortedRenders == 1;
        cache.AbortRendering(dm);
        cache.FreeForDisplayModel(dm);
    }

    delete dm;
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
    return ok;
}

static DocController* gDestroyedCtrl = nullptr;

static void NoteCtrlDestroyed(DocController* ctrl) {
    gDestroyedCtrl = ctrl;
}

// deleting a controller on any path tells the app, so it can drop raw
// pointers to it (orig's gMostRecentlyOpenedDoc for DDE)
bool DocController_UnitTestDestroyHook() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    EngineBase* engine = CreateEngineMupdfFromData(Str(kOnePagePdf), StrL("one-page.pdf"), nullptr);
    if (!engine) {
        return false;
    }
    NoopDocCb cb;
    DocController* ctrl = DisplayModel::Create(engine, &cb);
    Func1<DocController*> prev = gOnDocControllerDestroyed;
    gOnDocControllerDestroyed = MkFunc1Void(NoteCtrlDestroyed);
    gDestroyedCtrl = nullptr;
    delete ctrl;
    bool ok = gDestroyedCtrl == ctrl;
    gOnDocControllerDestroyed = prev;
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
    return ok;
}

// before the first layout, screen coordinates fall back to zoomVirtual: a
// percent, so 100% must map one page unit to one pixel, not 100
bool DisplayModel_UnitTestZoomFallback() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    EngineBase* engine = CreateEngineMupdfFromData(Str(kOnePagePdf), StrL("one-page.pdf"), nullptr);
    if (!engine) {
        return false;
    }
    NoopDocCb cb;
    auto* dm = DisplayModel::Create(engine, &cb);
    dm->SetInitialViewSettings(DisplayMode::Continuous, 1, {400, 300}, 96);
    dm->zoomVirtual = 100;
    dm->zoomReal = 0;
    dm->GetPageInfo(1)->zoomReal = 0;

    Point p0 = dm->CvtToScreen(1, PointF(0, 0));
    Point p1 = dm->CvtToScreen(1, PointF(100, 0));
    int expected = (int)(100 * dm->dpiFactor + 0.5f);
    bool ok = abs(p1.x - p0.x - expected) <= 1;
    delete dm;
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
    return ok;
}

// with free pan, the first page lands below the slack; already there, First
// Page has nothing to do
bool DisplayModel_UnitTestFreePanFirstPage() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    EngineBase* engine = CreateEngineMupdfFromData(Str(kOnePagePdf), StrL("one-page.pdf"), nullptr);
    if (!engine) {
        return false;
    }
    NoopDocCb cb;
    auto* dm = DisplayModel::Create(engine, &cb);
    dm->SetInitialViewSettings(DisplayMode::Continuous, 1, {400, 300}, 96);
    dm->Relayout(200, 0);
    dm->SetFreePan(true);
    dm->GoToPage(1, 0, false);
    bool ok = !dm->GoToFirstPage();

    delete dm;
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
    return ok;
}
