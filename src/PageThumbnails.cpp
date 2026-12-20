/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"

#include "base/Pixmap.h"
#include "base/Win.h"
#include "base/UITask.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "Commands.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "MainWindow.h"
#include "Theme.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SumatraPDF.h"
#include "PagePosition.h"
#include "PdfTools.h"
#include "Translations.h"
#include "PageThumbnails.h"

constexpr int kThumbnailDx = 120;
constexpr int kThumbnailDy = 170;
constexpr int kThumbnailGap = 16;
constexpr int kThumbnailPadding = 16;
// the sidebar can be as narrow as 150 px: one 120 px column must still fit
constexpr int kThumbnailSidebarPadding = 8;
constexpr int kThumbnailMaxCols = 6;
constexpr int kThumbnailRenderScreens = 1;
constexpr int kThumbnailKeepScreens = 2;
constexpr Color kCurrentPageColor = MkRgb(0, 120, 215);

static Pixmap* const kThumbnailRenderFailed = (Pixmap*)(intptr_t)-1;

struct PageThumbnailsCache {
    Vec<Pixmap*> thumbnails;
    // shown until re-rendered, after the document changed (an annotation)
    Vec<u8> stale;
    PageThumbnailsCtrl* ctrl = nullptr;
    EngineBase* renderEngine = nullptr;
    BgJob job;
    int rotation = 0;
    int thumbDx = 0;
    int thumbDy = 0;
    // render with the document's own engine, so unsaved page edits show;
    // else with a copy loaded from the file, which doesn't compete with the view
    bool liveEngine = false;
    // bumped by Refresh / RefreshPage: a thumbnail rendered before that (in
    // the old colors, of the old page) stays stale and is rendered again
    u32 generation = 0;
};

struct ThumbnailRowsModel : ListBoxModel {
    int rows = 0;

    int ItemsCount() override { return rows; }
    Str Item(int) override { return {}; }
};

struct ThumbnailRenderTask {
    PageThumbnailsCache* cache = nullptr;
    int pageNo = 0;
    Location loc;
    Pixmap* bitmap = nullptr;
    u32 generation = 0;
};

struct ThumbnailRenderWorker {
    PageThumbnailsCache* cache = nullptr;
    EngineBase* sourceEngine = nullptr;
    Vec<int> pages;
    Vec<Location> locs;
    int rotation = 0;
    int thumbDx = 0;
    int thumbDy = 0;
    u32 generation = 0;
};

static void FreeThumbnail(Pixmap* thumbnail) {
    if (thumbnail != kThumbnailRenderFailed) {
        FreePixmap(thumbnail);
    }
}

static Pixmap* ThumbnailToDraw(PageThumbnailsCache* cache, int idx) {
    Pixmap* thumbnail = cache->thumbnails[idx];
    return thumbnail == kThumbnailRenderFailed ? nullptr : thumbnail;
}

static void FreeThumbnailRenderEngine(PageThumbnailsCache* cache) {
    ReportIf(cache->job.IsRunning());
    if (cache->renderEngine) {
        cache->renderEngine->Release();
        cache->renderEngine = nullptr;
    }
}

static void DeleteThumbnailCache(PageThumbnailsCache* cache) {
    for (Pixmap* thumbnail : cache->thumbnails) {
        FreeThumbnail(thumbnail);
    }
    VecReset(cache->thumbnails);
    FreeThumbnailRenderEngine(cache);
    delete cache;
}

// the control is done with the cache; a running worker deletes it when it ends
static void DetachThumbnailCache(PageThumbnailsCache* cache) {
    if (!cache) {
        return;
    }
    cache->ctrl = nullptr;
    if (cache->job.Detach()) {
        DeleteThumbnailCache(cache);
    }
}

// inViewColors: recolored like the view (page colors, Invert Colors, grayscale;
// #6681), else in the document's own colors
Pixmap* RenderPageThumbnail(EngineBase* engine, int pageNo, Location loc, int rotation, int thumbDx, int thumbDy,
                            bool inViewColors) {
    // reflow docs share one mediabox; don't use a flat pageNo that a clone's
    // chapter layout may have already shifted
    int boxPage = loc.IsValid() && engine->isReflowable ? 1 : pageNo;
    RectF pageRect = engine->PageMediabox(boxPage);
    if (pageRect.IsEmpty()) {
        return nullptr;
    }

    pageRect = engine->Transform(pageRect, boxPage, 1.0f, rotation);
    if (pageRect.dx <= 0 || pageRect.dy <= 0) {
        return nullptr;
    }
    float zoom = (float)thumbDx / pageRect.dx;
    pageRect.dy = std::min(pageRect.dy, (float)thumbDy / zoom);
    pageRect = engine->Transform(pageRect, boxPage, 1.0f, rotation, true);
    RenderPageArgs args(pageNo, zoom, rotation, &pageRect, RenderTarget::View);
    args.loc = loc;
    Pixmap* bmp = nullptr;
    if (inViewColors && gRenderCache) {
        bmp = gRenderCache->RenderInViewColors(engine, args);
    } else {
        bmp = engine->RenderPage(args);
    }
    return PixmapToBgr(bmp);
}

