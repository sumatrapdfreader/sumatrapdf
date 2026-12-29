/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include <float.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#endif
#include "base/Pixmap.h"
#include "base/ScopedWin.h"
#include "gui/Dpi.h"
#include "base/Win.h"
#include "base/File.h"
#include "base/UITask.h"
#include "base/Timer.h"

#include "gui/UIModels.h"
#if !defined(SUMATRA_NG)
#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/win/WinGui.h"
#endif

#include "Settings.h"
#include "AppSettings.h"
#include "Translations.h"
#include "Theme.h"
#if !defined(SUMATRA_NG)
#include "DarkMode.h"
#endif
#include "SumatraConfig.h"
#include "DocController.h"
#include "EngineBase.h"
#include "PdfDarkMode.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "CachedObjects.h"
#if defined(SUMATRA_NG)
#include "gui/DocCanvas.h"
#include "TextViewWnd.h"
#else
#include "Canvas.h"
#endif

#if defined(SUMATRA_NG)
bool ShowTransparencyGrid();
#endif

struct RenderThreadData;
static void RenderCacheThread(RenderThreadData* data);
static bool IsTileVisible(DisplayModel* dm, int pageNo, TilePosition tile, float fuzz);

static bool gShowTileLayout = false;
int gMaxRenderThreads = 8;

// Whether to run the bitmap recolor pass when no dark profile applies.
// MuPDF, DjVu, and native HTML-layout ebook engines (CHM, EPUB, MOBI, …)
// are recolored; image/comic collections keep original pixels.
static bool ShouldUpdateBitmapColorsLegacy(EngineBase* engine, RenderCache* cache) {
    (void)cache;
    if (EngineUsesReflowThemeCss(engine)) {
        return false;
    }
    return EngineUsesDocumentColorsFollowTheme(engine);
}

// A 32bpp copy of a Native (palette DIB) page bitmap, which only GDI can read.
// bmp itself when it is readable or can't be copied.
static Pixmap* ReadablePagePixmap(Pixmap* bmp) {
    if (bmp->format != PixmapFormat::Native) {
        return bmp;
    }
#if OS_WIN
    Pixmap* converted = PixmapCopyAs32bppDIB(bmp);
    if (!converted) {
        return bmp;
    }
    FreePixmap(bmp);
    return converted;
#else
    return bmp;
#endif
}

// Grayscale only the page bitmap; overlays are painted later.
static Pixmap* GrayscalePagePixmap(Pixmap* bmp) {
    if (!bmp) {
        return nullptr;
    }
    bmp = ReadablePagePixmap(bmp);
    if (!bmp->data) {
        return bmp;
    }
    if (bmp->format != PixmapFormat::BGRA8 && bmp->format != PixmapFormat::BGR8 && bmp->format != PixmapFormat::RGBA8) {
        return bmp;
    }

    int bpp = PixmapBytesPerPixel(bmp->format);
    bool rgba = bmp->format == PixmapFormat::RGBA8;
    for (int y = 0; y < bmp->height; y++) {
        u8* p = bmp->data + ((size_t)y * bmp->stride);
        for (int x = 0; x < bmp->width; x++, p += bpp) {
            u32 r = rgba ? p[0] : p[2];
            u32 g = p[1];
            u32 b = rgba ? p[2] : p[0];
            u8 gray = (u8)((54 * r + 183 * g + 19 * b + 128) >> 8);
            p[0] = gray;
            p[1] = gray;
            p[2] = gray;
        }
    }
    return bmp;
}

// Brightness and contrast, -100..100 each, of the page bitmap (#4788).
// Contrast scales around mid gray (up to 4x, down to flat gray), then
// brightness shifts by up to half the range.
static Pixmap* AdjustPagePixmap(Pixmap* bmp, int brightness, int contrast) {
    if (!bmp || (brightness == 0 && contrast == 0)) {
        return bmp;
    }
    bmp = ReadablePagePixmap(bmp);
    if (!bmp->data) {
        return bmp;
    }
    if (bmp->format != PixmapFormat::BGRA8 && bmp->format != PixmapFormat::BGR8 && bmp->format != PixmapFormat::RGBA8) {
        return bmp;
    }

    float c = (float)contrast / 100.f;
    float factor = c >= 0 ? 1.f + 3.f * c : 1.f + c;
    float offset = (float)brightness * 127.5f / 100.f;
    u8 lut[256];
    for (int v = 0; v < 256; v++) {
        float r = ((float)v - 127.5f) * factor + 127.5f + offset;
        lut[v] = (u8)limitValue((int)(r + 0.5f), 0, 255);
    }

    // premultiplied pixels with partial alpha are adjusted unpremultiplied
    int bpp = PixmapBytesPerPixel(bmp->format);
    bool premul = bmp->premultiplied && bmp->hasAlpha && bpp == 4;
    for (int y = 0; y < bmp->height; y++) {
        u8* p = bmp->data + ((size_t)y * bmp->stride);
        for (int x = 0; x < bmp->width; x++, p += bpp) {
            u32 a = premul ? p[3] : 255;
            if (a == 255) {
                p[0] = lut[p[0]];
                p[1] = lut[p[1]];
                p[2] = lut[p[2]];
                continue;
            }
            if (a == 0) {
                continue;
            }
            for (int i = 0; i < 3; i++) {
                u32 v = std::min(255u, (p[i] * 255 + a / 2) / a);
                p[i] = (u8)((lut[v] * a + 127) / 255);
            }
        }
    }
    return bmp;
}

// The recolor pass for the page colors (theme / DocumentColorsFollowTheme,
// Invert Colors) over bmp, which engine rendered with args. Done in place
static void RecolorPagePixmap(RenderCache* cache, EngineBase* engine, const RenderPageArgs& args, Pixmap* bmp) {
    const DarkModeProfile* profile = args.darkProfile;
    bool recolor;
    if (profile) {
        // object-level smart dark renders themed output directly
        recolor = DarkModeProfileUsesLegacyPostProcess(profile);
    } else {
        recolor = ShouldUpdateBitmapColorsLegacy(engine, cache);
    }
    if (!recolor || bmp->hasAlpha) {
        return;
    }
    bool preserve = profile && profile->mode == PageColorMode::PreserveImages && profile->preservePdfImages;
    Vec<Rect> skipRects;
    Vec<Rect>* skipRectsPtr = nullptr;
    if (preserve && args.pageRect) {
        Size bmpSize(bmp->width, bmp->height);
        engine->GetBitmapRecolorSkipRects(args.pageNo, args.zoom, args.rotation, *args.pageRect, bmpSize, skipRects);
        PdfDarkModeKeepLargestRect(skipRects);
        if (len(skipRects) > 0) {
            skipRectsPtr = &skipRects;
        }
    }
    Color textCol = profile ? profile->foreground : cache->textColor;
    Color bgCol = profile ? profile->pageBackground : cache->backgroundColor;
    Color linkCol = profile ? profile->linkColor : cache->linkColor;
    RecolorPixmap(bmp, textCol, bgCol, linkCol, skipRectsPtr);
}

// Renders a page, uncached, in the colors the view shows it in: the page colors,
// Invert Colors and grayscale. Not brightness / contrast, which are a
// DisplayModel's. For thumbnails (#6681)
Pixmap* RenderCache::RenderInViewColors(EngineBase* engine, RenderPageArgs& args) {
    DarkModeProfile darkProfile;
    BuildViewDarkModeProfile(engine, &darkProfile);
    if (darkProfile.mode != PageColorMode::Normal) {
        args.darkProfile = &darkProfile;
    }
    Pixmap* bmp = engine->RenderPage(args);
    if (bmp) {
        if (AtomicBoolGet(&grayscalePageColors)) {
            bmp = GrayscalePagePixmap(bmp);
        }
        RecolorPagePixmap(this, engine, args, bmp);
        WarmPixmap(bmp, AtomicIntGet(&nightLight));
    }
    // only valid during this call
    args.darkProfile = nullptr;
    return bmp;
}

// RenderCache's verbose per-operation logging (FreePage / Paint / DropCacheEntry
// / ...) is noisy, so it's disabled by default. Set gLogRenderCache = true to
// re-enable it when debugging the cache.
static bool gLogRenderCache = false;
#define rcLogf(...)                \
    do {                           \
        if (gLogRenderCache) {     \
            log(fmt(__VA_ARGS__)); \
        }                          \
    } while (0)

struct RenderThreadData {
    RenderCache* cache;
    int threadIdx;
};

// ng: with no threads (wasm) there is no render thread, so the queue is
// drained on the main thread in slices: the pump renders until its budget is
// spent and reposts itself while requests remain, so the frame loop keeps
// running between pages. Slot 0 of curReqs is the pump's, as a thread's would
// be. `active` is cleared when the cache goes away, so a pump still in the
// queue finds nothing to touch.
constexpr int kPumpSliceMs = kUiSliceMs;

struct RenderCachePump {
    AtomicInt refs = 1;
    AtomicInt active = 1;
    RenderCache* cache = nullptr;
};

static void ReleasePump(RenderCachePump* pump) {
    if (AtomicIntDec(&pump->refs) == 0) {
        delete pump;
    }
}