static void FinishThumbnailRender(ThumbnailRenderTask* task) {
    PageThumbnailsCache* cache = task->cache;
    int idx = task->pageNo - 1;
    bool isValid = !cache->job.IsDetached() && idx >= 0 && idx < len(cache->thumbnails);
    if (isValid) {
        cache->stale[idx] = task->generation == cache->generation ? 0 : 1;
        if (task->bitmap) {
            FreeThumbnail(cache->thumbnails[idx]);
            cache->thumbnails[idx] = task->bitmap;
            task->bitmap = nullptr;
            if (cache->ctrl && cache->ctrl->active) {
                cache->ctrl->Invalidate();
            }
        } else if (!cache->thumbnails[idx]) {
            cache->thumbnails[idx] = kThumbnailRenderFailed;
        }
    }
    FreePixmap(task->bitmap);
    delete task;
}

static void FinishThumbnailWorker(PageThumbnailsCache* cache) {
    if (cache->job.Finish()) {
        DeleteThumbnailCache(cache);
        return;
    }
    if (!cache->ctrl || !cache->ctrl->active) {
        FreeThumbnailRenderEngine(cache);
        return;
    }
    cache->ctrl->StartRendering();
}

static void RenderAndPostThumbnail(ThumbnailRenderWorker* worker, EngineBase* engine, int pageNo, Location loc) {
    auto* task = new ThumbnailRenderTask;
    task->cache = worker->cache;
    task->pageNo = pageNo;
    task->loc = loc;
    task->generation = worker->generation;
    task->bitmap = RenderPageThumbnail(engine, pageNo, loc, worker->rotation, worker->thumbDx, worker->thumbDy, true);
    uitask::Post(MkFunc0<ThumbnailRenderTask>(FinishThumbnailRender, task));
}

static void RenderThumbnailsInBackground(ThumbnailRenderWorker* worker) {
    PageThumbnailsCache* cache = worker->cache;
    if (worker->sourceEngine) {
        if (cache->liveEngine) {
            // the reference taken for the worker becomes the cache's
            cache->renderEngine = worker->sourceEngine;
        } else {
            cache->renderEngine = worker->sourceEngine->Clone();
            worker->sourceEngine->Release();
        }
        worker->sourceEngine = nullptr;
    }
    EngineBase* engine = cache->renderEngine;
    if (engine) {
        int n = len(worker->pages);
        for (int i = 0; i < n; i++) {
            if (cache->job.IsCanceled()) {
                break;
            }
            Location loc = i < len(worker->locs) ? worker->locs[i] : kInvalidLocation;
            RenderAndPostThumbnail(worker, engine, worker->pages[i], loc);
        }
    }
    uitask::Post(MkFunc0<PageThumbnailsCache>(FinishThumbnailWorker, cache));
    delete worker;
}

// the tab's document, unless the window has moved on to another tab (which
// may have closed this one)
static DisplayModel* CurrentDoc(PageThumbnailsCtrl* c) {
    if (!IsCurrentTab(c->win, c->tab)) {
        return nullptr;
    }
    return c->tab->AsFixed();
}

PageThumbnailsCtrl::PageThumbnailsCtrl(MainWindow* win, PlatformFont* font, int dpi, ThumbnailsHost host) {
    this->host = host;
    this->win = win;
    this->font = font;
    this->dpi = dpi;
    // the palette's edit box keeps the keyboard focus; the sidebar takes it
    SetFlag(vwfFocusable, host == ThumbnailsHost::Sidebar);
    // the sidebar shows a cut-off last row: more pages are below (#6469).
    // The palette spreads whole rows over its height
    wholeRows = host == ThumbnailsHost::Palette;
    SetColor(kColListText, ThemeWindowTextColor());
    SetColor(kColListBg, ThemeWindowControlBackgroundColor());

    rowsModel = new ThumbnailRowsModel();

    onDrawItem = MkMethod1<PageThumbnailsCtrl, DrawItemEvent*, &PageThumbnailsCtrl::DrawRow>(this);
    VirtCtrl::onMouseDown = MkMethod1<PageThumbnailsCtrl, VirtMouseEvent*, &PageThumbnailsCtrl::OnThumbMouseDown>(this);
    VirtCtrl::onMouseUp = MkMethod1<PageThumbnailsCtrl, VirtMouseEvent*, &PageThumbnailsCtrl::OnThumbMouseUp>(this);
    VirtCtrl::onMouseMove = MkMethod1<PageThumbnailsCtrl, VirtMouseEvent*, &PageThumbnailsCtrl::OnThumbMouseMove>(this);
    VirtCtrl::onMouseLeave = MkMethod0<PageThumbnailsCtrl, &PageThumbnailsCtrl::OnThumbMouseLeave>(this);
    VirtCtrl::onMouseWheel =
        MkMethod1<PageThumbnailsCtrl, VirtMouseEvent*, &PageThumbnailsCtrl::OnThumbMouseWheel>(this);
    VirtCtrl::onDoubleClick =
        MkMethod1<PageThumbnailsCtrl, VirtMouseEvent*, &PageThumbnailsCtrl::OnThumbDoubleClick>(this);
    VirtCtrl::onKeyDown = MkMethod1<PageThumbnailsCtrl, VirtKeyEvent*, &PageThumbnailsCtrl::OnThumbKeyDown>(this);

    SetTab(win->CurrentTab());
}

PageThumbnailsCtrl::~PageThumbnailsCtrl() {
    DetachThumbnailCache(cache);
    cache = nullptr;
}

// Windows 11 sidebar: scale thumbnails dynamically to fill the panel width
// instead of staying fixed at 120x170 with empty margins on both sides.
static void CalcWin11SidebarThumbLayout(int widthDx, int dpi, int padX, int scrollbarDx, int gap, int& outCols,
                                        int& outThumbDx, int& outThumbDy) {
    // leave room for the Win11 selection border (5 epx) + focus ring (3 epx)
    int innerMargin = DpiScaleByDpi(dpi, 8);
    int availableDx = std::max(1, widthDx - padX - scrollbarDx - (2 * innerMargin));
    int minColDx = DpiScaleByDpi(dpi, 160);
    int newCols = (availableDx + gap) / (minColDx + gap);
    newCols = ClampI(newCols, 1, kThumbnailMaxCols);
    int minThumbDx = DpiScaleByDpi(dpi, 72);
    int maxThumbDx = DpiScaleByDpi(dpi, 340);
    int newThumbDx = (availableDx - ((newCols - 1) * gap)) / newCols;
    newThumbDx = ClampI(newThumbDx, minThumbDx, maxThumbDx);
    int minThumbDy = DpiScaleByDpi(dpi, 96);
    int newThumbDy = std::max(minThumbDy, MulDiv(newThumbDx, kThumbnailDy, kThumbnailDx));
    outCols = newCols;
    outThumbDx = newThumbDx;
    outThumbDy = newThumbDy;
}

// (Re)start from the tab's document: its pages, the current page and the dpi.
// Rendered thumbnails are dropped; also called after the pages changed
void PageThumbnailsCtrl::SetTab(WindowTab* newTab) {
    tab = newTab;
    thumbDx = DpiScaleByDpi(dpi, kThumbnailDx);
    thumbDy = DpiScaleByDpi(dpi, kThumbnailDy);
    gap = DpiScaleByDpi(dpi, kThumbnailGap);
    rowGap = gap;
    int pad = host == ThumbnailsHost::Sidebar ? kThumbnailSidebarPadding : kThumbnailPadding;
    int scaledPad = DpiScaleByDpi(dpi, pad);
    padding = {scaledPad, scaledPad, scaledPad, scaledPad};
    if (host == ThumbnailsHost::Sidebar && ThemeIsWin11() && bounds.dx > 0) {
        int newCols = cols;
        CalcWin11SidebarThumbLayout(bounds.dx, dpi, padding.left + padding.right, DpiScaleByDpi(dpi, 12), gap, newCols,
                                    thumbDx, thumbDy);
        cols = newCols;
    }
    itemDy = thumbDy + gap;

    dm = tab ? tab->AsFixed() : nullptr;
    pageCount = dm ? dm->PageCount() : 0;
    selectedPage = dm ? ClampI(dm->CurrentPageNo(), 1, std::max(pageCount, 1)) : 1;
    VecClear(ocrPages);
    ocrAnchor = 0;

    rowsModel->rows = (pageCount + cols - 1) / cols;
    SetModel(rowsModel);
    ResetCache();
    EnsureVisible((selectedPage - 1) / cols);
    Invalidate();
    if (active) {
        StartRendering();
    }
}

void PageThumbnailsCtrl::ResetCache() {
    DetachThumbnailCache(cache);
    cache = new PageThumbnailsCache();
    cache->ctrl = this;
    // the palette shows pages the way the view does; the sidebar the way they
    // are, which a view rotation doesn't change
    bool isPalette = host == ThumbnailsHost::Palette;
    cache->rotation = (dm && isPalette) ? dm->GetRotation() : 0;
    cache->liveEngine = !isPalette;
    cache->thumbDx = thumbDx;
    cache->thumbDy = thumbDy;
    VecAppendBlanks(cache->thumbnails, pageCount);
    VecAppendBlanks(cache->stale, pageCount);
}