// ng: orig sizes the tiles from the primary screen and asks win32 whether this
// is a remote session. gpui owns the display (step 7 passes the real size in)
static Size DefaultMaxTileSize() {
#if OS_WIN
    return {GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
#else
    return {1920, 1080};
#endif
}

static bool IsRemoteSession() {
#if OS_WIN
    return GetSystemMetrics(SM_REMOTESESSION) != 0;
#else
    return false;
#endif
}

RenderCache::RenderCache() : maxTileSize(DefaultMaxTileSize()) {
    // enable when debugging RenderCache logic
    // gEnableDbgLog = true;

    isRemoteSession = IsRemoteSession();
    textColor = kColBlack;
    backgroundColor = kColWhite;

    int numCores = CpuCoreCount();
    maxRenderThreads = std::max(gMaxRenderThreads, numCores);
    maxRenderThreads = std::min(maxRenderThreads, kMaxRenderThreads);

    // use a semaphore so each queued request wakes one thread.
    // threads themselves are spawned lazily in Render() when work appears
    // and no idle thread is available -- many sessions only ever need a
    // couple of render threads, so creating 8+ upfront is wasteful.
    if (!kHasThreads) {
        pump = new RenderCachePump();
        pump->cache = this;
        // slot 0 belongs to the pump, so everything that reports on a render
        // in progress sees it
        nRenderThreads = 1;
    }
}

RenderCache::~RenderCache() {
    // Signal threads to exit FIRST, then wait for them WITHOUT holding the
    // critical sections. Workers take requestAccess for their idle bookkeeping,
    // so holding it here would deadlock until the WaitForMultipleObjects
    // timeout fires -- after which destroying a still-in-use lock would
    // access-violate.
    AtomicBoolSet(&shouldExit, true);

    // no render thread ever ran; drop what the pump would have rendered
    if (pump) {
        AtomicIntSet(&pump->active, 0);
        ReleasePump(pump);
        pump = nullptr;
        ClearCurrentRequest(0);
        nRenderThreads = 0;
        ScopedRecursiveMutex scope(&requestAccess);
        requestCount = 0;
    }

    if (nRenderThreads > 0) {
        // wake all threads waiting on the semaphore
        startRendering.Signal(nRenderThreads);

        // wait for all threads to finish
        for (int i = 0; i < nRenderThreads; i++) {
            if (!JoinThread(&renderThreads[i], 5000)) {
                logf("RenderCache::~RenderCache: thread %d didn't exit in 5 seconds\n", i);
            }
        }
    }

    // Threads are gone; remaining state inspection is single-threaded.
    bool hasCurReq = false;
    for (int i = 0; i < nRenderThreads; i++) {
        if (curReqs[i]) {
            hasCurReq = true;
        }
    }
    if (hasCurReq || 0 != requestCount || len(cache) != 0) {
        rcLogf("RenderCache::~RenderCache: hasCurReq: %d, requestCount: %d, entries: %d\n", (int)hasCurReq,
               requestCount, len(cache));
        ReportIf(true);
    }
}

/* Find a bitmap for a page defined by <dm> and <pageNo> and optionally also
   <rotation> and <zoom> in the cache - call DropCacheEntry when you
   no longer need a found entry. */
// out-of-line so RenderCache.h needn't include Pixmap.h (only forward-declare it)
BitmapCacheEntry::~BitmapCacheEntry() {
#if defined(SUMATRA_NG)
    CanvasFreeTileImage(this);
#endif
    FreePixmap(bitmap);
}

// a stale entry keyed by the old pageNo must not match after a chapter
// shift; loc identifies the page across the shift, pageNo alone doesn't
static Location PageLocation(DisplayModel* dm, int pageNo) {
    PageInfo* pi = dm ? dm->GetPageInfo(pageNo) : nullptr;
    return pi ? pi->loc : kInvalidLocation;
}

static bool IsSamePageTile(BitmapCacheEntry* e, DisplayModel* dm, int pageNo, int rotation, Location loc,
                           TilePosition* tile, u32 darkModeEpoch) {
    bool locOk = !loc.IsValid() || !e->loc.IsValid() || loc == e->loc;
    return (dm == e->dm) && (pageNo == e->pageNo) && (rotation == e->rotation) && (!tile || e->tile == *tile) &&
           (e->darkModeEpoch == darkModeEpoch) && locOk;
}

BitmapCacheEntry* RenderCache::Find(DisplayModel* dm, int pageNo, int rotation, float zoom, TilePosition* tile) {
    ScopedRecursiveMutex scope(&cacheAccess);
    rotation = NormalizeRotation(rotation);
    Location loc = PageLocation(dm, pageNo);
    for (int i = 0; i < len(cache); i++) {
        BitmapCacheEntry* e = cache[i];
        if (IsSamePageTile(e, dm, pageNo, rotation, loc, tile, darkModeEpoch) &&
            (kInvalidZoom == zoom || zoom == e->zoom)) {
            e->refs++;
            ReportIf(i != e->cacheIdx);
            return e;
        }
    }
    return nullptr;
}

// How far a cached bitmap is from the size it's drawn at (log of the scale), as a
// stand-in while the tile renders at the current zoom. Stretching up blurs, so it
// costs double shrinking.
static float StandInCost(Size bmp, Size target) {
    if (bmp.IsEmpty() || target.IsEmpty()) {
        return FLT_MAX;
    }
    float scale = std::min((float)bmp.dx / (float)target.dx, (float)bmp.dy / (float)target.dy);
    float cost = logf(scale);
    return cost >= 0 ? cost : -2.0f * cost;
}

// The cached bitmap of the tile, at any zoom, that looks best drawn at <target>
// size. The cache's order is arbitrary, so the first match (what Find() returns)
// can be any earlier zoom, not the one just left.
BitmapCacheEntry* RenderCache::FindStandIn(DisplayModel* dm, int pageNo, int rotation, TilePosition* tile,
                                           Size target) {
    ScopedRecursiveMutex scope(&cacheAccess);
    rotation = NormalizeRotation(rotation);
    Location loc = PageLocation(dm, pageNo);
    BitmapCacheEntry* best = nullptr;
    float bestCost = FLT_MAX;
    for (int i = 0; i < len(cache); i++) {
        BitmapCacheEntry* e = cache[i];
        if (!IsSamePageTile(e, dm, pageNo, rotation, loc, tile, darkModeEpoch)) {
            continue;
        }
        Pixmap* bmp = e->bitmap;
        float cost = bmp && bmp->data ? StandInCost(Size(bmp->width, bmp->height), target) : FLT_MAX;
        if (!best || cost < bestCost) {
            best = e;
            bestCost = cost;
        }
    }
    if (best) {
        best->refs++;
    }
    return best;
}

// Of bitmaps rendered at several zooms, the closest to the drawn size is the
// stand-in; a bigger one beats an equally far smaller one, which would blur.
bool RenderCache_UnitTestStandIn() {
    Size target(400, 500);
    Size bigger(440, 550), smaller(360, 450), half(200, 250), quarter(100, 125), twice(800, 1000);
    bool ok = StandInCost(bigger, target) < StandInCost(smaller, target);
    ok = ok && StandInCost(smaller, target) < StandInCost(half, target);
    ok = ok && StandInCost(twice, target) < StandInCost(half, target);
    ok = ok && StandInCost(half, target) < StandInCost(quarter, target);
    ok = ok && StandInCost(target, target) == 0.0f;
    ok = ok && StandInCost(Size(), target) == FLT_MAX && StandInCost(bigger, Size()) == FLT_MAX;
    return ok;
}

bool RenderCache::Exists(DisplayModel* dm, int pageNo, int rotation, float zoom, TilePosition* tile) {
    BitmapCacheEntry* entry = Find(dm, pageNo, rotation, zoom, tile);
    if (entry) {
        DropCacheEntry(entry);
    }
    return entry != nullptr;
}

// Count row padding and native pixel formats. Some platform bitmaps have
// no accessible stride, so use the 32 bpp estimate for those.
static i64 CachedBitmapBytes(const Pixmap* bmp) {
    return bmp && bmp->stride ? std::abs((i64)bmp->stride) * bmp->height : PixmapByteSize(bmp);
}

bool RenderCache::DropCacheEntry(BitmapCacheEntry* entry) {
    ScopedRecursiveMutex scope(&cacheAccess);
    if (ReportIf(!entry)) {
        return false;
    }
    int idx = entry->cacheIdx;
    if (ReportIf(idx < 0 || idx >= len(cache) || cache[idx] != entry || entry->refs <= 0)) {
        return false;
    }
    --entry->refs;
    if (entry->refs > 0) {
        return false;
    }
    ReportIf(entry->refs != 0);
    rcLogf("RenderCache::DropCacheEntry: dm: 0x%p, pageNo: %d, rotation: %d, zoom: %.2f\n", entry->dm, entry->pageNo,
           entry->rotation, entry->zoom);

    UnregisterCachedObject((uintptr_t)entry);
    cacheBytes -= CachedBitmapBytes(entry->bitmap);
    VecRemoveAt(cache, idx);
    for (int i = idx; i < len(cache); i++) {
        cache[i]->cacheIdx = i;
    }
    delete entry;
    ReportIf(cacheBytes < 0);

    return true;
}

bool RenderCache::DropCacheEntryIfNotUsed(BitmapCacheEntry* entry) {
    ScopedRecursiveMutex scope(&cacheAccess);
    if (!entry || entry->refs > 1) {
        return false;
    }
    return DropCacheEntry(entry);
}

static i64 CurrentCacheBudget(RenderCache* rc) {
    if (rc->cacheBudgetOverride > 0) {
        return rc->cacheBudgetOverride;
    }
#if defined(__APPLE__)
    // macOS lacks the available-page count used by GetPhysMemoryInfo.
    vm_statistics64_data_t stats{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    mach_port_t host = mach_host_self();
    vm_size_t pageSize = 0;
    bool ok = host_page_size(host, &pageSize) == KERN_SUCCESS &&
              host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&stats, &count) == KERN_SUCCESS;
    mach_port_deallocate(mach_task_self(), host);
    if (!ok) {
        return kMinRenderCacheBudget;
    }
    // macOS keeps free_count tiny while inactive pages remain reclaimable.
    u64 available = ((u64)stats.free_count + (u64)stats.inactive_count) * pageSize;
#else
    u64 available = 0;
    int load = 0;
    if (!GetPhysMemoryInfo(&available, &load)) {
        return kMinRenderCacheBudget;
    }
#endif
    i64 budget = RenderCacheBudget(available, (u64)rc->cacheBytes);
    if constexpr (sizeof(void*) == 4) {
        // 32-bit processes share a 2-4 GiB virtual address space regardless of
        // host RAM, so do not scale the cache budget above the floor.
        return std::min(budget, kMinRenderCacheBudget);
    }
    return budget;
}

// Called with cacheAccess held. One incoming bitmap can replace many small
// ones. Walk forward so oldest entries are evicted first (FIFO).
static bool MakeRoomForBitmap(RenderCache* rc, const PageRenderRequest& req, i64 bytes) {
    // Avoid querying the OS when even the minimum budget has room.
    if (!rc->cacheBudgetOverride && rc->cacheBytes <= kMinRenderCacheBudget - bytes) {
        return true;
    }
    i64 target = CurrentCacheBudget(rc) - bytes;
    if (rc->cacheBytes <= target) {
        return true;
    }

    DisplayModel* dm = req.dm;
    bool visible;
    {
        ScopedMutex pagesScope(&dm->pagesInfoLock);
        visible = !AtomicBoolGet(&dm->backgroundTab) && dm->PageVisible(req.pageNo) &&
                  (req.tile.res == 0 || IsTileVisible(dm, req.pageNo, req.tile, 0));
    }
    if (target < 0 && !visible) {
        return false;
    }

    auto evict = [&](auto matches) {
        for (int i = 0; i < len(rc->cache) && rc->cacheBytes > target;) {
            auto* e = rc->cache[i];
            if (e->refs == 1 && matches(e)) {
                rc->DropCacheEntry(e);
            } else {
                i++;
            }
        }
    };
    {
        ScopedMutex pagesScope(&dm->pagesInfoLock);
        evict([&](BitmapCacheEntry* e) { return e->dm == dm && !dm->PageVisibleNearby(e->pageNo); });
        evict([&](BitmapCacheEntry* e) {
            return e->dm == dm && (visible || !dm->PageVisible(e->pageNo)) &&
                   (e->zoom != dm->GetRenderZoom(e->pageNo) ||
                    e->rotation != NormalizeRotation(dm->PageRotation(e->pageNo)));
        });
        evict([&](BitmapCacheEntry* e) {
            return e->dm == dm && e->tile.res > 0 && !IsTileVisible(dm, e->pageNo, e->tile, 0);
        });
    }
    // Another document may be on screen in another window. Hold only its
    // page lock while checking it, never two models' locks at once.
    evict([&](BitmapCacheEntry* e) {
        if (e->dm == dm) {
            return false;
        }
        if (AtomicBoolGet(&e->dm->backgroundTab)) {
            return true;
        }
        ScopedMutex pagesScope(&e->dm->pagesInfoLock);
        return !e->dm->PageVisible(e->pageNo);
    });
    if (rc->cacheBytes <= target) {
        return true;
    }
    if (!visible) {
        return false;
    }
    // Sacrifice predictions before exceeding the budget. Rejecting a visible
    // tile would cause each repaint to request the same tile again.
    ScopedMutex pagesScope(&dm->pagesInfoLock);
    evict([&](BitmapCacheEntry* e) { return e->dm == dm && !dm->PageVisible(e->pageNo); });
    return true;
}

extern RenderCache* gRenderCache;

// CachedObject ids come from an unlocked snapshot, so another thread may have
// removed and freed the entry before the trim callback examines it.
bool RenderCache::IsCached(BitmapCacheEntry* entry) {
    ScopedRecursiveMutex scope(&cacheAccess);
    for (int i = 0; i < len(cache); i++) {
        if (cache[i] == entry) {
            return true;
        }
    }
    return false;
}

static bool RenderCacheCanFree(WindowTab* currTab, CachedObject* o) {
    (void)currTab;
    if (!gRenderCache || !o) {
        return false;
    }
    auto* entry = (BitmapCacheEntry*)o->id;
    ScopedRecursiveMutex scope(&gRenderCache->cacheAccess);
    if (!gRenderCache->IsCached(entry) || !IsCurrentCachedObject(o) || entry->refs > 1) {
        return false;
    }
    return !(entry->dm && entry->dm->PageVisibleNearbyLocked(entry->pageNo));
}

static bool RenderCacheFree(WindowTab* currTab, CachedObject* o) {
    (void)currTab;
    if (!gRenderCache || !o) {
        return false;
    }
    auto* entry = (BitmapCacheEntry*)o->id;
    ScopedRecursiveMutex scope(&gRenderCache->cacheAccess);
    if (!gRenderCache->IsCached(entry) || !IsCurrentCachedObject(o)) {
        return false;
    }
    return gRenderCache->DropCacheEntryIfNotUsed(entry);
}

void RenderCache::Add(PageRenderRequest& req, Pixmap* bmp) {
    ScopedRecursiveMutex scope(&cacheAccess);
    ReportIf(!req.dm);

    req.rotation = NormalizeRotation(req.rotation);

    /* It's possible there still is a cached bitmap with different zoom/rotation */
    FreePage(req.dm, req.pageNo, &req.tile);

    i64 bytes = CachedBitmapBytes(bmp);
    if (!MakeRoomForBitmap(this, req, bytes)) {
        FreePixmap(bmp);
        return;
    }

    // Copy the PageRenderRequest as it will be reused
    auto* entry = new BitmapCacheEntry(req.dm, req.pageNo, req.rotation, req.zoom, req.tile, bmp);
    entry->loc = req.loc;
    entry->darkModeEpoch = req.darkModeEpoch;
    if (!VecAppend(cache, entry)) {
        delete entry;
        return;
    }
    entry->cacheIdx = len(cache) - 1;
    cacheBytes += bytes;

    CachedObject o{};
    o.id = (uintptr_t)entry;
    o.size = (u64)bytes;
    o.kind = kindCachedRender;
    o.pageNo = req.pageNo;
    o.zoom = req.zoom;
    o.engine = req.dm->GetEngine();
    o.canFree = RenderCacheCanFree;
    o.free = RenderCacheFree;
    DidAllocateCachedObject(&o);
}

static RectF GetTileRect(RectF pagerect, TilePosition tile) {
    ReportIf(tile.res > 30);
    RectF rect;
    rect.dx = pagerect.dx / (float)(1ULL << tile.res);
    rect.dy = pagerect.dy / (float)(1ULL << tile.res);
    rect.x = pagerect.x + ((float)tile.col * rect.dx);
    rect.y = pagerect.y + ((float)((1ULL << tile.res) - tile.row - 1) * rect.dy);
    return rect;
}

// get the coordinates of a specific tile
static Rect GetTileRectDevice(DisplayModel* dm, int pageNo, int rotation, float zoom, TilePosition tile) {
    EngineBase* engine = dm->GetEngine();
    RectF pageBox = dm->PageMediaBoxForLayout(pageNo);
    if (tile.res > 0 && tile.res != kInvalidTileRes) {
        pageBox = GetTileRect(pageBox, tile);
    }
    return engine->Transform(pageBox, pageNo, zoom, rotation).Round();
}

static RectF GetTileRectUser(DisplayModel* dm, int pageNo, int rotation, float zoom, TilePosition tile) {
    // Render the exact screen pixel bounds so painting doesn't rescale finished tiles.
    Rect pixelBox = GetTileRectDevice(dm, pageNo, rotation, zoom, tile);
    return dm->GetEngine()->Transform(ToRectF(pixelBox), pageNo, zoom, rotation, true);
}

static Rect GetTileOnScreen(DisplayModel* dm, int pageNo, int rotation, float zoom, TilePosition tile,
                            Rect pageOnScreen) {
    Rect bbox = GetTileRectDevice(dm, pageNo, rotation, zoom, tile);
    RectF pageBox = dm->PageMediaBoxForLayout(pageNo);
    Rect pagePixels = dm->GetEngine()->Transform(pageBox, pageNo, zoom, rotation).Round();
    bbox.Offset(pageOnScreen.x - pagePixels.x, pageOnScreen.y - pagePixels.y);
    return bbox;
}

static bool IsTileVisible(DisplayModel* dm, int pageNo, TilePosition tile, float fuzz = 0) {
    if (!dm) {
        return false;
    }
    PageInfo* pageInfo = dm->GetPageInfo(pageNo);
    EngineBase* engine = dm->GetEngine();
    if (!engine || !pageInfo) {
        return false;
    }
    int rotation = dm->PageRotation(pageNo);
    float zoom = dm->GetZoomReal(pageNo);
    Rect r = pageInfo->pageOnScreen;
    Rect tileOnScreen = GetTileOnScreen(dm, pageNo, rotation, zoom, tile, r);
    // consider nearby tiles visible depending on the fuzz factor
    tileOnScreen.x -= (int)((float)tileOnScreen.dx * fuzz * 0.5);
    tileOnScreen.dx = (int)((float)tileOnScreen.dx * (fuzz + 1));
    tileOnScreen.y -= (int)((float)tileOnScreen.dy * fuzz * 0.5);
    tileOnScreen.dy = (int)((float)tileOnScreen.dy * (fuzz + 1));
    Rect screen(Point(), dm->GetViewPort().Size());
    return !tileOnScreen.Intersect(screen).IsEmpty();
}

/* Free all bitmaps in the cache that are of a specific page (or all pages
   of the given DisplayModel, or even all invisible pages). */
void RenderCache::FreePage(DisplayModel* dm, int pageNo, TilePosition* tile) {
    rcLogf("RenderCache::FreePage: dm: 0x%p, pageNo: %d\n", dm, pageNo);
    ReportIf(!dm || (pageNo == kInvalidPageNo));
    if (!dm || (pageNo == kInvalidPageNo)) {
        return;
    }
    ScopedRecursiveMutex scope(&cacheAccess);

    // must go from end because freeing changes the cache
    for (int i = len(cache) - 1; i >= 0; i--) {
        BitmapCacheEntry* entry = cache[i];
        bool shouldFree = (entry->dm == dm) && (entry->pageNo == pageNo);
        if (shouldFree && tile) {
            // a given tile of the page or all tiles not rendered at a given resolution
            // (and at resolution 0 for quick zoom previews)
            shouldFree =
                (entry->tile == *tile || tile->row == (u16)-1 && entry->tile.res > 0 && entry->tile.res != tile->res ||
                 tile->row == (u16)-1 && entry->tile.res == 0 && entry->outOfDate);
        }
        if (shouldFree) {
            DropCacheEntryIfNotUsed(entry);
        }
    }
}

void RenderCache::FreeForDisplayModel(DisplayModel* dm) {
    rcLogf("RenderCache::FreeForDisplayModel: dm: 0x%p\n", dm);
    ScopedRecursiveMutex scope(&cacheAccess);
    // must go from end because freeing changes the cache
    for (int i = len(cache) - 1; i >= 0; i--) {
        BitmapCacheEntry* entry = cache[i];
        if (entry->dm == dm) {
            DropCacheEntryIfNotUsed(entry);
        }
    }
}

// keep the cached bitmaps for visible pages to avoid flickering during a reload.
// mark invisible pages as out-of-date to prevent inconsistencies
void RenderCache::KeepForDisplayModel(DisplayModel* oldDm, DisplayModel* newDm) {
    ScopedRecursiveMutex scope(&cacheAccess);
    for (int i = 0; i < len(cache); i++) {
        BitmapCacheEntry* entry = cache[i];
        if (entry->dm != oldDm) {
            continue;
        }
        if (oldDm->PageVisible(entry->pageNo)) {
            entry->dm = newDm;
        }
        // make sure that the page is rerendered eventually
        entry->zoom = kInvalidZoom;
        entry->outOfDate = true;
    }
}

// a chapter (re)laid out and the engine's flat page numbering shifted under dm:
// remap cache entries / requests to their new pageNo by loc, dropping ones
// whose loc no longer maps to a page (e.g. the chapter shrank)
void RenderCache::RekeyForLayoutChange(DisplayModel* dm) {
    ScopedRecursiveMutex scopeReq(&requestAccess);
    ScopedRecursiveMutex scopeCache(&cacheAccess);

    auto findPageNo = [dm](Location loc) -> int {
        for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
            PageInfo* pi = dm->GetPageInfo(pageNo);
            if (pi && pi->loc == loc) {
                return pageNo;
            }
        }
        return kInvalidPageNo;
    };

    for (int i = len(cache) - 1; i >= 0; i--) {
        BitmapCacheEntry* e = cache[i];
        if (e->dm != dm) {
            continue;
        }
        int newPageNo = e->loc.IsValid() ? findPageNo(e->loc) : kInvalidPageNo;
        if (newPageNo == kInvalidPageNo) {
            DropCacheEntryIfNotUsed(e);
        } else {
            e->pageNo = newPageNo;
        }
    }

    int reqCount = requestCount;
    int curPos = 0;
    for (int i = 0; i < reqCount; i++) {
        PageRenderRequest* req = &(requests[i]);
        if (i != curPos) {
            requests[curPos] = requests[i];
        }
        if (req->dm != dm) {
            curPos++;
            continue;
        }
        int newPageNo = req->loc.IsValid() ? findPageNo(req->loc) : kInvalidPageNo;
        if (newPageNo == kInvalidPageNo) {
            // no cb call: same "treat as aborted" contract as ClearQueueForDisplayModel
            requestCount--;
        } else {
            requests[curPos].pageNo = newPageNo;
            curPos++;
        }
    }
    UpdateRenderInfo();

    for (int i = 0; i < nRenderThreads; i++) {
        PageRenderRequest* cr = curReqs[i];
        if (!cr || cr->dm != dm) {
            continue;
        }
        int newPageNo = cr->loc.IsValid() ? findPageNo(cr->loc) : kInvalidPageNo;
        if (newPageNo == kInvalidPageNo) {
            AbortCurrentRequest(i);
        } else {
            cr->pageNo = newPageNo;
        }
    }
}