// the document was re-rendered: so are the thumbnails, the old ones shown meanwhile
void PageThumbnailsCtrl::Refresh() {
    cache->generation++;
    for (int i = 0; i < len(cache->thumbnails); i++) {
        cache->stale[i] = cache->thumbnails[i] ? 1 : 0;
    }
    StartRendering();
}

// one page was re-rendered (e.g. an annotation on it moved)
void PageThumbnailsCtrl::RefreshPage(int pageNo) {
    int idx = pageNo - 1;
    if (idx < 0 || idx >= len(cache->thumbnails)) {
        return;
    }
    cache->generation++;
    cache->stale[idx] = cache->thumbnails[idx] ? 1 : 0;
    StartRendering();
}

static int Win11ThumbTopOff(int dpi) {
    return ThemeIsWin11() ? DpiScaleByDpi(dpi, 8) : 0;
}

void PageThumbnailsCtrl::SetBounds(Rect r) {
    int oldThumbDx = thumbDx;
    int oldThumbDy = thumbDy;
    int newCols = cols;
    if (host == ThumbnailsHost::Sidebar && ThemeIsWin11() && r.dx > 0) {
        CalcWin11SidebarThumbLayout(r.dx, dpi, padding.left + padding.right, DpiScaleByDpi(dpi, 12), gap, newCols,
                                    thumbDx, thumbDy);
    } else {
        thumbDx = DpiScaleByDpi(dpi, kThumbnailDx);
        thumbDy = DpiScaleByDpi(dpi, kThumbnailDy);
        int reservedScrollbarDx = DpiScaleByDpi(dpi, 10);
        int availableDx = r.dx - padding.left - padding.right - reservedScrollbarDx;
        newCols = (availableDx + gap) / (thumbDx + gap);
        newCols = ClampI(newCols, 1, kThumbnailMaxCols);
    }
    bool sizeChanged = thumbDx != oldThumbDx || thumbDy != oldThumbDy;
    if (newCols != cols) {
        cols = newCols;
        rowsModel->rows = (pageCount + cols - 1) / cols;
        SetModel(rowsModel);
    }

    // the palette spreads the rows over its height; the sidebar scrolls
    rowGap = std::max(gap, 2 * Win11ThumbTopOff(dpi));
    int visibleRows = std::max(1, (r.dy - gap) / (thumbDy + gap));
    visibleRows = std::min(visibleRows, rowsModel->rows);
    if (host == ThumbnailsHost::Palette && visibleRows > 0) {
        int freeDy = r.dy - (visibleRows * thumbDy);
        rowGap = std::max(gap, freeDy / (visibleRows + 1));
    }
    // headroom inside itemRect so row 0's win11 selection border and focus ring aren't clipped
    int topOff = Win11ThumbTopOff(dpi);
    itemDy = thumbDy + rowGap;
    padding.top = std::max(0, rowGap - topOff);
    padding.bottom = 0;

    VirtListBox::SetBounds(r);
    EnsureVisible((selectedPage - 1) / cols);
    if (sizeChanged) {
        Invalidate();
    }
    if (cache && host == ThumbnailsHost::Sidebar) {
        int threshold = ThemeIsWin11() ? DpiScaleByDpi(dpi, 4) : 1;
        if (std::abs(cache->thumbDx - thumbDx) >= threshold || std::abs(cache->thumbDy - thumbDy) >= threshold) {
            cache->thumbDx = thumbDx;
            cache->thumbDy = thumbDy;
            if (cache->job.IsRunning()) {
                cache->job.Cancel();
            }
            if (active) {
                Refresh();
            } else {
                cache->generation++;
                for (int i = 0; i < len(cache->thumbnails); i++) {
                    cache->stale[i] = cache->thumbnails[i] ? 1 : 0;
                }
            }
            return;
        }
    }
    if (active) {
        StartRendering();
    }
}

// the thumbnail of pageNo in window coords; empty when its row isn't visible
Rect PageThumbnailsCtrl::PageRect(int pageNo) {
    if (pageNo < 1 || pageNo > pageCount) {
        return {};
    }
    Rect rowRect = ItemRect((pageNo - 1) / cols);
    if (rowRect.IsEmpty()) {
        return {};
    }
    int gridDx = (cols * thumbDx) + ((cols - 1) * gap);
    int left = rowRect.x + std::max(0, (rowRect.dx - gridDx) / 2);
    int col = (pageNo - 1) % cols;
    int topOff = Win11ThumbTopOff(dpi);
    return {left + (col * (thumbDx + gap)), rowRect.y + topOff, thumbDx, thumbDy};
}

// windows 11 thumbnail selection: 2px accent border + 2px gap + subtle hover fill
constexpr int kWin11ThumbItemInset = 5;
constexpr int kWin11ThumbItemRadius = 4;
constexpr int kWin11ThumbSelDx = 2;

static void PaintWin11ThumbItem(PageThumbnailsCtrl* c, Gfx* gfx, Rect pageRect, bool selected, bool hover) {
    int dpi = c->dpi;
    Color bg = c->GetColor(kColListBg);
    Rect item = pageRect;
    int inset = DpiScaleByDpi(dpi, kWin11ThumbItemInset);
    item.Inflate(inset, inset);
    int radius = DpiScaleByDpi(dpi, kWin11ThumbItemRadius);
    if (selected) {
        Color accent = hover ? BlendOver(ThemeHotEdgeColor(), bg, 0xe6) : ThemeHotEdgeColor();
        gfx->FillRoundedRect(item, radius, accent);
        int selDx = DpiScaleByDpi(dpi, kWin11ThumbSelDx);
        Rect gap = item;
        gap.Inflate(-selDx, -selDx);
        gfx->FillRoundedRect(gap, std::max(1, radius - selDx), bg);
        // only once the keys moved the selection: draw outside the accent border
        if (c->HasFlag(vwfFocused) && c->showFocusRing && c->ringFromKeys) {
            int ringGap = DpiScaleByDpi(dpi, 3);
            Rect focusRc = item;
            focusRc.Inflate(ringGap, ringGap);
            GfxPaintWinUIFocusRing(gfx, focusRc, radius + ringGap, IsLightColor(bg), dpi);
        }
        return;
    }
    if (hover) {
        gfx->FillRoundedRect(item, radius, Win11ListHoverColor(bg));
    }
}

void PageThumbnailsCtrl::DrawRow(DrawItemEvent* ev) {
    int gridDx = (cols * thumbDx) + ((cols - 1) * gap);
    int left = ev->itemRect.x + std::max(0, (ev->itemRect.dx - gridDx) / 2);
    int topOff = Win11ThumbTopOff(dpi);
    int firstPage = (ev->itemIndex * cols) + 1;
    int lastPage = std::min(pageCount, firstPage + cols - 1);
    DisplayModel* dm = CurrentDoc(this);
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    bool chapters = ShowChapterUi(dm);
    for (int pageNo = firstPage; pageNo <= lastPage; pageNo++) {
        int col = pageNo - firstPage;
        int x = left + (col * (thumbDx + gap));
        Rect pageRect{x, ev->itemRect.y + topOff, thumbDx, thumbDy};
        bool isCurrent = len(ocrPages) ? VecContains(ocrPages, pageNo) : pageNo == selectedPage;
        if (ThemeIsWin11()) {
            PaintWin11ThumbItem(this, ev->gfx, pageRect, isCurrent, pageNo == hoverPage);
        }
        ev->gfx->FillRect(pageRect, kColWhite);

        Pixmap* thumbnail = ThumbnailToDraw(cache, pageNo - 1);
        if (thumbnail) {
            int drawDx = thumbnail->width;
            int drawDy = thumbnail->height;
            if (ThemeIsWin11() && host == ThumbnailsHost::Sidebar && drawDx > 0 && drawDy > 0) {
                // Scale proportionally while the background render catches up to a panel resize
                float scale = std::min((float)thumbDx / (float)drawDx, (float)thumbDy / (float)drawDy);
                drawDx = std::max(1, (int)(((float)drawDx * scale) + 0.5f));
                drawDy = std::max(1, (int)(((float)drawDy * scale) + 0.5f));
            } else {
                drawDx = std::min(drawDx, thumbDx);
                drawDy = std::min(drawDy, thumbDy);
            }
            Rect target{x + ((thumbDx - drawDx) / 2), pageRect.y + ((thumbDy - drawDy) / 2), drawDx, drawDy};
            ev->gfx->DrawPixmap(thumbnail, target);
        }

        if (isCurrent && !ThemeIsWin11()) {
            ev->gfx->DrawRect(pageRect, kCurrentPageColor, 3);
        }

        TempStr label = fmt("%d", pageNo);
        if (chapters) {
            Location loc = engine->LocationFromPageNo(pageNo);
            if (loc.IsValid()) {
                label = fmt("%d / %d", loc.chapter, loc.page);
            }
        }
        Size ts = ev->gfx->MeasureText(label, font);
        int padX = DpiScaleByDpi(dpi, 6);
        int padY = DpiScaleByDpi(dpi, 2);
        int inset = DpiScaleByDpi(dpi, 4);
        int boxDx = std::min(ts.dx + (padX * 2), pageRect.dx - (inset * 2));
        int boxDy = ts.dy + (padY * 2);
        int boxX = pageRect.x + ((pageRect.dx - boxDx) / 2);
        int boxY = pageRect.y + pageRect.dy - boxDy - inset;
        if (boxY < pageRect.y + inset) {
            boxY = pageRect.y + inset;
        }
        Rect box{boxX, boxY, boxDx, boxDy};
        // a pill: half the height rounds the short sides into semicircles
        if (ThemeIsWin11()) {
            Color pillBg = Win11FlyoutBgColor();
            ev->gfx->FillRoundedRect(box, boxDy / 2, pillBg, Win11CardStrokeColor(pillBg));
        } else {
            ev->gfx->FillRoundedRect(box, boxDy / 2, ThemeWindowBackgroundColor());
        }
        ev->gfx->DrawText(label, box, gfxTextCenter | gfxTextVCenter, font, ThemeWindowTextColor());
    }
}