// marks all tiles containing rect of pageNo as out of date
void RenderCache::Invalidate(DisplayModel* dm, int pageNo, RectF rect) {
    if (dm->splitCopy && dm->splitCopy->ValidPageNo(pageNo)) {
        Invalidate(dm->splitCopy, pageNo, rect);
    }
    ScopedRecursiveMutex scopeReq(&requestAccess);

    ClearQueueForDisplayModel(dm, pageNo);
    for (int i = 0; i < nRenderThreads; i++) {
        if (curReqs[i] && curReqs[i]->dm == dm && curReqs[i]->pageNo == pageNo) {
            AbortCurrentRequest(i);
        }
    }

    ScopedRecursiveMutex scopeCache(&cacheAccess);

    RectF mediabox = dm->GetEngine()->PageMediabox(pageNo);
    for (int i = 0; i < len(cache); i++) {
        auto* e = cache[i];
        if (e->dm == dm && e->pageNo == pageNo && !GetTileRect(mediabox, e->tile).Intersect(rect).IsEmpty()) {
            e->zoom = kInvalidZoom;
            e->outOfDate = true;
        }
    }
}

// Re-render all of dm's pages, e.g. after a brightness change. Unlike
// FreeForDisplayModel, the stale bitmaps stay on screen until replaced.
void RenderCache::InvalidateAll(DisplayModel* dm) {
    if (dm->splitCopy) {
        dm->splitCopy->brightness = dm->brightness;
        dm->splitCopy->contrast = dm->contrast;
        InvalidateAll(dm->splitCopy);
    }
    ScopedRecursiveMutex scopeReq(&requestAccess);
    AbortRendering(dm);

    ScopedRecursiveMutex scopeCache(&cacheAccess);
    for (int i = 0; i < len(cache); i++) {
        auto* e = cache[i];
        if (e->dm == dm) {
            e->zoom = kInvalidZoom;
            e->outOfDate = true;
        }
    }
}