int PageThumbnailsCtrl::PageAtPoint(Point pt) {
    int row = ItemFromPoint(pt);
    if (row < 0) {
        return -1;
    }
    Rect rowRect = ItemRect(row);
    if (rowRect.IsEmpty()) {
        return -1;
    }
    Point origin = OriginInWindow();
    rowRect.Offset(-origin.x, -origin.y);
    int gridDx = (cols * thumbDx) + ((cols - 1) * gap);
    int left = rowRect.x + std::max(0, (rowRect.dx - gridDx) / 2);
    int topOff = Win11ThumbTopOff(dpi);
    int hitInset = ThemeIsWin11() ? DpiScaleByDpi(dpi, kWin11ThumbItemInset) : 0;
    int pageY = rowRect.y + topOff;
    if (pt.x < left - hitInset || pt.y < pageY - hitInset || pt.y >= pageY + thumbDy + hitInset) {
        return -1;
    }
    int col = (pt.x - left + hitInset) / (thumbDx + gap);
    if (col < 0 || col >= cols) {
        return -1;
    }
    int cellX = left + (col * (thumbDx + gap));
    if (pt.x < cellX - hitInset || pt.x >= cellX + thumbDx + hitInset) {
        return -1;
    }
    int pageNo = (row * cols) + col + 1;
    return pageNo <= pageCount ? pageNo : -1;
}

void PageThumbnailsCtrl::SelectPage(int pageNo) {
    if (pageCount <= 0) {
        return;
    }
    pageNo = ClampI(pageNo, 1, pageCount);
    if (pageNo == selectedPage) {
        return;
    }
    selectedPage = pageNo;
    EnsureVisible((selectedPage - 1) / cols);
    Invalidate();
    StartRendering();
}

// the document's current page changed: the sidebar follows it
void PageThumbnailsCtrl::SetCurrentPage(int pageNo) {
    if (pageCount <= 0 || pageNo == selectedPage) {
        return;
    }
    SelectPage(pageNo);
}

void PageThumbnailsCtrl::OpenSelectedPage() {
    DisplayModel* dm = CurrentDoc(this);
    if (!dm) {
        return;
    }
    // Facing and book view report the row's first page, which clears this highlight.
    int pageNo = selectedPage;
    dm->GoToPage(pageNo, 0, true);
    SelectPage(pageNo);
    onPageOpened.Call();
}

// The dotted ring is for the keyboard, as in win32: a click that gave the
// sidebar the focus hides it, the keys bring it back (issue #6469)
void PageThumbnailsCtrl::ShowFocusRing(bool show, bool byKeys) {
    bool fromKeys = show && byKeys;
    if (ringFromKeys != fromKeys) {
        ringFromKeys = fromKeys;
        if (ThemeIsWin11()) {
            Invalidate();
        }
    }
    if (host != ThumbnailsHost::Sidebar || showFocusRing == show) {
        return;
    }
    showFocusRing = show;
    Invalidate();
}

void PageThumbnailsCtrl::OnThumbMouseDown(VirtMouseEvent* ev) {
    ShowFocusRing(false, false);
    int pageNo = PageAtPoint(ev->pt);
    if (pageNo > 0 && host == ThumbnailsHost::Palette) {
        SelectPage(pageNo);
        ev->didHandle = true;
        return;
    }
    if (pageNo > 0 && ev->button == 0) {
        if ((ev->isCtrl || ev->isShift) && CanRecognizePages(tab)) {
            if (!len(ocrPages)) {
                ocrAnchor = selectedPage;
                VecAppend(ocrPages, selectedPage);
            }
            SelectOcrThumbnail(ocrPages, ocrAnchor, pageNo, ev->isShift, ev->isCtrl);
            Invalidate();
            ev->didHandle = true;
            return;
        }
        VecClear(ocrPages);
        ocrAnchor = pageNo;
        Invalidate();
        SelectPage(pageNo);
        OpenSelectedPage();
        ev->didHandle = true;
        return;
    }
    if (pageNo > 0) {
        ev->didHandle = true;
        return;
    }
    int oldScrollY = scrollY;
    VirtListBox::OnMouseDown(ev);
    if (scrollY != oldScrollY) {
        StartRendering();
    }
}