// determine the count of tiles required for a page at a given zoom level
u16 RenderCache::GetTileRes(DisplayModel* dm, int pageNo) const {
    auto* engine = dm->GetEngine();
    RectF mediabox = dm->PageMediaBoxForLayout(pageNo);
    float zoom = dm->GetRenderZoom(pageNo);
    float zoomVirt = dm->GetZoomVirtual();
    Rect viewPort = dm->GetViewPort();
    int rotation = dm->PageRotation(pageNo);
    RectF pixelbox = engine->Transform(mediabox, pageNo, zoom, rotation);
    // pixelbox is in render pixels; the viewport is in layout pixels
    float scale = dm->renderScale > 0 ? dm->renderScale : 1;
    float viewDx = (float)viewPort.dx * scale;
    float viewDy = (float)viewPort.dy * scale;

    float factorW = pixelbox.dx / (float)(maxTileSize.dx + 1);
    float factorH = pixelbox.dy / (float)(maxTileSize.dy + 1);
    // using the geometric mean instead of the maximum factor
    // so that the tile area doesn't get too small in comparison
    // to maxTileSize (but remains smaller)
    float factorAvg = sqrtf(factorW * factorH);

    // use larger tiles when fitting page or width or when a page is smaller
    // than the visible canvas width/height or when rendering pages
    // without clipping optimizations
    if (zoomVirt == kZoomFitPage || zoomVirt == kZoomFitWidth || pixelbox.dx <= viewDx || pixelbox.dy < viewDy ||
        !engine->HasClipOptimizations(pageNo)) {
        factorAvg /= 2.0;
    }

    u16 res = 0;
    if (factorAvg > 1.5) {
        res = (u16)ceilf(logf(factorAvg) / logf(2.0f));
    }
    // limit res to 30, so that (1 << res) doesn't overflow for 32-bit signed int
    return std::min(res, (u16)30);
}

// get the maximum resolution available for the given page
u16 RenderCache::GetMaxTileRes(DisplayModel* dm, int pageNo, int rotation) {
    ScopedRecursiveMutex scope(&cacheAccess);
    u16 maxRes = 0;
    for (int i = 0; i < len(cache); i++) {
        auto* e = cache[i];
        if (e->dm == dm && e->pageNo == pageNo && e->rotation == rotation) {
            maxRes = std::max(e->tile.res, maxRes);
        }
    }
    return maxRes;
}

static void CallRenderAborted(PageRenderRequest* req);

// reduce the size of tiles in order to hopefully use less memory overall
bool RenderCache::ReduceTileSize() {
    rcLogf("RenderCache::ReduceTileSize: reducing tile size (current: %d x %d)\n", maxTileSize.dx, maxTileSize.dy);
    if (maxTileSize.dx < 200 || maxTileSize.dy < 200) {
        return false;
    }

    ScopedRecursiveMutex scope1(&requestAccess);
    {
        ScopedRecursiveMutex scope2(&cacheAccess);

        if (maxTileSize.dx > maxTileSize.dy) {
            maxTileSize.dx /= 2;
        } else {
            maxTileSize.dy /= 2;
        }
        nTileSizeReductions++;

        // invalidate all rendered bitmaps and all requests (force-clear: PaintTile may
        // hold refs from Find(), so DropCacheEntryIfNotUsed would never make progress)
        for (int i = len(cache) - 1; i >= 0; i--) {
            UnregisterCachedObject((uintptr_t)cache[i]);
            delete cache[i];
        }
        VecReset(cache);
        cacheBytes = 0;
    }
    for (int i = 0; i < requestCount; i++) {
        CallRenderAborted(&requests[i]);
    }
    requestCount = 0;
    for (int i = 0; i < nRenderThreads; i++) {
        AbortCurrentRequest(i);
    }

    return true;
}

void RenderCache::RequestRendering(DisplayModel* dm, int pageNo) {
    // a page that laid out with an invalid zoom (e.g. a zero-sized page) can't be rendered
    if (dm->GetZoomReal(pageNo) <= 0) {
        return;
    }
    dm->EnsureMediaBoxForRender(pageNo);
    TilePosition tile(GetTileRes(dm, pageNo), 0, 0);
    // only honor the request if there's a good chance that the
    // rendered tile will actually be used
    if (tile.res > 1) {
        return;
    }

    RequestRendering(dm, pageNo, tile);
    // render both tiles of the first row when splitting a page in four
    // (which always happens on larger displays for Fit Width)
    if (tile.res == 1 && !IsRenderQueueFull()) {
        tile.col = 1;
        RequestRendering(dm, pageNo, tile, false);
    }
}

/* Render a bitmap for page <pageNo> in <dm>. */
void RenderCache::RequestRendering(DisplayModel* dm, int pageNo, TilePosition tile, bool clearQueueForPage,
                                   const PredictiveChain* chain) {
    ScopedRecursiveMutex scope(&requestAccess);
    ReportIf(!dm);
    if (!dm || dm->pauseRendering) {
        return;
    }

    for (int i = 0; i < nRenderThreads; i++) {
        auto* cr = curReqs[i];
        if (cr && cr->dm == dm && !dm->PageVisibleNearby(cr->pageNo)) {
            AbortCurrentRequest(i);
        }
    }

    int rotation = NormalizeRotation(dm->PageRotation(pageNo));
    float zoom = dm->GetRenderZoom(pageNo);

    for (int i = 0; i < nRenderThreads; i++) {
        auto* cr = curReqs[i];
        // an aborted request will be discarded when the render thread notices, so
        // it doesn't count as rendering this page - we must queue a new request
        bool isRenderingTile = cr && !cr->abort && (cr->pageNo == pageNo) && (cr->dm == dm) && (cr->tile == tile);
        if (isRenderingTile) {
            if ((cr->zoom == zoom) && (cr->rotation == rotation)) {
                /* we're already rendering exactly the same page */
                return;
            }
            /* Currently rendered page is for the same page but with different zoom
            or rotation, so abort it */
            AbortCurrentRequest(i);
        }
    }

    // clear requests for tiles of different resolution and invisible tiles
    if (clearQueueForPage) {
        ClearQueueForDisplayModel(dm, pageNo, &tile);
    }

    for (int i = 0; i < requestCount; i++) {
        PageRenderRequest* req = &(requests[i]);
        if ((req->pageNo == pageNo) && (req->dm == dm) && (req->tile == tile)) {
            if ((req->zoom == zoom) && (req->rotation == rotation)) {
                /* Request with exactly the same parameters already queued for
                   rendering. Move it to the top of the queue so that it'll
                   be rendered faster. */
                PageRenderRequest tmp;
                tmp = requests[requestCount - 1];
                requests[requestCount - 1] = *req;
                *req = tmp;
            } else {
                /* There was a request queued for the same page but with different
                   zoom or rotation, so only replace this request */
                req->zoom = zoom;
                req->rotation = rotation;
                req->pageRect = GetTileRectUser(dm, pageNo, rotation, zoom, tile);
            }
            return;
        }
    }

    if (Exists(dm, pageNo, rotation, zoom, &tile)) {
        /* This page has already been rendered in the correct dimensions
           and isn't about to be rerendered in different dimensions */
        return;
    }

    auto cb = MkMethod1<DisplayModel, PageRenderRequest*, &DisplayModel::RenderFinishedAsync>(dm);
    Render(dm, pageNo, rotation, zoom, tile, cb, chain);
}

// Start (or continue) a chain of predictive renders. Renders the first page in
// `pages` that still needs rendering, carrying the rest forward so that when it
// finishes the next one is requested, and so on - rendering predicted pages one
// at a time instead of flooding the queue. The chain stops once `originPageNo`
// (the visible page that started it) is no longer visible.
// start (or continue) a chained predictive render anchored to originPageNo
void RenderCache::RequestPredictiveRendering(DisplayModel* dm, int originPageNo, const int* pages, int nPages) {
    ReportIf(!dm);
    if (!dm || dm->pauseRendering) {
        return;
    }
    // the view has moved on - don't keep rendering pages predicted for it
    if (!dm->PageVisible(originPageNo)) {
        return;
    }

    // find the first page that actually needs rendering (skip cached/invalid)
    int i = 0;
    for (; i < nPages; i++) {
        int pageNo = pages[i];
        if (!dm->ValidPageNo(pageNo) || !dm->ShouldCacheRendering(pageNo)) {
            continue;
        }
        float zoom = dm->GetRenderZoom(pageNo);
        if (zoom <= 0) {
            continue;
        }
        dm->EnsureMediaBoxForRender(pageNo);
        TilePosition tile(GetTileRes(dm, pageNo), 0, 0);
        if (tile.res > 1) {
            continue;
        }
        if (!Exists(dm, pageNo, dm->PageRotation(pageNo), zoom, &tile)) {
            break;
        }
    }
    if (i >= nPages) {
        // nothing left to predict
        return;
    }

    // carry the remaining pages forward so they're chained after this one
    PredictiveChain chain;
    chain.originPageNo = originPageNo;
    for (int j = i + 1; j < nPages && chain.nPages < kMaxPredictiveRequests; j++) {
        chain.pages[chain.nPages++] = pages[j];
    }
    TilePosition tile(GetTileRes(dm, pages[i]), 0, 0);
    RequestRendering(dm, pages[i], tile, true, &chain);
}

// Notify the caller when a request is dropped or refused.
static void CallRenderAborted(PageRenderRequest* req) {
    req->abort = true;
    req->bmp = nullptr;
    req->errorCode = 0;
    if (req->renderFinishedCb.IsValid()) {
        req->renderFinishedCb.Call(req);
    }
}

bool RenderCache::Render(DisplayModel* dm, int pageNo, int rotation, float zoom, const TilePosition& tile,
                         const Func1<PageRenderRequest*>& renderFinishedCb, const PredictiveChain* chain) {
    rcLogf("RenderCache::Render: pageNo %d\n", pageNo);
    ReportIf(!dm);
    ReportIf(!renderFinishedCb.IsValid());
    if (!dm || dm->pauseRendering) {
        PageRenderRequest refused;
        refused.dm = dm;
        refused.pageNo = pageNo;
        refused.renderFinishedCb = renderFinishedCb;
        CallRenderAborted(&refused);
        return false;
    }

    ScopedRecursiveMutex scope(&requestAccess);
    PageRenderRequest* newRequest;

    /* add request to the queue */
    // startRendering counts queued requests: one that replaces the oldest
    // in a full queue doesn't add one
    bool queueWasFull = requestCount == kMaxPageRequests;
    if (queueWasFull) {
        /* queue is full -> remove the oldest items on the queue */
        CallRenderAborted(&requests[0]);
        // PageRenderRequest holds a Func1, so it isn't trivially copyable and
        // memmove() over it is undefined; shift with assignment instead
        for (int i = 0; i < kMaxPageRequests - 1; i++) {
            requests[i] = requests[i + 1];
        }
        newRequest = &(requests[kMaxPageRequests - 1]);
    } else {
        newRequest = &(requests[requestCount]);
        requestCount++;
    }
    ReportIf(requestCount > kMaxPageRequests);

    newRequest->dm = dm;
    newRequest->pageNo = pageNo;
    newRequest->rotation = rotation;
    newRequest->zoom = zoom;
    PageInfo* pi = dm->GetPageInfo(pageNo);
    newRequest->loc = pi ? pi->loc : kInvalidLocation;
    newRequest->pageRect = GetTileRectUser(dm, pageNo, rotation, zoom, tile);
    newRequest->tile = tile;
    newRequest->abort = false;
    newRequest->abortCookie = nullptr;
    newRequest->timestamp = GetTickCount64();
    newRequest->bmp = nullptr;
    newRequest->errorCode = 0;
    newRequest->predictiveOriginPageNo = 0;
    newRequest->nPredictiveRequests = 0;
    if (chain) {
        newRequest->predictiveOriginPageNo = chain->originPageNo;
        newRequest->nPredictiveRequests = chain->nPages;
        for (int i = 0; i < chain->nPages; i++) {
            newRequest->predictiveRequests[i] = chain->pages[i];
        }
    }
    newRequest->renderFinishedCb = renderFinishedCb;

    if (!queueWasFull) {
        startRendering.Signal();
    }

    // Lazy thread spawn: if no thread is currently waiting and we're below
    // the cap, start a new one. Existing busy threads will pick up the work
    // when they finish their current task.
    if (pump) {
        SchedulePump();
    } else if (idleThreads == 0 && nRenderThreads < maxRenderThreads) {
        int idx = nRenderThreads;
        auto* td = new RenderThreadData{this, idx};
        renderThreads[idx] = StartThread(MkFunc0(RenderCacheThread, td), StrL("render-cache"));
        if (renderThreads[idx]) {
            nRenderThreads++;
        } else {
            delete td;
        }
    }

    UpdateRenderInfo();
    return true;
}

int RenderCache::GetRenderDelay(DisplayModel* dm, int pageNo, TilePosition tile) {
    ScopedRecursiveMutex scope(&requestAccess);

    for (int i = 0; i < nRenderThreads; i++) {
        auto* cr = curReqs[i];
        // an aborted request produces no bitmap, so don't report it as a pending
        // render - the caller would wait for a result that never arrives
        bool isRenderingTile = cr && !cr->abort && (cr->pageNo == pageNo) && (cr->dm == dm) && (cr->tile == tile);
        if (isRenderingTile) {
            return (int)(GetTickCount64() - cr->timestamp);
        }
    }

    for (int i = 0; i < requestCount; i++) {
        if (requests[i].pageNo == pageNo && requests[i].dm == dm && requests[i].tile == tile) {
            return (int)(GetTickCount64() - requests[i].timestamp);
        }
    }

    return kRenderDelayUndefined;
}

bool RenderCache::GetNextRequest(PageRenderRequest* req, int threadIdx) {
    ScopedRecursiveMutex scope(&requestAccess);

    if (requestCount <= 0 || requestCount > kMaxPageRequests) {
        return false;
    }

    int idx = requestCount - 1;
    requestCount = idx;
    *req = requests[idx];
    req->darkModeEpoch = darkModeEpoch;
    req->grayscale = AtomicBoolGet(&grayscalePageColors);
    req->brightness = req->dm->brightness;
    req->contrast = req->dm->contrast;
    curReqs[threadIdx] = req;
    ReportIf(req->abort);

    UpdateRenderInfo();
    return true;
}

bool RenderCache::ClearCurrentRequest(int threadIdx) {
    AbortCookie* abortCookie = nullptr;
    bool isQueueEmpty = false;
    {
        ScopedRecursiveMutex scope(&requestAccess);
        if (curReqs[threadIdx]) {
            RecordFinishedRequest(curReqs[threadIdx]);
            abortCookie = curReqs[threadIdx]->abortCookie;
        }
        curReqs[threadIdx] = nullptr;

        UpdateRenderInfo();
        isQueueEmpty = requestCount == 0;
    }

    // Cookie destructors are independent of the model and can trip allocator
    // work. Don't hold up UI cancellation while destroying one.
    delete abortCookie;
    return isQueueEmpty;
}

/* Wait until rendering of a page beloging to <dm> has finished. */
/* TODO: this might take some time, would be good to show a dialog to let the
   user know he has to wait until we finish */
void RenderCache::CancelRenderingBlocking(DisplayModel* dm) {
    ClearQueueForDisplayModel(dm);

    for (;;) {
        requestAccess.Lock();
        bool found = false;
        for (int i = 0; i < nRenderThreads; i++) {
            if (curReqs[i] && curReqs[i]->dm == dm) {
                AbortCurrentRequest(i);
                found = true;
            }
        }
        if (!found) {
            // to be on the safe side
            ClearQueueForDisplayModel(dm);
            requestAccess.Unlock();
            return;
        }
        requestAccess.Unlock();

        /* TODO: busy loop is not good, but I don't have a better idea */
        SleepInMs(50);
    }
}

// Like CancelRenderingBlocking() but returns immediately instead of waiting for an
// in-flight render to notice the abort. mupdf only checks the abort cookie
// between display-list ops, so a single big image decode makes that wait run
// into the hundreds of ms -- on the UI thread it's a visible freeze.
//
// Only for callers that are NOT destroying dm: the render thread keeps using
// dm and its engine until the current page is done. Anything that frees the
// model must still use CancelRenderingBlocking() (DisplayModel's destructor does).
// true if a render thread is currently working on a page of dm. Only a snapshot:
// no new requests can appear for a dm that's being torn down (its tab is gone
// and pauseRendering is set), so a false answer stays false.
bool RenderCache::IsRenderingFor(DisplayModel* dm) {
    ScopedRecursiveMutex scope(&requestAccess);
    for (int i = 0; i < nRenderThreads; i++) {
        if (curReqs[i] && curReqs[i]->dm == dm) {
            return true;
        }
    }
    return false;
}

// What the render threads and the cache are doing right now, in one line. A
// test (or a CI run) that times out waiting for a render otherwise only knows
// "still busy", which doesn't say whether one tile is taking forever, tiles
// keep being thrown away and rendered again, or the tiles are simply huge.
TempStr RenderCache::BusyInfoTemp(DisplayModel* dm) {
    ScopedRecursiveMutex scope(&requestAccess);
    u64 now = GetTickCount64();
    TempStr res =
        fmt("tile=%dx%d cache=%d reduced=%d", maxTileSize.dx, maxTileSize.dy, len(cache), nTileSizeReductions);
    for (int i = 0; i < nRenderThreads; i++) {
        auto* r = curReqs[i];
        if (!r) {
            continue;
        }
        u64 age = r->timestamp <= now ? now - r->timestamp : 0;
        Str aborted = r->abort ? StrL(",abort") : Str();
        Str otherDm = (dm && r->dm != dm) ? StrL(",other-dm") : Str();
        TempStr one = fmt(" t%d=p%d,res%d,r%dc%d,%dms%s%s", i, r->pageNo, (int)r->tile.res, (int)r->tile.row,
                          (int)r->tile.col, (int)age, aborted, otherDm);
        res = str::JoinTemp(res, one);
    }
    return res;
}

// true if a worker is rendering a visible page of dm or one is queued.
// Off-screen predictive work does not count: the picture the user (or a
// test capture) sees does not wait on those.
bool RenderCache::IsBusyFor(DisplayModel* dm) {
    if (!dm) {
        return false;
    }
    ScopedRecursiveMutex scope(&requestAccess);
    auto isVisibleReq = [&](PageRenderRequest* r) -> bool {
        return r && r->dm == dm && !r->abort && dm->PageVisible(r->pageNo);
    };
    for (int i = 0; i < nRenderThreads; i++) {
        if (isVisibleReq(curReqs[i])) {
            return true;
        }
    }
    for (int i = 0; i < requestCount; i++) {
        if (isVisibleReq(&requests[i])) {
            return true;
        }
    }
    return false;
}