void PageThumbnailsCtrl::OnThumbMouseUp(VirtMouseEvent* ev) {
    VirtListBox::OnMouseUp(ev);
    if (host != ThumbnailsHost::Sidebar || ev->button != 1 || !CanRecognizePages(tab)) {
        return;
    }
    int page = PageAtPoint(ev->pt);
    if (page < 1) {
        return;
    }
    Vec<int> pages;
    if (VecContains(ocrPages, page)) {
        pages = ocrPages;
    } else {
        VecAppend(pages, page);
    }
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    AppendMenuW(menu, MF_STRING, CmdRecognizeTextRange, CWStrTemp(Tr("Recognize Text on Selected Pages")));
    AppendMenuW(menu, MF_STRING, CmdRedoPageOcr, CWStrTemp(Tr("Redo OCR on Selected Pages")));
    POINT screen{ev->ptWindow.x, ev->ptWindow.y};
    HWND hwnd = GetHwnd();
    ClientToScreen(hwnd, &screen);
    auto* owner = win;
    auto* source = dm;
    HWND menuOwner = (owner && owner->hwndFrame) ? owner->hwndFrame : hwnd;
    int action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, menuOwner, nullptr);
    DestroyMenu(menu);
    if (action && IsMainWindowValid(owner) && owner->AsFixed() == source) {
        auto mode = action == CmdRedoPageOcr ? OcrPageMode::Redo : OcrPageMode::Add;
        RecognizeTextOnPages(owner, pages, {}, mode);
    }
}

void PageThumbnailsCtrl::OnThumbMouseMove(VirtMouseEvent* ev) {
    int oldScrollY = scrollY;
    VirtListBox::OnMouseMove(ev);
    if (scrollY != oldScrollY) {
        StartRendering();
    }
    if (ev->didHandle) {
        return;
    }
    if (host != ThumbnailsHost::Palette) {
        // Windows 11: the page under the mouse gets WinUI's hover fill
        int hover = ThemeIsWin11() ? PageAtPoint(ev->pt) : -1;
        if (hover != hoverPage) {
            hoverPage = hover;
            Invalidate();
        }
        return;
    }
    int pageNo = PageAtPoint(ev->pt);
    if (pageNo > 0) {
        SelectPage(pageNo);
        ev->didHandle = true;
    }
}

void PageThumbnailsCtrl::OnThumbMouseLeave() {
    // only the Windows 11 look paints the hovered page
    if (hoverPage != -1) {
        hoverPage = -1;
        if (ThemeIsWin11()) {
            Invalidate();
        }
    }
}

// Scrolls in proportion to the delta, 3 thumbnails a notch, so a touchpad's
// small deltas scroll too. The wheel is ours even at the list's ends: unhandled,
// it would scroll the document
void PageThumbnailsCtrl::OnThumbMouseWheel(VirtMouseEvent* ev) {
    ev->didHandle = true;
    int dy = -(ev->wheelDelta * 3 * GetItemHeight()) / WHEEL_DELTA;
    if (ScrollBy(dy)) {
        StartRendering();
    }
}

void PageThumbnailsCtrl::OnThumbDoubleClick(VirtMouseEvent* ev) {
    int pageNo = PageAtPoint(ev->pt);
    if (pageNo <= 0) {
        return;
    }
    ev->didHandle = true;
    if (host == ThumbnailsHost::Sidebar) {
        return;
    }
    SelectPage(pageNo);
    OpenSelectedPage();
}

// the page a navigation key moves to, 0 for other keys
static int PageForKey(PageThumbnailsCtrl* c, int vkey) {
    int pageNo = c->selectedPage;
    int pageStep = std::max(1, c->UsableDy() / c->itemDy) * c->cols;
    switch (vkey) {
        case VK_LEFT:
            pageNo--;
            break;
        case VK_RIGHT:
            pageNo++;
            break;
        case VK_UP:
            pageNo -= c->cols;
            break;
        case VK_DOWN:
            pageNo += c->cols;
            break;
        case VK_PRIOR:
            pageNo -= pageStep;
            break;
        case VK_NEXT:
            pageNo += pageStep;
            break;
        case VK_HOME:
            pageNo = 1;
            break;
        case VK_END:
            pageNo = c->pageCount;
            break;
        default:
            return 0;
    }
    return ClampI(pageNo, 1, c->pageCount);
}