// true when every on-screen tile of dm is cached at the resolution Paint()
// would ask for. A low-res preview (res 0, or a tile from another zoom) does
// not count: that is the picture waitForWindowIdle mistakes for "done".
bool RenderCache::VisibleTargetTilesReady(DisplayModel* dm, Str* whyNot) {
    auto no = [whyNot](TempStr reason) -> bool {
        if (whyNot) {
            *whyNot = str::DupTemp(reason);
        }
        return false;
    };
    if (!dm || !dm->GetEngine()) {
        return no(StrL("no-dm"));
    }
    int pageCount = dm->PageCount();
    bool anyVisible = false;
    for (int pageNo = 1; pageNo <= pageCount; pageNo++) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        if (!pi || !pi->isShown || pi->visibleRatio == 0) {
            continue;
        }
        if (pi->pageOnScreen.IsEmpty()) {
            return no(fmt("p%d no-rect", pageNo));
        }
        anyVisible = true;
        if (!dm->ShouldCacheRendering(pageNo)) {
            continue;
        }
        int rotation = dm->PageRotation(pageNo);
        float zoom = dm->GetZoomReal(pageNo);
        float renderZoom = dm->GetRenderZoom(pageNo);
        if (zoom <= 0) {
            return no(fmt("p%d zoom=%.2f", pageNo, zoom));
        }
        u16 targetRes = GetTileRes(dm, pageNo);
        Rect screen(Point(), dm->GetViewPort().Size());
        // same subdivision Paint() uses, so we only look at tiles that
        // actually show — at 1000000% a full 2^res grid would be millions
        Vec<TilePosition> queue;
        VecAppend(queue, TilePosition(0, 0, 0));
        bool sawTarget = false;
        while (len(queue) > 0) {
            TilePosition tile = VecPopAt(queue, 0);
            Rect tileOnScreen = GetTileOnScreen(dm, pageNo, rotation, zoom, tile, pi->pageOnScreen);
            if (tileOnScreen.IsEmpty()) {
                continue;
            }
            tileOnScreen = pi->pageOnScreen.Intersect(tileOnScreen);
            if (tileOnScreen.IsEmpty() || tileOnScreen.Intersect(screen).IsEmpty()) {
                continue;
            }
            if (tile.res == targetRes) {
                sawTarget = true;
                if (!Exists(dm, pageNo, rotation, renderZoom, &tile)) {
                    return no(fmt("p%d miss res=%d r%d,c%d", pageNo, (int)tile.res, (int)tile.row, (int)tile.col));
                }
                continue;
            }
            if (tile.res >= targetRes) {
                continue;
            }
            VecAppend(queue, TilePosition((u16)(tile.res + 1), (u16)(tile.row * 2), (u16)(tile.col * 2)));
            VecAppend(queue, TilePosition((u16)(tile.res + 1), (u16)(tile.row * 2), (u16)((tile.col * 2) + 1)));
            VecAppend(queue, TilePosition((u16)(tile.res + 1), (u16)((tile.row * 2) + 1), (u16)(tile.col * 2)));
            VecAppend(queue, TilePosition((u16)(tile.res + 1), (u16)((tile.row * 2) + 1), (u16)((tile.col * 2) + 1)));
        }
        if (!sawTarget) {
            return no(fmt("p%d no-tile-at-res=%d", pageNo, (int)targetRes));
        }
    }
    if (!anyVisible) {
        // No page overlaps the viewport. That is a real, settled state, not
        // work in progress: a document with one page far wider than the rest
        // centers the narrow ones in a canvas as wide as the widest, so
        // scrolled to the left edge the viewport can show no page at all
        // (issue #1438's document). There is nothing left to render, so this
        // is idle - unless the pages have not been laid out yet, which is what
        // an empty canvas means.
        if (dm->GetCanvasSize().IsEmpty()) {
            return no(StrL("no-layout"));
        }
    }
    return true;
}

void RenderCache::AbortRendering(DisplayModel* dm) {
    ScopedRecursiveMutex scope(&requestAccess);
    ClearQueueForDisplayModel(dm);
    for (int i = 0; i < nRenderThreads; i++) {
        if (curReqs[i] && curReqs[i]->dm == dm) {
            AbortCurrentRequest(i);
        }
    }
}

void RenderCache::ClearQueueForDisplayModel(DisplayModel* dm, int pageNo, TilePosition* tile) {
    ScopedRecursiveMutex scope(&requestAccess);
    int reqCount = requestCount;
    int curPos = 0;
    for (int i = 0; i < reqCount; i++) {
        PageRenderRequest* req = &(requests[i]);
        bool shouldRemove = req->dm == dm && (pageNo == kRenderCacheAllPages || req->pageNo == pageNo) &&
                            (!tile || req->tile.res != tile->res || !IsTileVisible(dm, req->pageNo, req->tile, 0.5));
        if (shouldRemove) {
            CallRenderAborted(req);
        }
        if (i != curPos) {
            requests[curPos] = requests[i];
        }
        if (shouldRemove) {
            requestCount--;
        } else {
            curPos++;
        }
    }
    UpdateRenderInfo();
}

void RenderCache::AbortCurrentRequest(int threadIdx) {
    ScopedRecursiveMutex scope(&requestAccess);
    auto* cr = curReqs[threadIdx];
    if (!cr) {
        return;
    }
    if (cr->abortCookie) {
        cr->abortCookie->Abort();
    }
    cr->abort = true;
    UpdateRenderInfo();
}

void RenderCache::BumpDarkModeEpoch() {
    ScopedRecursiveMutex scope(&requestAccess);
    darkModeEpoch++;
}

// AbortCurrentRequest sets req.abort and BumpDarkModeEpoch the epoch from
// another thread, both under requestAccess
static bool RenderWasDropped(RenderCache* cache, PageRenderRequest& req) {
    ScopedRecursiveMutex scope(&cache->requestAccess);
    return req.abort || req.darkModeEpoch != cache->darkModeEpoch;
}

// Renders one queued request into the cache. Returns false when the queue was
// empty; a request that turns out to be stale still counts as taken.
static bool RenderCacheRunOne(RenderCache* cache, int threadIdx, PageRenderRequest& req) {
    if (!cache->GetNextRequest(&req, threadIdx)) {
        return false;
    }

    if (!req.dm->PageVisibleNearbyLocked(req.pageNo) && !req.renderFinishedCb.IsValid()) {
        return true;
    }

    if (req.dm->pauseRendering) {
        CallRenderAborted(&req);
        return true;
    }

    ReportIf(req.abortCookie != nullptr);
    // an abort before the engine publishes its cookie can't stop the render:
    // don't start one that's already dropped
    if (RenderWasDropped(cache, req)) {
        CallRenderAborted(&req);
        return true;
    }
    EngineBase* engine = req.dm->GetEngine();

    RenderPageArgs args(req.pageNo, req.zoom, req.rotation, &req.pageRect, RenderTarget::View, &req.abortCookie);
    if (req.loc.IsValid()) {
        args.loc = req.loc;
    }
    // the canvas paints the document background before drawing the page,
    // so a page with transparency composites over it (#5844)
    args.keepAlpha = true;
    args.transparentBackdrop = ShowTransparencyGrid();
    DarkModeProfile darkProfile;
    BuildViewDarkModeProfile(engine, &darkProfile);
    if (darkProfile.mode != PageColorMode::Normal) {
        args.darkProfile = &darkProfile;
    }
    // a previous render might have run a 3rd-party WIC codec that unmasked
    // fp exceptions on this thread, which would crash mupdf float math
    // ng: WIC is win32; nothing unmasks them on the other platforms
#if OS_WIN
    MaskFpExceptions();
#endif
    auto timeStart = TimeGet();
    Pixmap* bmp = engine->RenderPage(args);
    if (RenderWasDropped(cache, req)) {
        // aborted or colors changed mid-render - discard result
        FreePixmap(bmp);
        CallRenderAborted(&req);
        return true;
    }
    auto durMs = TimeSinceInMs(timeStart);
    if (durMs > 300) {
        auto path = engine->FilePath();
        logf("Slow rendering: %.2f ms, page: %d in '%s'\n", (float)durMs, req.pageNo, path);
    }

    req.bmp = bmp;
    req.errorCode = bmp ? 0 : 1;

    if (bmp) {
        if (req.grayscale) {
            bmp = GrayscalePagePixmap(bmp);
            req.bmp = bmp;
        }
        if (req.brightness != 0 || req.contrast != 0) {
            bmp = AdjustPagePixmap(bmp, req.brightness, req.contrast);
            req.bmp = bmp;
        }
        RecolorPagePixmap(cache, engine, args, bmp);
        // after the recolor and for every engine: the whole page warms, pictures
        // and scans too, as the display's own night light would
        WarmPixmap(bmp, AtomicIntGet(&cache->nightLight));
        if (RenderWasDropped(cache, req)) {
            // colors changed while recoloring - discard result
            FreePixmap(bmp);
            CallRenderAborted(&req);
            return true;
        }
        cache->Add(req, bmp);
        req.bmp = nullptr; // ownership transferred to cache
    }

    ReportIf(!req.renderFinishedCb.IsValid());
    req.renderFinishedCb.Call(&req);
    ResetTempArena();
    return true;
}

static void RenderCacheThread(RenderThreadData* td) {
    RenderCache* cache = td->cache;
    int threadIdx = td->threadIdx;
    delete td;
    // ng: the canvas must never render a page, so say which thread does
    logf("RenderCacheThread: thread %d started on tid %d\n", threadIdx, (int)GetCurrentThreadId());

    // GetNextRequest publishes this address in curReqs until the next
    // ClearCurrentRequest, so it must live across loop iterations.
    PageRenderRequest req;
    for (;;) {
        if (AtomicBoolGet(&cache->shouldExit)) {
            break;
        }
        if (cache->ClearCurrentRequest(threadIdx)) {
            // Mark ourselves idle so Render() knows whether to spawn a new
            // thread when work appears. Increment before waiting, decrement
            // after waking (whether due to new work or shutdown).
            {
                ScopedRecursiveMutex scope(&cache->requestAccess);
                cache->idleThreads++;
            }
            cache->startRendering.Wait();
            {
                ScopedRecursiveMutex scope(&cache->requestAccess);
                cache->idleThreads--;
            }
            if (AtomicBoolGet(&cache->shouldExit)) {
                break;
            }
        }
        RenderCacheRunOne(cache, threadIdx, req);
    }
    logf("RenderCacheThread: exiting\n");
    DestroyTempArena();
}

static void RunPump(RenderCachePump* pump) {
    if (AtomicIntGet(&pump->active)) {
        RenderCache* cache = pump->cache;
        cache->pumpPosted = false;
        auto timeStart = TimeGet();
        PageRenderRequest req;
        while (!AtomicBoolGet(&cache->shouldExit) && RenderCacheRunOne(cache, 0, req)) {
            if (TimeSinceInMs(timeStart) >= kPumpSliceMs) {
                break;
            }
        }
        cache->ClearCurrentRequest(0);
        cache->SchedulePump();
    }
    ReleasePump(pump);
}

void RenderCache::SchedulePump() {
    ScopedRecursiveMutex scope(&requestAccess);
    if (pumpPosted || requestCount == 0 || AtomicBoolGet(&shouldExit)) {
        return;
    }
    pumpPosted = true;
    AtomicIntInc(&pump->refs);
    uitask::Post(MkFunc0(RunPump, pump), "RenderCachePump");
}

// TODO: conceptually, RenderCache is not the right place for code that paints
//       (this is the only place that knows about Tiles, though)
int RenderCache::PaintTile(
#if defined(SUMATRA_NG)
    gpui::PaintCtx* ctx,
#else
    HDC hdc,
#endif
    Rect bounds, DisplayModel* dm, int pageNo, TilePosition tile, Rect tileOnScreen, bool renderMissing,
    bool* renderOutOfDateCue, bool* renderedReplacement) {
    float zoom = dm->GetRenderZoom(pageNo);
    BitmapCacheEntry* entry = Find(dm, pageNo, dm->PageRotation(pageNo), zoom, &tile);
    int renderDelay = 0;

    if (!entry) {
        // A stale comic bitmap at another zoom visibly jumps when stretched.
        bool allowOtherZoom = !isRemoteSession;
        if (allowOtherZoom && dm->GetEngine() && dm->GetEngine()->isImageCollection) {
            allowOtherZoom = false;
        }
        if (allowOtherZoom) {
            if (renderedReplacement) {
                *renderedReplacement = true;
            }
            entry = FindStandIn(dm, pageNo, dm->PageRotation(pageNo), &tile, tileOnScreen.Size());
        }
        renderDelay = GetRenderDelay(dm, pageNo, tile);
        if (renderMissing && kRenderDelayUndefined == renderDelay && !IsRenderQueueFull()) {
            RequestRendering(dm, pageNo, tile);
            renderDelay = 1;
        }
    }
    Pixmap* renderedBmp = entry ? entry->bitmap : nullptr;

    if (!renderedBmp || !renderedBmp->data) {
        bool didReduce = entry && ReduceTileSize();
        if (entry && !didReduce) {
            renderDelay = kRenderDelayFailed;
        } else if (0 == renderDelay) {
            renderDelay = 1;
        }

        // ReduceTileSize() deletes all cache entries; don't touch a stale pointer.
        if (entry && !didReduce) {
            DropCacheEntry(entry);
        }
        return renderDelay;
    }

    Size bmpSize = Size(renderedBmp->width, renderedBmp->height);
    int xSrc = -std::min(tileOnScreen.x, 0);
    int ySrc = -std::min(tileOnScreen.y, 0);
    float factor =
        std::min(1.0f * (float)bmpSize.dx / (float)tileOnScreen.dx, 1.0f * (float)bmpSize.dy / (float)tileOnScreen.dy);

    Rect target = bounds;
    Rect source(xSrc, ySrc, bounds.dx, bounds.dy);
    if (factor != 1.0f) {
        source.x = (int)((float)xSrc * factor);
        source.y = (int)((float)ySrc * factor);
        source.dx = (int)((float)bounds.dx * factor);
        source.dy = (int)((float)bounds.dy * factor);
    }
#if defined(SUMATRA_NG)
    // CmdToggleMirror: Paint() chose the tiles for the mirrored area; each goes
    // to its mirrored place, drawn flipped
    if (dm->GetMirror()) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        Rect page = pi ? pi->pageOnScreen : Rect{};
        target.x = (2 * page.x) + page.dx - (target.x + target.dx);
    }
    CanvasDrawTile(ctx, entry, target, source, dm->GetMirror());
    if (gShowTileLayout) {
        CanvasDrawTileOutline(ctx, bounds);
    }
#else
    BlitPixmapRegion(renderedBmp, hdc, target, source);
    if (gShowTileLayout) {
        HPEN pen = CreatePen(PS_SOLID, 1, kColYellow);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        HdcDrawRect(hdc, bounds);
        DeletePen(SelectObject(hdc, oldPen));
    }
#endif

    if (entry->outOfDate) {
        if (renderOutOfDateCue) {
            *renderOutOfDateCue = true;
        }
        ReportIf(renderedReplacement && !*renderedReplacement);
    }

    DropCacheEntry(entry);
    return 0;
}

static int cmpTilePosition(const TilePosition* a, const TilePosition* b) {
    if (a->res != b->res) {
        return a->res - b->res;
    }
    if (a->row != b->row) {
        return a->row - b->row;
    }
    return a->col - b->col;
}

// returns how much time in ms has past since the most recent rendering
// request for the visible part of the page if nothing at all could be
// painted, 0 if something has been painted and kRenderDelayFailed on failure
int RenderCache::Paint(
#if defined(SUMATRA_NG)
    gpui::PaintCtx* ctx,
#else
    HDC hdc,
#endif
    Rect bounds, DisplayModel* dm, int pageNo, PageInfo* pi, bool* renderOutOfDateCue) {
    ReportIf(!pi->isShown || 0.0 == pi->visibleRatio);

    if (!dm->ShouldCacheRendering(pageNo)) {
#if defined(SUMATRA_NG)
        return kRenderDelayFailed;
#else
        int rotation = dm->PageRotation(pageNo);
        float zoom = dm->GetZoomReal(pageNo);
        bounds = pi->pageOnScreen.Intersect(bounds);

        RectF area = ToRectF(bounds);
        area.Offset((float)-pi->pageOnScreen.x, (float)-pi->pageOnScreen.y);
        RectF pageBox = dm->PageMediaBoxForLayout(pageNo);
        PointF origin = dm->GetEngine()->Transform(pageBox, pageNo, zoom, rotation).TL();
        area.Offset(origin.x, origin.y);
        area = dm->GetEngine()->Transform(area, pageNo, zoom, rotation, true);

        RenderPageArgs args(pageNo, zoom, rotation, &area);
        if (pi->loc.IsValid()) {
            args.loc = pi->loc;
        }
        args.keepAlpha = true;
        args.transparentBackdrop = ShowTransparencyGrid();
        Pixmap* bmp = dm->GetEngine()->RenderPage(args);
        if (AtomicBoolGet(&grayscalePageColors)) {
            bmp = GrayscalePagePixmap(bmp);
        }
        bmp = AdjustPagePixmap(bmp, dm->brightness, dm->contrast);
        WarmPixmap(bmp, AtomicIntGet(&nightLight));

        bool success = bmp && BlitPixmap(bmp, hdc, bounds);
        FreePixmap(bmp);
        return success ? 0 : kRenderDelayFailed;
#endif
    }

    int rotation = dm->PageRotation(pageNo);
    float zoom = dm->GetZoomReal(pageNo);
#if defined(SUMATRA_NG)
    // CmdToggleMirror: what shows in bounds is the mirrored part of the page
    if (dm->GetMirror()) {
        Rect page = pi->pageOnScreen;
        bounds.x = (2 * page.x) + page.dx - (bounds.x + bounds.dx);
    }
#endif
    u16 targetRes = GetTileRes(dm, pageNo);
    u16 maxRes = GetMaxTileRes(dm, pageNo, rotation);
    maxRes = std::max(maxRes, targetRes);

    constexpr int kInlineTiles = 16;
    TilePosition inlineTiles[kInlineTiles];
    Vec<TilePosition> queue;
    VecUseExternalBuffer(queue, inlineTiles);
    VecAppend(queue, TilePosition(0, 0, 0));
    int renderDelayMin = kRenderDelayUndefined;
    bool neededScaling = false;

    int next = 0;
    while (next < len(queue)) {
        TilePosition tile = queue[next++];
        Rect tileOnScreen = GetTileOnScreen(dm, pageNo, rotation, zoom, tile, pi->pageOnScreen);
        if (tileOnScreen.IsEmpty()) {
            renderDelayMin = std::min(kRenderDelayFailed, renderDelayMin);
            continue;
        }
        tileOnScreen = pi->pageOnScreen.Intersect(tileOnScreen);
        Rect isect = bounds.Intersect(tileOnScreen);
        if (isect.IsEmpty()) {
            continue;
        }

        bool isTargetRes = tile.res == targetRes;
#if defined(SUMATRA_NG)
        int renderDelay = PaintTile(ctx, isect, dm, pageNo, tile, tileOnScreen, isTargetRes, renderOutOfDateCue,
                                    isTargetRes ? &neededScaling : nullptr);
#else
        int renderDelay = PaintTile(hdc, isect, dm, pageNo, tile, tileOnScreen, isTargetRes, renderOutOfDateCue,
                                    isTargetRes ? &neededScaling : nullptr);
#endif
        if (!(isTargetRes && 0 == renderDelay) && tile.res < maxRes) {
            VecAppend(queue, TilePosition(tile.res + 1, tile.row * 2, tile.col * 2));
            VecAppend(queue, TilePosition(tile.res + 1, tile.row * 2, (tile.col * 2) + 1));
            VecAppend(queue, TilePosition(tile.res + 1, (tile.row * 2) + 1, tile.col * 2));
            VecAppend(queue, TilePosition(tile.res + 1, (tile.row * 2) + 1, (tile.col * 2) + 1));
        }
        if (isTargetRes && renderDelay != 0) {
            neededScaling = true;
        }
        if (renderDelay == kRenderDelayFailed || renderDelayMin == kRenderDelayFailed) {
            renderDelayMin = kRenderDelayFailed;
        } else {
            renderDelayMin = std::min(renderDelay, renderDelayMin);
        }
        if (tile.res > 0 && next < len(queue) && tile.res < queue[next].res) {
            VecRemoveAtN(queue, 0, next);
            next = 0;
            VecSort(queue, cmpTilePosition);
        }
    }

    if (AtomicIntGet(&gSaveMemory) > 0 && !neededScaling) {
        if (renderOutOfDateCue) {
            *renderOutOfDateCue = false;
        }
        TilePosition tile(targetRes, (u16)-1, 0);
        rcLogf("RenderCache::Paint: calling FreePage() pageNo: %d\n", pageNo);
        FreePage(dm, pageNo, &tile);
    }

    return renderDelayMin;
}

// how many tiles the cache holds and what they cost, for the -dbg-control
// performance snapshot
i64 RenderCache::CacheBytes(int& nEntriesOut, i64* budgetOut) {
    ScopedRecursiveMutex scope(&cacheAccess);
    if (budgetOut) {
        *budgetOut = CurrentCacheBudget(this);
    }
    nEntriesOut = len(cache);
    return cacheBytes;
}

// --------- render queue debug window (CmdDebugToggleRenderInfo) ---------

extern RenderCache* gRenderCache;

#if !defined(SUMATRA_NG)

struct DebugTextWnd : WindowBase {
    Edit* edit = nullptr;
    PlatformFont* monoFont = nullptr;

    bool Create(Str title, int fontSize);
    void UpdateTheme() override;
    void ApplyDarkMode() override;
    void SetTextContent(Str text);
};

void DebugTextWnd::ApplyDarkMode() {
    DarkModeApplyToWindowAndEraseBg(hwnd);
}

void DebugTextWnd::UpdateTheme() {
    WindowBase::UpdateTheme();
    ReapplyEditFont(edit, monoFont);
}

void DebugTextWnd::SetTextContent(Str text) {
    if (edit) {
        edit->SetText(str::LFToCRLFTemp(text));
    }
}

bool DebugTextWnd::Create(Str title, int fontSize) {
    {
        CreateCustomArgs args;
        translationKey = title;
        args.title = Tr(title);
        args.visible = false;
        args.style = WS_OVERLAPPEDWINDOW;
        CreateCustom(args);
    }
    if (!hwnd) {
        return false;
    }

    Edit::CreateArgs args;
    args.parent = hwnd;
    args.isMultiLine = true;
    args.noWrap = true;
    args.withBorder = true;
    edit = new Edit();
    edit->Create(args);
    SendMessageW(edit->hwnd, EM_SETREADONLY, TRUE, 0);
    SendMessageW(edit->hwnd, EM_SETLIMITTEXT, 0, 0);

    HDC hdc = GetDC(hwnd);
    monoFont = HdcCreateSimpleFont(hdc, StrL("Consolas"), fontSize);
    ReleaseDC(hwnd, hdc);
    if (monoFont) {
        edit->SetFont(monoFont);
    }
    layout = edit;

    int winW = DpiScale(800);
    int winH = DpiScale(500);
    SetWindowPos(hwnd, nullptr, 0, 0, winW, winH, SWP_NOMOVE | SWP_NOZORDER);
    DoLayout();
    UpdateTheme();
    SetIsVisible(true);
    return true;
}

static DebugTextWnd* gRenderInfoWnd = nullptr;
static DebugTextWnd* gCacheInfoWnd = nullptr;

static void TeardownDebugTextWnd(DebugTextWnd** slot, DebugTextWnd* w) {
    if (!slot || !*slot || *slot != w) {
        return;
    }
    *slot = nullptr;
    w->ScheduleDelete();
}

static void CloseDebugTextWnd(DebugTextWnd** slot) {
    if (!slot || !*slot) {
        return;
    }
    DebugTextWnd* w = *slot;
    if (w->hwnd && IsWindow(w->hwnd)) {
        w->Close();
    } else {
        TeardownDebugTextWnd(slot, w);
    }
}