void PageThumbnailsCtrl::HandleKey(int vkey) {
    if (pageCount <= 0) {
        return;
    }
    if (vkey == VK_RETURN) {
        OpenSelectedPage();
        return;
    }
    int pageNo = PageForKey(this, vkey);
    if (pageNo > 0) {
        SelectPage(pageNo);
    }
}

// sidebar: Up / Down go to a page. The sidebar sends every other key to the canvas
void PageThumbnailsCtrl::OnThumbKeyDown(VirtKeyEvent* ev) {
    if (host == ThumbnailsHost::Palette || pageCount <= 0) {
        return;
    }
    if (ev->vkey != VK_UP && ev->vkey != VK_DOWN) {
        return;
    }
    ShowFocusRing(true, true);
    int pageNo = PageForKey(this, ev->vkey);
    SelectPage(pageNo);
    OpenSelectedPage();
    ev->didHandle = true;
}

void PageThumbnailsCtrl::Activate() {
    if (active) {
        return;
    }
    active = true;
    cache->job.ClearCancel();
    EnsureVisible((selectedPage - 1) / cols);
    StartRendering();
    Invalidate();
}

void PageThumbnailsCtrl::Deactivate() {
    if (!active) {
        return;
    }
    active = false;
    cache->job.Cancel();
    if (!cache->job.IsRunning()) {
        FreeThumbnailRenderEngine(cache);
    }
}

int PageThumbnailsCtrl::RenderedCount() const {
    int n = 0;
    for (Pixmap* thumbnail : cache->thumbnails) {
        if (thumbnail && thumbnail != kThumbnailRenderFailed) {
            n++;
        }
    }
    return n;
}

void PageThumbnailsCtrl::StartRendering() {
    if (!active || cache->job.IsRunning() || pageCount <= 0) {
        return;
    }
    DisplayModel* dm = CurrentDoc(this);
    if (!dm || dm->PageCount() != pageCount) {
        return;
    }
    if (host == ThumbnailsHost::Palette && dm->GetRotation() != cache->rotation) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine) {
        return;
    }

    // rows cut by the top and bottom edges count as visible
    int firstRow = scrollY / itemDy;
    int lastRow = (scrollY + std::max(1, UsableDy()) - 1) / itemDy;
    int visibleRows = lastRow - firstRow + 1;
    int firstVisible = (firstRow * cols) + 1;
    int perScreen = std::max(1, visibleRows * cols);
    int lastVisible = std::min(pageCount, firstVisible + perScreen - 1);
    int firstPage = std::max(1, firstVisible - (kThumbnailRenderScreens * perScreen));
    int lastPage = std::min(pageCount, lastVisible + (kThumbnailRenderScreens * perScreen));

    int keepFirst = std::max(1, firstPage - (kThumbnailKeepScreens * perScreen));
    int keepLast = std::min(pageCount, lastPage + (kThumbnailKeepScreens * perScreen));
    for (int idx = 0; idx < len(cache->thumbnails); idx++) {
        int pageNo = idx + 1;
        if (cache->thumbnails[idx] && (pageNo < keepFirst || pageNo > keepLast)) {
            FreeThumbnail(cache->thumbnails[idx]);
            cache->thumbnails[idx] = nullptr;
            cache->stale[idx] = 0;
        }
    }

    auto* worker = new ThumbnailRenderWorker;
    auto queuePage = [&](int pageNo) {
        if (cache->thumbnails[pageNo - 1] && !cache->stale[pageNo - 1]) {
            return;
        }
        VecAppend(worker->pages, pageNo);
        VecAppend(worker->locs, engine->LocationFromPageNo(pageNo));
    };
    for (int pageNo = firstVisible; pageNo <= lastVisible; pageNo++) {
        queuePage(pageNo);
    }
    for (int pageNo = firstPage; pageNo < firstVisible; pageNo++) {
        queuePage(pageNo);
    }
    for (int pageNo = lastVisible + 1; pageNo <= lastPage; pageNo++) {
        queuePage(pageNo);
    }
    if (len(worker->pages) == 0) {
        delete worker;
        return;
    }

    worker->cache = cache;
    worker->rotation = cache->rotation;
    worker->thumbDx = cache->thumbDx;
    worker->thumbDy = cache->thumbDy;
    worker->generation = cache->generation;
    if (!cache->renderEngine) {
        worker->sourceEngine = engine;
        engine->AddRef();
    }
    cache->job.Start();
    RunAsync(MkFunc0<ThumbnailRenderWorker>(RenderThumbnailsInBackground, worker), StrL("PageThumbnailsRender"));
}