static void OnRenderInfoClose(WindowBase::CloseEvent* ev) {
    TeardownDebugTextWnd(&gRenderInfoWnd, (DebugTextWnd*)ev->e->self);
}

static void OnRenderInfoDestroy(WindowBase::DestroyEvent* ev) {
    TeardownDebugTextWnd(&gRenderInfoWnd, (DebugTextWnd*)ev->e->self);
}

static void TeardownCacheInfoWnd(DebugTextWnd* w) {
    gOnCachedObjectsChanged = nullptr;
    TeardownDebugTextWnd(&gCacheInfoWnd, w);
}

static void OnCacheInfoClose(WindowBase::CloseEvent* ev) {
    TeardownCacheInfoWnd((DebugTextWnd*)ev->e->self);
}

static void OnCacheInfoDestroy(WindowBase::DestroyEvent* ev) {
    TeardownCacheInfoWnd((DebugTextWnd*)ev->e->self);
}

bool IsRenderInfoWindowVisible() {
    return gRenderInfoWnd && gRenderInfoWnd->hwnd && IsWindow(gRenderInfoWnd->hwnd);
}

#else

void UpdateCacheInfo();

bool IsRenderInfoWindowVisible() {
    return IsTextViewWindowVisible(TextViewKind::RenderQueue);
}

bool IsCacheInfoWindowVisible() {
    return IsTextViewWindowVisible(TextViewKind::Cache);
}

void ToggleRenderInfoWindow() {
    if (IsRenderInfoWindowVisible()) {
        CloseTextViewWindow();
        return;
    }
    gOnCachedObjectsChanged = nullptr;
    str::Builder s;
    if (gRenderCache) {
        gRenderCache->SerializeQueueState(s);
    }
    ShowTextInWindow(nullptr, TrN("Render Queue Info"), ToStr(s), nullptr, TextViewKind::RenderQueue);
}

void ToggleCacheInfoWindow() {
    if (IsCacheInfoWindowVisible()) {
        gOnCachedObjectsChanged = nullptr;
        CloseTextViewWindow();
        return;
    }
    str::Builder s;
    SerializeCachedObjects(s);
    ShowTextInWindow(nullptr, TrN("Cache Info"), ToStr(s), nullptr, TextViewKind::Cache);
    gOnCachedObjectsChanged = UpdateCacheInfo;
}

#endif

static void SerializePredictive(str::Builder& s, int originPageNo, int nPred, const int* pred) {
    if (nPred <= 0) {
        return;
    }
    s.Append(fmt("  pred[origin=%d:", originPageNo));
    for (int j = 0; j < nPred; j++) {
        s.Append(fmt(" %d", pred[j]));
    }
    s.Append(StrL("]"));
}

static void SerializeRequest(str::Builder& s, Str label, PageRenderRequest* r, u64 now) {
    int ageMs = (int)(now - r->timestamp);
    s.Append(fmt("%-9s page %3d  zoom %6.2f  rot %3d  tile[res=%d row=%d col=%d]  age %5dms", label, r->pageNo, r->zoom,
                 r->rotation, r->tile.res, r->tile.row, r->tile.col, ageMs));
    if (r->abort) {
        s.Append(StrL("  ABORT"));
    }
    SerializePredictive(s, r->predictiveOriginPageNo, r->nPredictiveRequests, r->predictiveRequests);
    if (r->dm && r->dm->GetEngine()) {
        TempStr name = path::GetBaseNameTemp(r->dm->GetEngine()->FilePath());
        s.Append(fmt("  %s", name));
    }
    s.Append(StrL("\n"));
}

static void SerializeFinished(str::Builder& s, FinishedRequestInfo* r, u64 now) {
    int durMs = (int)(r->finishedAt - r->timestamp);
    int agoMs = (int)(now - r->finishedAt);
    Str label = r->aborted ? StrL("ABORTED") : StrL("DONE");
    s.Append(fmt("%-9s page %3d  zoom %6.2f  rot %3d  tile[res=%d row=%d col=%d]  took %5dms  %6dms ago", label,
                 r->pageNo, r->zoom, r->rotation, r->tile.res, r->tile.row, r->tile.col, durMs, agoMs));
    SerializePredictive(s, r->predictiveOriginPageNo, r->nPredictiveRequests, r->predictiveRequests);
    if (r->fileName[0]) {
        s.Append(fmt("  %s", Str(r->fileName)));
    }
    s.Append(StrL("\n"));
}

// record a just-finished request in finishedHistory (call holding requestAccess)
void RenderCache::RecordFinishedRequest(PageRenderRequest* r) {
    FinishedRequestInfo& fi = finishedHistory[finishedHistoryNext];
    fi.pageNo = r->pageNo;
    fi.zoom = r->zoom;
    fi.rotation = r->rotation;
    fi.tile = r->tile;
    fi.timestamp = r->timestamp;
    fi.finishedAt = GetTickCount64();
    fi.aborted = r->abort;
    fi.predictiveOriginPageNo = r->predictiveOriginPageNo;
    fi.nPredictiveRequests = r->nPredictiveRequests;
    for (int i = 0; i < kMaxPredictiveRequests; i++) {
        fi.predictiveRequests[i] = r->predictiveRequests[i];
    }
    fi.fileName[0] = 0;
    if (r->dm && r->dm->GetEngine()) {
        TempStr name = path::GetBaseNameTemp(r->dm->GetEngine()->FilePath());
        str::BufSet(Str(fi.fileName, dimof(fi.fileName)), name);
    }
    finishedHistoryNext = (finishedHistoryNext + 1) % kFinishedHistorySize;
    if (finishedHistoryCount < kFinishedHistorySize) {
        finishedHistoryCount++;
    }
}

// serialize the queue (in-progress + queued requests) as plain text, one
// line per request, for the render-info debug window
void RenderCache::SerializeQueueState(str::Builder& s) {
    ScopedRecursiveMutex scope(&requestAccess);
    u64 now = GetTickCount64();
    int nInProgress = 0;
    for (int i = 0; i < nRenderThreads; i++) {
        if (curReqs[i]) {
            nInProgress++;
        }
    }
    s.Append(fmt("Render queue: %d rendering, %d queued (%d threads)\n\n", nInProgress, requestCount, nRenderThreads));

    for (int i = 0; i < nRenderThreads; i++) {
        if (curReqs[i]) {
            SerializeRequest(s, StrL("RENDERING"), curReqs[i], now);
        }
    }
    // queued requests are rendered LIFO, so list from top (next to render) down
    for (int i = requestCount - 1; i >= 0; i--) {
        SerializeRequest(s, StrL("QUEUED"), &requests[i], now);
    }

    // recently finished requests, most recently finished first
    if (finishedHistoryCount > 0) {
        s.Append(fmt("\nLast %d finished:\n", finishedHistoryCount));
        int idx = finishedHistoryNext - 1;
        for (int n = 0; n < finishedHistoryCount; n++) {
            if (idx < 0) {
                idx += kFinishedHistorySize;
            }
            SerializeFinished(s, &finishedHistory[idx], now);
            idx--;
        }
    }
}

#if !defined(SUMATRA_NG)

static void SetRenderInfoTextOnUI(Str* s) {
    if (gRenderInfoWnd) {
        gRenderInfoWnd->SetTextContent(*s);
    }
    str::Free(*s);
    delete s;
}

// if the render-info debug window is shown, refresh it with the current
// queue state. Cheap no-op when the window is hidden. Safe to call from
// any thread (and while holding requestAccess).
void RenderCache::UpdateRenderInfo() {
    if (!IsRenderInfoWindowVisible()) {
        return;
    }
    str::Builder s;
    SerializeQueueState(s);
    // marshal to the UI thread: updating the window from a render thread while
    // holding requestAccess could deadlock if the UI thread is blocked on it
    auto* dup = new Str(str::Dup(ToStr(s)));
    auto fn = MkFunc0<Str>(SetRenderInfoTextOnUI, dup);
    uitask::Post(fn, "RenderInfo");
}

static void CreateRenderInfoWindow() {
    auto* wnd = new DebugTextWnd();
    wnd->closeOnEsc = gSettings->escToExit;
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnRenderInfoClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnRenderInfoDestroy);
    if (!wnd->Create(TrN("Render Queue Info"), 12)) {
        delete wnd;
        return;
    }
    gRenderInfoWnd = wnd;
}

// render queue debug window (CmdDebugToggleRenderInfo)
void ToggleRenderInfoWindow() {
    if (gRenderInfoWnd) {
        CloseDebugTextWnd(&gRenderInfoWnd);
        return;
    }
    CreateRenderInfoWindow();
    if (gRenderCache) {
        gRenderCache->UpdateRenderInfo();
    }
}

// --------- cached-objects debug window (CmdDebugToggleCacheInfo) ---------

bool IsCacheInfoWindowVisible() {
    return gCacheInfoWnd && gCacheInfoWnd->hwnd && IsWindow(gCacheInfoWnd->hwnd);
}

static void SetCacheInfoTextOnUI(Str* s) {
    if (gCacheInfoWnd) {
        gCacheInfoWnd->SetTextContent(*s);
    }
    str::Free(*s);
    delete s;
}

void UpdateCacheInfo() {
    if (!IsCacheInfoWindowVisible()) {
        return;
    }
    str::Builder s;
    SerializeCachedObjects(s);
    auto* dup = new Str(str::Dup(ToStr(s)));
    auto fn = MkFunc0<Str>(SetCacheInfoTextOnUI, dup);
    uitask::Post(fn, "CacheInfo");
}

static void CreateCacheInfoWindow() {
    auto* wnd = new DebugTextWnd();
    wnd->closeOnEsc = gSettings->escToExit;
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnCacheInfoClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnCacheInfoDestroy);
    if (!wnd->Create(TrN("Cache Info"), 12)) {
        delete wnd;
        return;
    }
    gCacheInfoWnd = wnd;
    gOnCachedObjectsChanged = UpdateCacheInfo;
}

void ToggleCacheInfoWindow() {
    if (gCacheInfoWnd) {
        CloseDebugTextWnd(&gCacheInfoWnd);
        return;
    }
    CreateCacheInfoWindow();
    UpdateCacheInfo();
}

#else

template <TextViewKind kind>
static void SetDebugTextOnUI(Str* s) {
    // A different text window may have opened since this update was posted.
    if (IsTextViewWindowVisible(kind)) {
        SetTextViewWindowText(*s);
    }
    str::Free(*s);
    delete s;
}

void RenderCache::UpdateRenderInfo() {
    if (!IsRenderInfoWindowVisible()) {
        return;
    }
    str::Builder s;
    SerializeQueueState(s);
    uitask::Post(MkFunc0<Str>(SetDebugTextOnUI<TextViewKind::RenderQueue>, new Str(str::Dup(ToStr(s)))), "RenderInfo");
}

void UpdateCacheInfo() {
    if (!IsCacheInfoWindowVisible()) {
        return;
    }
    str::Builder s;
    SerializeCachedObjects(s);
    uitask::Post(MkFunc0<Str>(SetDebugTextOnUI<TextViewKind::Cache>, new Str(str::Dup(ToStr(s)))), "CacheInfo");
}

#endif
