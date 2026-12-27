/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig draws the sidebar with two child windows (CreateToc / CreateFavorites),
// each holding a VirtText header with a close button, an Edit and a win32
// TreeView it custom-draws. Here both panes are gpui elements over the same
// models: the bookmarks pane walks the document's TocItem tree (expansion lives
// on the items, as in orig) and the favorites pane walks the FavTreeModel that
// Favorites.cpp builds. Rows are virtualized against the pane's measured height.

#include "gui/GpuiBridge.h"
#include "VirtKeys.h"
#include "base/Pixmap.h"
#include "base/UITask.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "Theme.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "FileHistory.h"
#include "Commands.h"
#include "Translations.h"
#include "Menu.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "PdfTools.h"
#include "Favorites.h"
#include "TableOfContents.h"
#include "TableOfContentsCommon.h"
#include "gui/AppShell.h"
#include "gui/DocCanvas.h"
#include "FilterHighlightDraw.h"
#include "gui/DialogWidgets.h"
#include "gui/Sidebar.h"
#include "SvgIcons.h"
#include "SignatureUICommon.h"
#include "SignatureUI.h"

#include "SumatraLog.h"

// orig's tree rows are one text line high; the indent is a tree-view level
// measured on orig's Explorer-themed tree view at 100% (Windows 11): 18 px
// rows, 19 px a level, the label 25 px in, the glyph a chevron in the text
// color centered 12 px in
constexpr float kDefaultRowDy = 18;
constexpr float kIndentDx = 19;
constexpr float kChevronDx = 19;
constexpr float kRowPadL = 4;
constexpr float kDefaultTreeFontPx = 12;
constexpr float kPaneHeaderDy = 24;
// orig's GetAppTreeFont: TreeFontSize, else UIFontSize; the rows grow with it
static float TreeFontPx() {
    return AppTreeFontPx(kDefaultTreeFontPx);
}

static float TreeRowDy() {
    return std::max(kDefaultRowDy, ceilf(TreeFontPx() * kDefaultRowDy / kDefaultTreeFontPx));
}

// gpui XSmall icon button at 96 DPI (1.25rem) and Small input font
constexpr int kSidebarIconPx = 20;
constexpr int kSidebarFilterFontPx = 14;
constexpr int kThumbDx = 120;
constexpr int kThumbDy = 170;
constexpr int kThumbGap = 16;
constexpr int kThumbMaxCols = 6;

struct SidebarThumb {
    Pixmap* bitmap = nullptr;
    gp::RenderImage* img = nullptr;
    bool failed = false;
};

struct SidebarThumbCache {
    Vec<SidebarThumb> thumbs;
    EngineBase* renderEngine = nullptr;
    DisplayModel* owner = nullptr;
    MainWindow* win = nullptr;
    BgJob job;
    int rotation = 0;
};

// one visible row of a tree
struct TocRow {
    TocItem* item;
    int depth;
    // TocWrapText: where the row is in the list and how tall
    float top = 0;
    float dy = TreeRowDy();
};

// what the ToC rows' heights depend on, besides the rows themselves
struct TocLayoutKey {
    int itemsFreedGen = -1;
    DocController* ctrl = nullptr;
    float viewDx = -1;
    bool wrap = false;
    bool pageNumbers = false;
};

struct FavRow {
    FavTreeItem* item;
    int depth;
};

struct SidebarView;

struct SidebarUI {
    // ng: one view entity per window, so a second window's listeners dispatch
    // into its own sidebar state (step 10b)
    gp::Entity<SidebarView> view;
    gpui::InputState* tocFilter = nullptr;
    gpui::InputState* favFilter = nullptr;
    // per panel: top, middle, bottom
    gp::FocusHandle tocFocus;
    gp::FocusHandle midFocus;
    gp::FocusHandle favFocus;
    float tocScrollY = 0;
    u64 tocDragScrollTick = 0;
    float favScrollY = 0;
    // measured last frame; the row virtualization needs a viewport height
    gpui::Bounds tocView{};
    gpui::Bounds favView{};
    gpui::Bounds thumbView{};
    // one entry per page; only the cells built this frame have a size
    Vec<gpui::Bounds> thumbBounds;
    float thumbScrollY = 0;
    int thumbRevealPage = 0;
    int thumbSelectedPage = 0;
    Vec<int> thumbOcrPages;
    int thumbOcrAnchor = 0;
    DisplayModel* thumbOcrDoc = nullptr;
    bool thumbSelectionPinned = false;
    // view icons, Bookmarks / Thumbnails / Favorites / Signatures / Layers, for each panel
    gpui::Bounds viewIconBounds[3][5]{};
    gpui::Bounds locateBounds{};
    // pixel sizes at the current frame DPI (96 DPI keeps the constants above)
    int viewIconPx = kSidebarIconPx;
    int filterFontPx = kSidebarFilterFontPx;
    SidebarThumbCache* thumbCache = nullptr;

    TocItem* tocSel = nullptr;
    TocItem* tocRightClick = nullptr;
    TocItem* tocReveal = nullptr;
    bool tocRtl = false;
    Vec<TocRow> tocRows;
    // this frame's flattened rows, laid out only when they or the key changed
    Vec<TocRow> tocRowsNext;
    TocLayoutKey tocLayoutKey;
    float tocListDy = 0;
    MenuModel* tocMenu = nullptr;
    TocItem* tocMenuFor = nullptr;
    bool tocMenuValid = false;

    FavTreeModel* favModel = nullptr;
    FavTreeItem* favSel = nullptr;
    FavTreeItem* favRightClick = nullptr;
    Vec<FavRow> favRows;
    MenuModel* favMenu = nullptr;
    FavTreeItem* favMenuFor = nullptr;
    bool favMenuValid = false;
    bool favWantFocus = false;
    gp::Entity<gp::PopupMenuState> tocPopup;
    gp::Entity<gp::PopupMenuState> favPopup;
    // a right press landed on a row; the pane's own handler for the same press
    // runs after the row's and clears the target when it did not
    bool rdownOnRow = false;

    // the native tree's incremental search: what was typed and when
    char typeAhead[64]{};
    int typeAheadLen = 0;
    double typeAheadTime = 0;

    // the Layers pane: the engine's layer rows, re-read when the engine
    // changes or a layer was toggled
    Vec<PdfLayerRow*> layerRows;
    EngineBase* layersFor = nullptr;
    bool layersStale = true;
    int layerSel = -1;
    float layersScrollY = 0;

    // the Signatures pane: the selected row of the current tab's signatures
    WindowTab* sigFor = nullptr;
    int sigSel = -1;
    float sigScrollY = 0;
    // the pane isn't in the tree until the next frame: focus it then
    bool sigWantFocus = false;
};

struct SidebarView {
    MainWindow* win = nullptr;

    static void OnTocRowClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t rowIdx);
    static void OnTocRowDown(SidebarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t rowIdx);
    static void OnBookmarkDrag(SidebarView*, gp::Ctx*, const gp::DragMoveEvent*);
    static void OnBookmarkDrop(SidebarView*, gp::Ctx*, const gp::DropEvent*, int64_t);
    static void OnTocScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnTocFilter(SidebarView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnFilterKey(SidebarView* self, gp::Ctx* cx, const gp::KeyEvent* ev);
    static void OnTreeDown(SidebarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t isToc);
    static void OnTreeUp(SidebarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev, int64_t isToc);
    static void OnTocRowHover(SidebarView* self, gp::Ctx* cx, const gp::HoverEvent* ev, int64_t rowIdx);
    static void OnFavRowHover(SidebarView* self, gp::Ctx* cx, const gp::HoverEvent* ev, int64_t rowIdx);
    static void OnTocClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnTocLocate(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnTocAction(SidebarView* self, gp::Ctx* cx, const gp::ActionEvent* ev);

    static void OnFavRowClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t rowIdx);
    static void OnFavRowDown(SidebarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t rowIdx);
    static void OnFavScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnFavFilter(SidebarView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnFavClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnFavAction(SidebarView* self, gp::Ctx* cx, const gp::ActionEvent* ev);
    static void OnFavSplitter(SidebarView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev);
    static void OnFavSplitterDone(SidebarView* self, gp::Ctx* cx, const gp::MouseUpEvent*);
    static void OnMiddleSplitter(SidebarView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev);
    static void OnThumbClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t pageNo);
    static void OnThumbOcr(SidebarView* self, gp::Ctx* cx, const gp::ActionEvent*);
    static void OnThumbScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnThumbClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnPanelView(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t arg);
    static void OnLayerClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t row);
    static void OnLayersScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnLayersClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnSigRowClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t row);
    static void OnSigScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnSigClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*);
};

// one action per pane, carrying the context-menu command id
static uint32_t ActTocMenu() {
    static uint32_t id = gp::ActionOf(GStrL("sumatra::TocMenu"));
    return id;
}

static uint32_t ActFavMenu() {
    static uint32_t id = gp::ActionOf(GStrL("sumatra::FavMenu"));
    return id;
}

// --- state ------------------------------------------------------------------

static SidebarUI* Ui(MainWindow* win);
static gp::App* WinApp(MainWindow* win);
static gp::InputState* EnsureInput(MainWindow* win, gpui::InputState** slot, Str placeholder);

static void EnsureView(MainWindow* win, gp::Ctx* cx) {
    SidebarUI* ui = Ui(win);
    if (!ui->view.IsValid()) {
        ui->view = gp::EntityNewState<SidebarView>(cx->app);
        ui->tocFocus = gp::FocusHandleNew(cx);
        ui->midFocus = gp::FocusHandleNew(cx);
        ui->favFocus = gp::FocusHandleNew(cx);
    }
    auto* view = (SidebarView*)gp::EntityGet(cx->app, ui->view.id);
    view->win = win;
}

static SidebarUI* Ui(MainWindow* win) {
    if (!win->sidebar) {
        win->sidebar = new SidebarUI();
    }
    return win->sidebar;
}

void SidebarApplyDpi(MainWindow* win) {
    if (!win) {
        return;
    }
    SidebarUI* ui = Ui(win);
    ui->viewIconPx = AppShellDpiPx(win, kSidebarIconPx);
    // orig gives the filter the app font, so UIFontSize resizes it
    ui->filterFontPx = AppShellDpiPx(win, (int)AppUiFontPx(kSidebarFilterFontPx));
    if (WinApp(win)) {
        EnsureInput(win, &ui->tocFilter, Tr("Search Bookmarks"));
    }
}

int SidebarIconDy(MainWindow* win) {
    if (!win) {
        return 0;
    }
    SidebarApplyDpi(win);
    return win->sidebar->viewIconPx;
}

int SidebarFilterFont(MainWindow* win) {
    if (!win) {
        return 0;
    }
    SidebarApplyDpi(win);
    return win->sidebar->filterFontPx;
}

static gp::App* WinApp(MainWindow* win) {
    return win && win->gpuiWin ? win->gpuiWin->app : nullptr;
}

static gp::InputState* EnsureInput(MainWindow* win, gpui::InputState** slot, Str placeholder) {
    if (*slot) {
        return *slot;
    }
    auto* s = new gp::InputState();
    s->focus = gp::FocusHandleNew(WinApp(win));
    gp::InputSetPlaceholder(s, ToGpui(placeholder));
    *slot = s;
    return s;
}

static void DeleteThumbCache(SidebarThumbCache* cache) {
    for (SidebarThumb& thumb : cache->thumbs) {
        FreePixmap(thumb.bitmap);
        if (thumb.img) {
            gp::RenderImageRelease(thumb.img);
        }
    }
    VecReset(cache->thumbs);
    if (cache->renderEngine) {
        cache->renderEngine->Release();
    }
    delete cache;
}

static void DetachThumbCache(SidebarUI* ui) {
    SidebarThumbCache* cache = ui->thumbCache;
    ui->thumbCache = nullptr;
    if (!cache) {
        return;
    }
    if (cache->job.Detach()) {
        DeleteThumbCache(cache);
    }
}

bool SidebarLanguageMatches(MainWindow* win) {
    SidebarUI* ui = win->sidebar;
    if (!ui) {
        return true;
    }
    return (!ui->tocFilter || str::Eq(FromGpui(ui->tocFilter->placeholder), Tr("Search Bookmarks"))) &&
           (!ui->favFilter || str::Eq(FromGpui(ui->favFilter->placeholder), Tr("Search Favorites")));
}

void SidebarLanguageChanged(MainWindow* win) {
    SidebarUI* ui = win->sidebar;
    if (ui && ui->tocFilter) {
        gp::InputSetPlaceholder(ui->tocFilter, ToGpui(Tr("Search Bookmarks")));
    }
    if (ui && ui->favFilter) {
        gp::InputSetPlaceholder(ui->favFilter, ToGpui(Tr("Search Favorites")));
    }
}

void SidebarDelete(MainWindow* win) {
    SidebarUI* ui = win->sidebar;
    if (!ui) {
        return;
    }
    delete ui->tocFilter;
    delete ui->favFilter;
    delete ui->favModel;
    DeleteMenuModel(ui->tocMenu);
    DeleteMenuModel(ui->favMenu);
    DetachThumbCache(ui);
    VecReset(ui->tocRows);
    VecReset(ui->tocRowsNext);
    VecReset(ui->favRows);
    DeleteVecMembers(ui->layerRows);
    VecReset(ui->layerRows);
    delete ui;
    win->sidebar = nullptr;
}

void SidebarSetTocSelection(MainWindow* win, TocItem* item) {
    SidebarUI* ui = Ui(win);
    if (ui->tocSel == item) {
        return;
    }
    ui->tocSel = item;
    ui->tocReveal = item;
    logf("SidebarSetTocSelection: '%s'\n", item ? item->title : Str{});
    AppShellInvalidate(win);
}

TocItem* SidebarTocSelection(MainWindow* win) {
    return win->sidebar ? win->sidebar->tocSel : nullptr;
}

void SidebarClearTocItems(MainWindow* win) {
    SidebarUI* ui = win->sidebar;
    if (!ui) {
        return;
    }
    ui->tocSel = nullptr;
    ui->tocReveal = nullptr;
    ui->tocRightClick = nullptr;
    ui->tocMenuFor = nullptr;
    ui->tocMenuValid = false;
    VecReset(ui->tocRows);
    VecReset(ui->tocRowsNext);
    ui->tocListDy = 0;
}

void SidebarRevealTocItem(MainWindow* win, TocItem* item) {
    if (!item) {
        return;
    }
    SidebarUI* ui = Ui(win);
    for (TocItem* p = item->parent; p; p = p->parent) {
        if (p->child && !p->IsExpanded()) {
            p->isOpenToggled = !p->isOpenToggled;
        }
    }
    ui->tocSel = item;
    ui->tocReveal = item;
    AppShellInvalidate(win);
}

void SidebarSetTocFilterText(MainWindow* win, Str s) {
    SidebarUI* ui = Ui(win);
    if (!ui->tocFilter) {
        return;
    }
    gp::InputSetValue(ui->tocFilter, ToGpui(s));
}

TempStr SidebarTocFilterTextTemp(MainWindow* win) {
    SidebarUI* ui = win->sidebar;
    if (!ui || !ui->tocFilter) {
        return {};
    }
    return str::DupTemp(FromGpui(gp::InputValue(ui->tocFilter)));
}

void SidebarSetTocRtl(MainWindow* win, bool isRtl) {
    Ui(win)->tocRtl = isRtl;
}

void SidebarSetFavModel(MainWindow* win, FavTreeModel* model) {
    SidebarUI* ui = Ui(win);
    if (ui->favModel == model) {
        return;
    }
    delete ui->favModel;
    ui->favModel = model;
    ui->favSel = nullptr;
    ui->favRightClick = nullptr;
    ui->favMenuValid = false;
    VecReset(ui->favRows);
}

FavTreeModel* SidebarFavModel(MainWindow* win) {
    return win->sidebar ? win->sidebar->favModel : nullptr;
}

TempStr SidebarFavFilterTextTemp(MainWindow* win) {
    SidebarUI* ui = win->sidebar;
    if (!ui || !ui->favFilter) {
        return {};
    }
    return str::DupTemp(FromGpui(gp::InputValue(ui->favFilter)));
}

void SidebarFocusFavorites(MainWindow* win) {
    Ui(win)->favWantFocus = true;
    AppShellInvalidate(win);
}

static gp::FocusHandle SlotFocus(SidebarUI* ui, SidebarSlot slot) {
    switch (slot) {
        case SidebarSlot::Top:
            return ui->tocFocus;
        case SidebarSlot::Middle:
            return ui->midFocus;
        default:
            return ui->favFocus;
    }
}

bool SidebarPanelVisible(MainWindow* win, SidebarSlot slot) {
    if (!win || !win->sidebar) {
        return false;
    }
    switch (slot) {
        case SidebarSlot::Top:
            return win->uiState.tocVisible && win->CurrentTab() != nullptr;
        case SidebarSlot::Middle:
            return win->uiState.middleVisible;
        default:
            return win->uiState.favVisible;
    }
}

bool SidebarPanelHasFocus(MainWindow* win, SidebarSlot slot) {
    if (!win || !win->gpuiWin || !win->sidebar) {
        return false;
    }
    gp::FocusHandle focus = SlotFocus(win->sidebar, slot);
    return focus.IsValid() && gp::FocusHandleIsFocused(win->gpuiWin, focus);
}

bool SidebarHasFocus(MainWindow* win) {
    return SidebarPanelHasFocus(win, SidebarSlot::Top) || SidebarPanelHasFocus(win, SidebarSlot::Middle) ||
           SidebarPanelHasFocus(win, SidebarSlot::Bottom);
}

bool SidebarFilterHasFocus(MainWindow* win, SidebarContent content) {
    SidebarUI* ui = win ? win->sidebar : nullptr;
    if (!ui || !win->gpuiWin) {
        return false;
    }
    gp::InputState* filter = nullptr;
    if (content == SidebarContent::Bookmarks) {
        filter = ui->tocFilter;
    } else if (content == SidebarContent::Favorites) {
        filter = ui->favFilter;
    }
    return filter && gp::FocusHandleIsFocused(win->gpuiWin, filter->focus);
}

// a context menu of the bookmarks or favorites is up
bool SidebarMenuOpen(MainWindow* win, gp::Ctx* cx) {
    SidebarUI* ui = win ? Ui(win) : nullptr;
    if (!ui) {
        return false;
    }
    gp::Entity<gp::PopupMenuState> popups[] = {ui->tocPopup, ui->favPopup};
    for (auto& e : popups) {
        auto* st = e.IsValid() ? (gp::PopupMenuState*)gp::EntityGet(cx->app, e.id) : nullptr;
        if (st && st->open) {
            return true;
        }
    }
    return false;
}

// the panel with the keyboard, if any
static bool FocusedSlot(MainWindow* win, SidebarSlot* slotOut) {
    SidebarSlot slots[] = {SidebarSlot::Top, SidebarSlot::Middle, SidebarSlot::Bottom};
    for (SidebarSlot slot : slots) {
        if (SidebarPanelHasFocus(win, slot)) {
            *slotOut = slot;
            return true;
        }
    }
    return false;
}

// orig's FocusSidebarPanel: the keyboard goes to the panel's tree (or to the
// panel itself for thumbnails), not to its search field
void SidebarFocusPanel(MainWindow* win, SidebarSlot slot) {
    if (!SidebarPanelVisible(win, slot) || !win->gpuiWin) {
        return;
    }
    gp::FocusHandle focus = SlotFocus(win->sidebar, slot);
    if (!focus.IsValid()) {
        return;
    }
    gp::Window* gw = win->gpuiWin;
    if (gw->input) {
        gp::InputBlur(gw->input, gw->app, gw);
    }
    gp::FocusHandleFocus(gw, focus);
    AppShellInvalidate(win);
}

// F6 focuses the tree in the upper pane, not its search field.
void SidebarFocusTop(MainWindow* win) {
    if (!win || !win->sidebar) {
        return;
    }
    // ng: the handles belong to the panels, not to what they show
    bool top = SidebarPanelVisible(win, SidebarSlot::Top);
    SidebarFocusPanel(win, top ? SidebarSlot::Top : SidebarSlot::Bottom);
}

SidebarContent SidebarContentFromStr(Str s, SidebarContent fallback) {
    if (str::EqI(s, StrL("bookmarks"))) {
        return SidebarContent::Bookmarks;
    }
    if (str::EqI(s, StrL("thumbnails"))) {
        return SidebarContent::Thumbnails;
    }
    if (str::EqI(s, StrL("favorites"))) {
        return SidebarContent::Favorites;
    }
    if (str::EqI(s, StrL("signatures"))) {
        return SidebarContent::Signatures;
    }
    if (str::EqI(s, StrL("layers"))) {
        return SidebarContent::Layers;
    }
    return fallback;
}

Str SidebarContentToStr(SidebarContent content) {
    if (content == SidebarContent::Thumbnails) {
        return StrL("thumbnails");
    }
    if (content == SidebarContent::Favorites) {
        return StrL("favorites");
    }
    if (content == SidebarContent::Signatures) {
        return StrL("signatures");
    }
    if (content == SidebarContent::Layers) {
        return StrL("layers");
    }
    return StrL("bookmarks");
}

static EngineBase* LayersEngine(MainWindow* win) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    return dm ? dm->GetEngine() : nullptr;
}

bool SidebarHasLayers(MainWindow* win) {
    return EngineMupdfHasLayers(LayersEngine(win));
}

static bool ContentAvailable(MainWindow* win, SidebarContent content) {
    if (content == SidebarContent::Layers) {
        return SidebarHasLayers(win);
    }
    if (content == SidebarContent::Signatures) {
        return win && TabHasSignatures(win->CurrentTab());
    }
    if (content == SidebarContent::Thumbnails) {
        return win && win->AsFixed();
    }
    if (content == SidebarContent::Favorites) {
        return CanAccessDisk();
    }
    return win && win->IsDocLoaded() && HasTocForTab(win->CurrentTab());
}

// what the panel shows; the top one's is the document's
static SidebarContent SlotContent(MainWindow* win, SidebarSlot slot) {
    WindowTab* tab = win->CurrentTab();
    switch (slot) {
        case SidebarSlot::Top:
            return tab ? tab->sidebarContent : SidebarContent::Bookmarks;
        case SidebarSlot::Middle:
            return win->sidebarMiddleContent;
        default:
            return win->sidebarBottomContent;
    }
}

// the visible panel that shows content, if any
static bool ShownSlot(MainWindow* win, SidebarContent content, SidebarSlot* slotOut) {
    SidebarSlot slots[] = {SidebarSlot::Top, SidebarSlot::Middle, SidebarSlot::Bottom};
    for (SidebarSlot slot : slots) {
        if (SidebarPanelVisible(win, slot) && SlotContent(win, slot) == content) {
            *slotOut = slot;
            return true;
        }
    }
    return false;
}

void SidebarFocusBookmarks(MainWindow* win) {
    SidebarSlot slot;
    if (win->sidebar && ShownSlot(win, SidebarContent::Bookmarks, &slot)) {
        SidebarFocusPanel(win, slot);
    }
}

bool SidebarContentVisible(MainWindow* win, SidebarContent content) {
    if (!win) {
        return false;
    }
    SidebarSlot slot;
    return ShownSlot(win, content, &slot);
}

static void SaveBottomContent(MainWindow* win) {
    str::ReplaceWithCopy(&gSettings->sidebarBottomView, SidebarContentToStr(win->sidebarBottomContent));
}

// the bottom panel gives way to the document's top one; the middle one shows
// the content left over
void SidebarResolveContents(MainWindow* win) {
    if (!win) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    SidebarContent top = SlotContent(win, SidebarSlot::Top);
    SidebarContent order[] = {SidebarContent::Favorites, SidebarContent::Bookmarks, SidebarContent::Thumbnails};
    if (tab && top == win->sidebarBottomContent) {
        for (SidebarContent content : order) {
            if (content != top) {
                win->sidebarBottomContent = content;
                SaveBottomContent(win);
                break;
            }
        }
    }
    for (SidebarContent content : order) {
        if (content != top && content != win->sidebarBottomContent) {
            win->sidebarMiddleContent = content;
        }
    }
}

// the panel shows content from now on; if another one did, it takes the
// panel's old content (swap). Without a tab the bottom panel stands in
static void SetPanelContent(MainWindow* win, SidebarSlot slot, SidebarContent content) {
    WindowTab* tab = win->CurrentTab();
    if (slot == SidebarSlot::Top && !tab) {
        slot = SidebarSlot::Bottom;
    }
    SidebarContent* contents[] = {tab ? &tab->sidebarContent : nullptr, &win->sidebarMiddleContent,
                                  &win->sidebarBottomContent};
    SidebarContent* mine = contents[(int)slot];
    for (SidebarContent* other : contents) {
        if (other && other != mine && *other == content) {
            *other = *mine;
        }
    }
    *mine = content;
    SaveBottomContent(win);
}

// orig's HideSidebarPanel: the middle panel shows only with the other two, so
// when one of them goes, it takes the middle one's content instead
static void HidePanel(MainWindow* win, SidebarSlot slot) {
    const auto& ui = win->uiState;
    if (slot == SidebarSlot::Middle || ui.middleVisible) {
        bool focused = SidebarPanelHasFocus(win, slot) || SidebarPanelHasFocus(win, SidebarSlot::Middle);
        if (slot != SidebarSlot::Middle) {
            SetPanelContent(win, slot, win->sidebarMiddleContent);
        }
        gSettings->showSidebarMiddle = false;
        SetSidebarVisibility(win, ui.tocVisible, ui.favVisible, SidebarResizeFrame::Adjust);
        if (focused && slot != SidebarSlot::Middle) {
            SidebarFocusPanel(win, slot);
        }
        return;
    }
    bool top = slot != SidebarSlot::Top && ui.tocVisible;
    bool bottom = slot != SidebarSlot::Bottom && ui.favVisible;
    SetSidebarVisibility(win, top, bottom, SidebarResizeFrame::Adjust);
}

// orig's ShowSidebarView: the first free panel, top, bottom, then middle; with
// all shown, the top one switches to content
static void ToggleContent(MainWindow* win, SidebarContent content) {
    if (!ContentAvailable(win, content)) {
        return;
    }
    bool restored = RestoreHiddenSidebar(win);
    SidebarSlot shown;
    if (ShownSlot(win, content, &shown)) {
        if (restored) {
            SidebarFocusPanel(win, shown);
            return;
        }
        HidePanel(win, shown);
        ScheduleSaveSettings();
        return;
    }
    const auto& ui = win->uiState;
    SidebarSlot slot = SidebarSlot::Top;
    if (!win->CurrentTab()) {
        slot = SidebarSlot::Bottom;
    } else if (ui.tocVisible && !ui.favVisible) {
        slot = SidebarSlot::Bottom;
    } else if (ui.tocVisible && !ui.middleVisible) {
        slot = SidebarSlot::Middle;
    }
    SetPanelContent(win, slot, content);
    if (slot == SidebarSlot::Middle) {
        gSettings->showSidebarMiddle = true;
    }
    bool top = slot == SidebarSlot::Top || ui.tocVisible;
    bool bottom = slot == SidebarSlot::Bottom || ui.favVisible;
    SetSidebarVisibility(win, top, bottom, SidebarResizeFrame::Adjust);
    if (content == SidebarContent::Favorites) {
        SidebarFocusFavorites(win);
    } else if (content == SidebarContent::Thumbnails || gSettings->sidebarAutoHide) {
        // showing the pane puts the keyboard there, same as the favorites tree.
        // A floating sidebar shows while it has the keyboard (SidebarAutoHide)
        SidebarFocusPanel(win, slot);
    }
    ScheduleSaveSettings();
}

void SidebarToggleBookmarks(MainWindow* win) {
    ToggleContent(win, SidebarContent::Bookmarks);
}

void SidebarToggleThumbnails(MainWindow* win) {
    ToggleContent(win, SidebarContent::Thumbnails);
}

void SidebarToggleFavorites(MainWindow* win) {
    ToggleContent(win, SidebarContent::Favorites);
}

bool IsSidebarVisible(MainWindow* win) {
    return win->uiState.tocVisible || win->uiState.favVisible;
}

void ShowSidebarForToggle(MainWindow* win) {
    if (!IsSidebarVisible(win)) {
        SidebarContent content =
            ContentAvailable(win, SidebarContent::Bookmarks) ? SidebarContent::Bookmarks : SidebarContent::Thumbnails;
        ToggleContent(win, content);
        return;
    }
    if (gSettings->sidebarAutoHide) {
        SidebarFocusTop(win);
    }
}

// orig's Layers view is about the document, so it shows in the top panel only
void SidebarToggleLayers(MainWindow* win) {
    if (!win || !win->CurrentTab() || !SidebarHasLayers(win)) {
        return;
    }
    bool restored = RestoreHiddenSidebar(win);
    SidebarSlot shown;
    if (ShownSlot(win, SidebarContent::Layers, &shown)) {
        if (restored) {
            SidebarFocusPanel(win, shown);
            return;
        }
        HidePanel(win, shown);
        ScheduleSaveSettings();
        return;
    }
    SetPanelContent(win, SidebarSlot::Top, SidebarContent::Layers);
    SetSidebarVisibility(win, true, win->uiState.favVisible, SidebarResizeFrame::Adjust);
    SidebarFocusPanel(win, SidebarSlot::Top);
    ScheduleSaveSettings();
}

// orig's ShowSidebarView for a document-only view: the top panel, which
// belongs to the document, shows the signatures and gets the keyboard
void SidebarShowSignatures(MainWindow* win) {
    if (!win || !win->CurrentTab() || !TabHasSignatures(win->CurrentTab())) {
        return;
    }
    RestoreHiddenSidebar(win);
    SetPanelContent(win, SidebarSlot::Top, SidebarContent::Signatures);
    SetSidebarVisibility(win, true, win->uiState.favVisible, SidebarResizeFrame::Adjust);
    SidebarFocusPanel(win, SidebarSlot::Top);
    Ui(win)->sigWantFocus = true;
    ScheduleSaveSettings();
}

static float ScrollToRow(float scrollY, float viewH, int idx, int nRows);
static bool LayersOnKeyDown(MainWindow* win, SidebarUI* ui, int vkey);
static bool SigOnKeyDown(MainWindow* win, SidebarUI* ui, int vkey);
static int TopPaneDy(MainWindow* win);

// orig's TocTreeKeyDown / FavTreeKeyDown: Esc clears the search and focuses
// the filter, Up on the first row goes back to the search box
static bool TreeKeyToFilter(MainWindow* win, gp::InputState* filter, int vkey, bool onFirstRow) {
    if (!filter || !win->gpuiWin) {
        return false;
    }
    if (vkey == VK_ESCAPE) {
        bool hadText = gp::InputValue(filter).len > 0;
        gp::InputSetValue(filter, GStrL(""));
        // setting the value sends no change event: restore the full tree
        if (hadText && filter == Ui(win)->tocFilter) {
            TocFilterChanged(win);
        } else if (hadText) {
            FavFilterChanged(win);
        }
    } else if (vkey != VK_UP || !onFirstRow) {
        return false;
    }
    gp::InputFocus(filter, win->gpuiWin->app, win->gpuiWin);
    AppShellInvalidate(win);
    return true;
}

static void TocSetExpanded(TocItem* item, bool expand) {
    if (item->child && item->IsExpanded() != expand) {
        item->isOpenToggled = !item->isOpenToggled;
    }
}

// orig's TreeViewExpandRecursively: the item's subtree only, or the item, the
// siblings after it and everything below them
static void TocExpandRecursively(TocItem* item, bool expand, bool subtree) {
    while (item) {
        TocSetExpanded(item, expand);
        TocExpandRecursively(item->child, expand, false);
        if (subtree) {
            return;
        }
        item = item->next;
    }
}

static void FavExpandRecursively(FavTreeItem* item, bool expand) {
    if (len(item->children) > 0) {
        item->isExpanded = expand;
    }
    for (FavTreeItem* c : item->children) {
        FavExpandRecursively(c, expand);
    }
}

// the native tree moves the selection to the node that swallowed it
static TocItem* TocVisibleAncestor(TocItem* root, TocItem* item) {
    TocItem* res = item;
    for (TocItem* p = item ? item->parent : nullptr; p && p != root; p = p->parent) {
        if (!p->IsExpanded()) {
            res = p;
        }
    }
    return res;
}

static FavTreeItem* FavVisibleAncestor(FavTreeItem* root, FavTreeItem* item) {
    FavTreeItem* res = item;
    for (FavTreeItem* p = item ? item->parent : nullptr; p && p != root; p = p->parent) {
        if (!p->isExpanded) {
            res = p;
        }
    }
    return res;
}

static void FavSelectAndReveal(MainWindow* win, SidebarUI* ui, FavTreeItem* item) {
    ui->favSel = item;
    int n = len(ui->favRows);
    for (int i = 0; i < n; i++) {
        if (ui->favRows[i].item == item) {
            ui->favScrollY = ScrollToRow(ui->favScrollY, ui->favView.h, i, n);
            break;
        }
    }
    AppShellInvalidate(win);
}

// orig's HandleKey (gui/win/TreeView.cpp): numpad * and / expand / collapse
// the selected subtree, the whole tree with Shift; numpad + and - are the
// native tree's own expand / collapse of the node
static bool TocTreeExpandKey(MainWindow* win, SidebarUI* ui, TocItem* item, int vkey, bool shift) {
    TocItem* root = ui->tocRows[0].item;
    if (vkey == VK_MULTIPLY) {
        TocExpandRecursively(shift ? root : item, true, !shift);
    } else if (vkey == VK_DIVIDE) {
        if (shift) {
            if (!root->next) {
                root = root->child;
            }
            TocExpandRecursively(root, false, false);
        } else {
            TocExpandRecursively(item, false, true);
        }
    } else if (vkey == VK_ADD) {
        TocSetExpanded(item, true);
    } else if (vkey == VK_SUBTRACT) {
        TocSetExpanded(item, false);
    } else {
        return false;
    }
    TocTree* tree = CurrentTocTree(win);
    ui->tocSel = TocVisibleAncestor(tree ? tree->root : nullptr, ui->tocSel);
    ui->tocReveal = ui->tocSel;
    return true;
}

static bool FavTreeExpandKey(SidebarUI* ui, FavTreeItem* item, int vkey, bool shift) {
    FavTreeItem* root = ui->favModel->root;
    if (vkey == VK_MULTIPLY) {
        if (shift) {
            for (FavTreeItem* c : root->children) {
                FavExpandRecursively(c, true);
            }
        } else {
            FavExpandRecursively(item, true);
        }
    } else if (vkey == VK_DIVIDE) {
        if (shift) {
            FavTreeItem* from = len(root->children) == 1 ? root->children[0] : root;
            for (FavTreeItem* c : from->children) {
                FavExpandRecursively(c, false);
            }
        } else {
            FavExpandRecursively(item, false);
        }
    } else if (vkey == VK_ADD) {
        item->isExpanded = len(item->children) > 0;
    } else if (vkey == VK_SUBTRACT) {
        item->isExpanded = false;
    } else {
        return false;
    }
    ui->favSel = FavVisibleAncestor(root, ui->favSel);
    return true;
}

// the keys the focused tree keeps (orig's tree accelerator table leaves the
// navigation keys without Ctrl / Alt to the control, Shift or not)
bool SidebarOnKeyDown(MainWindow* win, int vkey, bool ctrl, bool shift, bool alt, bool held) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    SidebarUI* ui = win ? win->sidebar : nullptr;
    if (!tab || !ui || alt) {
        return false;
    }
    SidebarSlot focused;
    if (!FocusedSlot(win, &focused)) {
        return false;
    }
    SidebarContent content = SlotContent(win, focused);
    if (content == SidebarContent::Bookmarks && !shift && !SidebarFilterHasFocus(win, content)) {
        if (ctrl && vkey == 'A' && len(SidebarTocFilterTextTemp(win)) == 0 && SelectAllPdfBookmarks(win)) {
            return true;
        }
        if (!ctrl && (vkey == VK_DELETE || (OS_DARWIN && vkey == VK_BACK))) {
            return held || DeletePdfBookmarkSelection(win, ui->tocSel);
        }
        if (!ctrl && vkey == VK_ESCAPE && len(win->tocBookmarkSelection)) {
            ClearPdfBookmarkSelection(win);
            return true;
        }
    }
    if (ctrl) {
        return false;
    }
    if (content == SidebarContent::Layers) {
        return LayersOnKeyDown(win, ui, vkey);
    }
    if (content == SidebarContent::Signatures) {
        return SigOnKeyDown(win, ui, vkey);
    }
    // Bookmarks follow the document's script, favorites the application.
    bool rtlTree =
        content == SidebarContent::Bookmarks ? ui->tocRtl : content == SidebarContent::Favorites && IsUIRtl();
    if (rtlTree && (vkey == VK_LEFT || vkey == VK_RIGHT)) {
        vkey = vkey == VK_LEFT ? VK_RIGHT : VK_LEFT;
    }
    if (content == SidebarContent::Bookmarks) {
        int n = len(ui->tocRows);
        if (n == 0) {
            return false;
        }
        int idx = 0;
        for (int i = 0; i < n; i++) {
            if (ui->tocRows[i].item == ui->tocSel) {
                idx = i;
                break;
            }
        }
        TocItem* item = ui->tocRows[idx].item;
        if (!shift && TreeKeyToFilter(win, ui->tocFilter, vkey, idx == 0)) {
            return true;
        }
        // the native tree's Enter expands / collapses the node, the whole
        // subtree with Shift (orig's TreeViewToggle)
        if (vkey == VK_RETURN) {
            if (item->child) {
                bool expand = !item->IsExpanded();
                if (shift) {
                    TocExpandRecursively(item, expand, true);
                } else {
                    TocSetExpanded(item, expand);
                }
                AppShellInvalidate(win);
            }
            return true;
        }
        if (TocTreeExpandKey(win, ui, item, vkey, shift)) {
            AppShellInvalidate(win);
            return true;
        }
        // the native tree has no use for Space, but keeps it
        if (vkey == VK_SPACE) {
            return true;
        }
        if (vkey == VK_LEFT && item->child && item->IsExpanded()) {
            item->isOpenToggled = !item->isOpenToggled;
            AppShellInvalidate(win);
            return true;
        }
        if (vkey == VK_RIGHT && item->child && !item->IsExpanded()) {
            item->isOpenToggled = !item->isOpenToggled;
            AppShellInvalidate(win);
            return true;
        }
        TocTree* tree = CurrentTocTree(win);
        // a top-level row's parent is the tree's invisible root, or nothing
        if (vkey == VK_LEFT && item->parent && item->parent != (tree ? tree->root : nullptr)) {
            item = item->parent;
        } else if (vkey == VK_RIGHT && item->child) {
            item = item->child;
        } else if (vkey == VK_UP) {
            item = ui->tocRows[std::max(0, idx - 1)].item;
        } else if (vkey == VK_DOWN) {
            item = ui->tocRows[std::min(n - 1, idx + 1)].item;
        } else if (vkey == VK_HOME) {
            item = ui->tocRows[0].item;
        } else if (vkey == VK_END) {
            item = ui->tocRows[n - 1].item;
        } else if (vkey == VK_LEFT || vkey == VK_RIGHT) {
            // nowhere to go: the key stays with the tree
            return true;
        } else {
            return false;
        }
        TocTreeItemSelectedByKey(win, item);
        return true;
    }
    if (content == SidebarContent::Favorites) {
        int n = len(ui->favRows);
        if (n == 0) {
            return false;
        }
        int idx = 0;
        for (int i = 0; i < n; i++) {
            if (ui->favRows[i].item == ui->favSel) {
                idx = i;
                break;
            }
        }
        FavTreeItem* item = ui->favRows[idx].item;
        bool hasChildren = len(item->children) > 0;
        if (!shift && TreeKeyToFilter(win, ui->favFilter, vkey, idx == 0)) {
            return true;
        }
        // Enter opens the selected favorite (FavTreeKeyDown)
        if (vkey == VK_RETURN) {
            GoToFavForTreeItem(win, item);
            AppShellInvalidate(win);
            return true;
        }
        if (FavTreeExpandKey(ui, item, vkey, shift)) {
            AppShellInvalidate(win);
            return true;
        }
        if (vkey == VK_SPACE) {
            return true;
        }
        if (vkey == VK_LEFT && hasChildren && item->isExpanded) {
            item->isExpanded = false;
            AppShellInvalidate(win);
            return true;
        }
        if (vkey == VK_RIGHT && hasChildren && !item->isExpanded) {
            item->isExpanded = true;
            AppShellInvalidate(win);
            return true;
        }
        if (vkey == VK_LEFT && item->parent && item->parent != ui->favModel->root) {
            item = item->parent;
        } else if (vkey == VK_RIGHT && hasChildren) {
            item = item->children[0];
        } else if (vkey == VK_UP) {
            item = ui->favRows[std::max(0, idx - 1)].item;
        } else if (vkey == VK_DOWN) {
            item = ui->favRows[std::min(n - 1, idx + 1)].item;
        } else if (vkey == VK_HOME) {
            item = ui->favRows[0].item;
        } else if (vkey == VK_END) {
            item = ui->favRows[n - 1].item;
        } else if (vkey == VK_LEFT || vkey == VK_RIGHT) {
            return true;
        } else {
            return false;
        }
        // moving the selection does not open the favorite; Enter does
        FavSelectAndReveal(win, ui, item);
        return true;
    }
    // orig's ThumbnailsTakeKey: Up / Down, with or without Shift
    if (content != SidebarContent::Thumbnails || (vkey != VK_UP && vkey != VK_DOWN)) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return false;
    }
    int cols = (win->sidebarDx - kThumbGap) / (kThumbDx + kThumbGap);
    cols = limitValue(cols, 1, kThumbMaxCols);
    int delta = vkey == VK_UP ? -cols : cols;
    int pageNo = limitValue(ui->thumbSelectedPage + delta, 1, dm->PageCount());
    ui->thumbSelectedPage = pageNo;
    ui->thumbSelectionPinned = true;
    ui->thumbRevealPage = pageNo;
    dm->GoToPage(pageNo, 0, true);
    AppShellInvalidate(win);
    return true;
}

// ng: what the native tree view does for a typed character (its incremental
// search): the characters typed in quick succession are a prefix, the next
// visible row whose label starts with it is selected, and one character typed
// again steps through the rows that start with it. The time-out is comctl32's
// (four double-click times; not documented).
static int TypeAheadTimeoutMs() {
#if OS_WIN
    return (int)GetDoubleClickTime() * 4;
#else
    return 2000;
#endif
}

// cap is the allocated count; len alone can point past it
template <typename T>
static int LiveRowCount(const Vec<T>& rows) {
    int cap = rows.cap < 0 ? -rows.cap : rows.cap;
    if (!rows.els || rows.len <= 0 || cap <= 0) {
        return 0;
    }
    return rows.len < cap ? rows.len : cap;
}

static TocRow* TocRowPtr(SidebarUI* ui, int i) {
    if (i < 0 || i >= LiveRowCount(ui->tocRows)) {
        return nullptr;
    }
    return &ui->tocRows.els[i];
}

static FavRow* FavRowPtr(SidebarUI* ui, int i) {
    if (i < 0 || i >= LiveRowCount(ui->favRows)) {
        return nullptr;
    }
    return &ui->favRows.els[i];
}

bool SidebarOnChar(MainWindow* win, u32 ch) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    SidebarUI* ui = win ? win->sidebar : nullptr;
    if (!tab || !ui || ch < 0x20 || ch == 0x7f) {
        return false;
    }
    SidebarSlot focused;
    if (!FocusedSlot(win, &focused)) {
        return false;
    }
    SidebarContent content = SlotContent(win, focused);
    bool isToc = content == SidebarContent::Bookmarks;
    if (!isToc && content != SidebarContent::Favorites) {
        return false;
    }
    int n = isToc ? LiveRowCount(ui->tocRows) : LiveRowCount(ui->favRows);
    if (n <= 0) {
        return true;
    }
    double now = gp::TimeNow();
    if ((now - ui->typeAheadTime) * 1000.0 > TypeAheadTimeoutMs()) {
        ui->typeAheadLen = 0;
    }
    ui->typeAheadTime = now;
    char utf8[8];
    int nUtf8 = 0;
    if (ch < 0x80) {
        utf8[nUtf8++] = (char)ch;
    } else if (ch < 0x800) {
        utf8[nUtf8++] = (char)(0xc0 | (ch >> 6));
        utf8[nUtf8++] = (char)(0x80 | (ch & 0x3f));
    } else if (ch < 0x10000) {
        utf8[nUtf8++] = (char)(0xe0 | (ch >> 12));
        utf8[nUtf8++] = (char)(0x80 | ((ch >> 6) & 0x3f));
        utf8[nUtf8++] = (char)(0x80 | (ch & 0x3f));
    } else {
        utf8[nUtf8++] = (char)(0xf0 | (ch >> 18));
        utf8[nUtf8++] = (char)(0x80 | ((ch >> 12) & 0x3f));
        utf8[nUtf8++] = (char)(0x80 | ((ch >> 6) & 0x3f));
        utf8[nUtf8++] = (char)(0x80 | (ch & 0x3f));
    }
    // the same character again steps on instead of growing the prefix
    bool sameChar = ui->typeAheadLen == nUtf8 && memcmp(ui->typeAhead, utf8, (size_t)nUtf8) == 0;
    if (!sameChar && ui->typeAheadLen + nUtf8 <= (int)sizeof(ui->typeAhead)) {
        memcpy(ui->typeAhead + ui->typeAheadLen, utf8, (size_t)nUtf8);
        ui->typeAheadLen += nUtf8;
    }
    Str prefix{ui->typeAhead, ui->typeAheadLen};
    int idx = 0;
    for (int i = 0; i < n; i++) {
        if (isToc) {
            TocRow* row = TocRowPtr(ui, i);
            if (row && row->item == ui->tocSel) {
                idx = i;
                break;
            }
            continue;
        }
        FavRow* row = FavRowPtr(ui, i);
        if (row && row->item == ui->favSel) {
            idx = i;
            break;
        }
    }
    // a longer prefix may still match the selected row; a first or repeated
    // character moves on from it
    int start = ui->typeAheadLen > nUtf8 ? idx : idx + 1;
    for (int k = 0; k < n; k++) {
        int i = (start + k) % n;
        if (i < 0) {
            i += n;
        }
        if (isToc) {
            TocRow* row = TocRowPtr(ui, i);
            TocItem* item = row ? row->item : nullptr;
            if (!item || !str::StartsWithI(item->title, prefix)) {
                continue;
            }
            TocTreeItemSelectedByKey(win, item);
            break;
        }
        FavRow* row = FavRowPtr(ui, i);
        FavTreeItem* item = row ? row->item : nullptr;
        if (!item || !str::StartsWithI(item->text, prefix)) {
            continue;
        }
        FavSelectAndReveal(win, ui, item);
        break;
    }
    return true;
}

static int CountVisibleToc(TocItem* item) {
    int n = 0;
    for (; item; item = item->next) {
        n++;
        if (item->child && item->IsExpanded()) {
            n += CountVisibleToc(item->child);
        }
    }
    return n;
}

static TocItem* VisibleTocAt(TocItem* item, int& idx) {
    for (; item; item = item->next) {
        if (idx == 0) {
            return item;
        }
        idx--;
        if (item->child && item->IsExpanded()) {
            TocItem* found = VisibleTocAt(item->child, idx);
            if (found) {
                return found;
            }
        }
    }
    return nullptr;
}

// is the selected bookmark's row entirely inside the pane
static bool IsTocSelShown(SidebarUI* ui) {
    if (!ui || !ui->tocSel) {
        return false;
    }
    for (int i = 0; i < len(ui->tocRows); i++) {
        if (ui->tocRows[i].item != ui->tocSel) {
            continue;
        }
        const TocRow& r = ui->tocRows[i];
        return r.top >= ui->tocScrollY && r.top + r.dy <= ui->tocScrollY + ui->tocView.h;
    }
    return false;
}

// visible rows, and whether a bookmark is selected (the native tree's caret)
static TempStr TocProbeRows(MainWindow* win, TocItem* root) {
    SidebarUI* ui = win ? win->sidebar : nullptr;
    int sel = ui && ui->tocSel ? 1 : 0;
    return fmt("tocRows=%d tocSel=%d tocSelShown=%d", root ? CountVisibleToc(root) : 0, sel, IsTocSelShown(ui) ? 1 : 0);
}

// count / select / expand the bookmarks the native tree drives with TVM_*
TempStr SidebarTestToc(MainWindow* win, Str op, int arg) {
    // the bookmarks tree has no window of its own; tests focus it from here
    if (str::Eq(op, StrL("focus"))) {
        SidebarFocusPanel(win, SidebarSlot::Top);
        return SidebarPanelHasFocus(win, SidebarSlot::Top) ? StrL("ok") : StrL("ERR no-focus");
    }
    TocTree* tree = win ? CurrentTocTree(win) : nullptr;
    TocItem* root = tree && tree->root ? tree->root->child : nullptr;
    if (!root) {
        if (str::Eq(op, StrL("count"))) {
            return TocProbeRows(win, nullptr);
        }
        return StrL("ERR no-toc");
    }
    if (str::Eq(op, StrL("count"))) {
        return TocProbeRows(win, root);
    }
    // TVE_COLLAPSE on each top-level item; children stay expanded underneath
    if (str::Eq(op, StrL("collapse-roots"))) {
        for (TocItem* item = root; item; item = item->next) {
            TocSetExpanded(item, false);
        }
        AppShellInvalidate(win);
        return TocProbeRows(win, root);
    }
    SidebarUI* ui = Ui(win);
    if (str::Eq(op, StrL("sel"))) {
        int idx = arg;
        TocItem* item = VisibleTocAt(root, idx);
        if (!item) {
            return StrL("ERR no-row");
        }
        SidebarSetTocSelection(win, item);
        return StrL("ok");
    }
    // the same navigation a click on the row runs; ng has no SysTreeView32
    if (str::Eq(op, StrL("go"))) {
        int idx = arg;
        TocItem* item = VisibleTocAt(root, idx);
        if (!item) {
            return StrL("ERR no-row");
        }
        TocTreeItemClicked(win, item);
        return StrL("ok");
    }
    // expand-row / collapse-row: the row at arg, not the selection, which
    // syncing to the current page can move between two requests
    bool expandRow = str::Eq(op, StrL("expand-row"));
    if (expandRow || str::Eq(op, StrL("collapse-row"))) {
        TocItem* item = VisibleTocAt(root, arg);
        if (!item) {
            return StrL("ERR no-row");
        }
        TocSetExpanded(item, expandRow);
        AppShellInvalidate(win);
        return fmt("tocRows=%d", CountVisibleToc(root));
    }
    TocItem* sel = ui->tocSel;
    if (!sel) {
        return StrL("ERR no-sel");
    }
    if (str::Eq(op, StrL("expand"))) {
        TocSetExpanded(sel, true);
    } else if (str::Eq(op, StrL("collapse"))) {
        TocSetExpanded(sel, false);
    } else {
        return StrL("ERR op");
    }
    AppShellInvalidate(win);
    return fmt("tocRows=%d", CountVisibleToc(root));
}

TempStr SidebarStateTemp(MainWindow* win) {
    SidebarUI* ui = win ? win->sidebar : nullptr;
    if (!ui) {
        return StrL("sidebar=none");
    }
    gp::Bounds fv = ui->favView;
    WindowTab* tab = win->CurrentTab();
    return fmt(
        "tocRows=%d tocSel='%s' tocFilter='%s' favRows=%d favSel='%s' panelFocus=%d%d top=%s bottom=%s "
        "favView=%d,%d,%d,%d",
        len(ui->tocRows), ui->tocSel ? ui->tocSel->title : Str{}, ui->tocFilter ? SidebarTocFilterTextTemp(win) : Str{},
        len(ui->favRows), ui->favSel ? ui->favSel->text : Str{}, SidebarPanelHasFocus(win, SidebarSlot::Top) ? 1 : 0,
        SidebarPanelHasFocus(win, SidebarSlot::Bottom) ? 1 : 0,
        SidebarContentToStr(tab ? tab->sidebarContent : SidebarContent::Bookmarks),
        SidebarContentToStr(win->sidebarBottomContent), (int)fv.x, (int)fv.y, (int)fv.w, (int)fv.h);
}

// orig's WndProcTocFilterEdit / WndProcFavFilterEdit: Down moves into the
// tree, Esc clears the text or, when it is empty already, gives the tree the
// keyboard. ng: a capture listener, so the field does not take the key first
void SidebarView::OnFilterKey(SidebarView* self, gp::Ctx* cx, const gp::KeyEvent* ev) {
    MainWindow* win = self->win;
    SidebarUI* ui = win ? win->sidebar : nullptr;
    if (!ui || (ev->vk != VK_DOWN && ev->vk != VK_ESCAPE)) {
        return;
    }
    bool isToc = ui->tocFilter && gp::FocusHandleIsFocused(cx->win, ui->tocFilter->focus);
    bool isFav = ui->favFilter && gp::FocusHandleIsFocused(cx->win, ui->favFilter->focus);
    if (!isToc && !isFav) {
        return;
    }
    const_cast<gp::KeyEvent*>(ev)->propagate = false;
    gp::Notify(cx);
    AppShellInvalidate(win);
    WindowTab* tab = win->CurrentTab();
    SidebarContent content = isToc ? SidebarContent::Bookmarks : SidebarContent::Favorites;
    SidebarSlot slot = SidebarSlot::Bottom;
    ShownSlot(win, content, &slot);
    bool inFavTab = isFav && tab && tab->IsFavoritesTab();
    gp::InputState* filter = isToc ? ui->tocFilter : ui->favFilter;
    if (ev->vk == VK_ESCAPE) {
        if (gp::InputValue(filter).len > 0) {
            gp::InputSetValue(filter, GStrL(""));
            // orig's onTextChanged restores the full tree
            if (isToc) {
                TocFilterChanged(win);
            } else {
                FavFilterChanged(win);
            }
            return;
        }
        // empty: stay in the edit (Favorites tab) or move the focus to the tree
        if (!inFavTab) {
            SidebarFocusPanel(win, slot);
        }
        return;
    }
    if (isToc) {
        // move into the tree: first top-level bookmark
        if (len(ui->tocRows) > 0) {
            SidebarSetTocSelection(win, ui->tocRows[0].item);
        }
    } else if (ui->favModel && len(ui->favModel->root->children) > 0) {
        // move into the tree: first child of the first file node (or first row)
        FavTreeItem* first = ui->favModel->root->children[0];
        FavTreeItem* sel = first;
        if (len(first->children) > 0) {
            first->isExpanded = true;
            sel = first->children[0];
        }
        ui->favSel = sel;
        ui->favScrollY = 0;
    }
    if (inFavTab) {
        gp::InputBlur(filter, cx->app, cx->win);
        gp::FocusHandleFocus(cx->win, ui->favFocus);
        return;
    }
    SidebarFocusPanel(win, slot);
}

// --- flattening -------------------------------------------------------------

static void FlattenToc(TocItem* item, int depth, Vec<TocRow>& out) {
    while (item) {
        VecAppend(out, TocRow{item, depth});
        if (item->child && item->IsExpanded()) {
            FlattenToc(item->child, depth + 1, out);
        }
        item = item->next;
    }
}

// ng: gpui measures text only while painting, so the lines a wrapped title
// takes are estimated word by word, at about 6 px a character of the 12 px
// tree font (scaled for TreeFontSize). A wrapped line is a row tall (kWrapLineHeight)
static float CharDxEstimate() {
    return 6.0f * TreeFontPx() / kDefaultTreeFontPx;
}
constexpr float kWrapLineHeight = kDefaultRowDy / kDefaultTreeFontPx;
constexpr int kTocMaxLines = 20;
// the row's PadR(6), the label box's PadX(2) and the page number's PadL(8)
constexpr float kTocRowPadsDx = 6 + 4;
constexpr float kTocPagePadDx = 8;

// TocWrapText (#1139): how many rows a bookmark's title wraps to
static int TocRowLines(MainWindow* win, TocItem* item, int depth, float viewDx) {
    float pageDx = 0;
    if (gSettings->showTocPageNumbers && win->ctrl && item->pageNo > 0) {
        TempStr label = win->ctrl->GetPageLabelTemp(item->pageNo);
        pageDx = kTocPagePadDx + (float)Utf8CodepointCount(label) * CharDxEstimate();
    }
    float avail = viewDx - (kRowPadL + (float)depth * kIndentDx + kChevronDx) - kTocRowPadsDx - pageDx;
    if (!gSettings->tocWrapText || avail <= CharDxEstimate()) {
        return 1;
    }
    Str s = item->title;
    int lines = 1;
    float lineDx = 0;
    int i = 0;
    while (i < len(s)) {
        int start = i;
        while (i < len(s) && s.s[i] != ' ') {
            i++;
        }
        float wordDx = (float)Utf8CodepointCount(Str(s.s + start, i - start)) * CharDxEstimate();
        float spaceDx = lineDx > 0 ? CharDxEstimate() : 0;
        if (lineDx > 0 && lineDx + spaceDx + wordDx > avail) {
            lines++;
            lineDx = 0;
            spaceDx = 0;
        }
        // a word wider than the line takes the lines it needs
        while (wordDx > avail) {
            lines++;
            wordDx -= avail;
        }
        lineDx += spaceDx + wordDx;
        i++;
    }
    return std::min(lines, kTocMaxLines);
}

// the rows' tops and heights, and the list's height
static float LayoutTocRows(MainWindow* win, Vec<TocRow>& rows, float viewDx) {
    float y = 0;
    for (TocRow& r : rows) {
        r.top = y;
        r.dy = (float)TocRowLines(win, r.item, r.depth, viewDx) * TreeRowDy();
        y += r.dy;
    }
    return y;
}

static bool TocRowsSame(const Vec<TocRow>& a, const Vec<TocRow>& b) {
    if (len(a) != len(b)) {
        return false;
    }
    for (int i = 0; i < len(a); i++) {
        if (a[i].item != b[i].item || a[i].depth != b[i].depth) {
            return false;
        }
    }
    return true;
}

static bool TocLayoutKeySame(const TocLayoutKey& a, const TocLayoutKey& b) {
    return a.itemsFreedGen == b.itemsFreedGen && a.ctrl == b.ctrl && a.viewDx == b.viewDx && a.wrap == b.wrap &&
           a.pageNumbers == b.pageNumbers;
}

int gTocLayoutCount = 0;

// flattens the expanded ToC every frame (cheap) but lays the rows out only
// when they or what their heights depend on changed: a big ToC is slow to lay out
static float UpdateTocRows(MainWindow* win, SidebarUI* ui) {
    VecReset(ui->tocRowsNext);
    TocTree* tree = CurrentTocTree(win);
    if (tree && tree->root) {
        FlattenToc(tree->root->child, 0, ui->tocRowsNext);
    }
    TocLayoutKey key;
    key.itemsFreedGen = TocItemsFreedGeneration();
    key.ctrl = win->ctrl;
    key.viewDx = ui->tocView.w;
    key.wrap = gSettings->tocWrapText;
    key.pageNumbers = gSettings->showTocPageNumbers;
    if (TocRowsSame(ui->tocRows, ui->tocRowsNext) && TocLayoutKeySame(key, ui->tocLayoutKey)) {
        return ui->tocListDy;
    }
    std::swap(ui->tocRows.len, ui->tocRowsNext.len);
    std::swap(ui->tocRows.cap, ui->tocRowsNext.cap);
    std::swap(ui->tocRows.els, ui->tocRowsNext.els);
    ui->tocListDy = LayoutTocRows(win, ui->tocRows, ui->tocView.w);
    ui->tocLayoutKey = key;
    gTocLayoutCount++;
    return ui->tocListDy;
}

static void FlattenFav(FavTreeItem* item, int depth, Vec<FavRow>& out) {
    VecAppend(out, FavRow{item, depth});
    if (!item->isExpanded) {
        return;
    }
    for (FavTreeItem* c : item->children) {
        FlattenFav(c, depth + 1, out);
    }
}

// --- handlers ---------------------------------------------------------------

static TocItem* TocRowAt(SidebarUI* ui, intptr_t idx) {
    if (idx < 0 || idx >= ui->tocRows.len) {
        return nullptr;
    }
    return ui->tocRows[(int)idx].item;
}

static FavTreeItem* FavRowAt(SidebarUI* ui, intptr_t idx) {
    if (idx < 0 || idx >= ui->favRows.len) {
        return nullptr;
    }
    return ui->favRows[(int)idx].item;
}

// orig's tree toggles a node only when the click lands on its +/- box; a click
// anywhere else on the row navigates. gpui has no way to stop a click from
// bubbling out of the box, so the row decides from where it was clicked.
static bool ClickOnChevron(const gp::ClickEvent* ev, int depth, bool rtl) {
    float localX = rtl ? ev->el.Right() - ev->x : ev->x - ev->el.x;
    return localX < kRowPadL + (float)depth * kIndentDx + kChevronDx;
}

void SidebarView::OnTocRowClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t rowIdx) {
    MainWindow* win = self->win;
    SidebarUI* ui = Ui(win);
    if (rowIdx < 0 || rowIdx >= ui->tocRows.len) {
        return;
    }
    TocItem* item = ui->tocRows[(int)rowIdx].item;
    if (ev->modifiers.Secondary() || ev->modifiers.shift) {
        Vec<int> visible;
        if (ev->modifiers.shift) {
            for (const auto& row : ui->tocRows) {
                VecAppend(visible, row.item->id);
            }
        }
        if (SelectPdfBookmarks(win, ui->tocSel, item, ev->modifiers.Secondary(),
                               ev->modifiers.shift ? &visible : nullptr)) {
            SidebarSetTocSelection(win, item);
            gp::Notify(cx);
            return;
        }
    }
    ClearPdfBookmarkSelection(win);
    if (item->child && ClickOnChevron(ev, ui->tocRows[(int)rowIdx].depth, ui->tocRtl)) {
        item->isOpenToggled = !item->isOpenToggled;
        logf("TocToggle: '%s' expanded %d\n", item->title, (int)item->IsExpanded());
        gp::Notify(cx);
        return;
    }
    // the native tree toggles a node on a double-click, and orig's TocTreeClick
    // ignores isDblClick: the first click of the pair already navigated
    if (ev->clickCount > 0 && (ev->clickCount % 2) == 0) {
        if (item->child) {
            item->isOpenToggled = !item->isOpenToggled;
        }
        gp::Notify(cx);
        return;
    }
    TocTreeItemClicked(win, item);
    gp::Notify(cx);
}

void SidebarView::OnTocRowDown(SidebarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t rowIdx) {
    if (!IsContextClick(ev->button, ev->modifiers)) {
        return;
    }
    SidebarUI* ui = Ui(self->win);
    ui->tocRightClick = TocRowAt(ui, rowIdx);
    ui->rdownOnRow = true;
    gp::Notify(cx);
}

// ng: gpui's ContextMenu would open from the press; orig's tree shows its menu
// from WM_CONTEXTMENU, when the button comes up
void SidebarView::OnTreeDown(SidebarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t isToc) {
    if (!IsContextClick(ev->button, ev->modifiers)) {
        return;
    }
    gp::WindowStopPropagation(cx);
    SidebarUI* ui = Ui(self->win);
    if (!ui->rdownOnRow) {
        // the empty area under the rows: a menu without the item rows
        if (isToc) {
            ui->tocRightClick = nullptr;
        } else {
            ui->favRightClick = nullptr;
        }
    }
    ui->rdownOnRow = false;
}

// orig's TocContextMenu / FavTreeContextMenu via GetOrSelectTreeItemAtPos: the
// context menu acts on this item so select it for better visual feedback
void SidebarView::OnTreeUp(SidebarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev, int64_t isToc) {
    if (!IsContextClick(ev->button, ev->modifiers)) {
        return;
    }
    MainWindow* win = self->win;
    SidebarUI* ui = Ui(win);
    if (isToc) {
        if (!IsPdfBookmarkSelected(win, ui->tocRightClick)) {
            ClearPdfBookmarkSelection(win);
        }
        if (ui->tocRightClick) {
            SidebarSetTocSelection(win, ui->tocRightClick);
            ui->tocReveal = nullptr;
        }
        ui->tocMenuValid = false;
        OpenPopupMenuAt(cx, ui->tocPopup, ev->x - ui->tocView.x, ev->y - ui->tocView.y);
    } else {
        if (ui->favRightClick) {
            ui->favSel = ui->favRightClick;
        }
        ui->favMenuValid = false;
        OpenPopupMenuAt(cx, ui->favPopup, ev->x - ui->favView.x, ev->y - ui->favView.y);
    }
    AppShellInvalidate(win);
    gp::Notify(cx);
}

bool SidebarContextMenuFromKey(MainWindow* win, gp::Ctx* cx) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    SidebarUI* ui = win ? win->sidebar : nullptr;
    if (!tab || !ui) {
        return false;
    }
    SidebarSlot focused;
    if (!FocusedSlot(win, &focused)) {
        return false;
    }
    SidebarContent content = SlotContent(win, focused);
    // no mouse position when launched via keyboard shortcut
    // use position of selected item to show menu
    if (content == SidebarContent::Bookmarks) {
        for (int i = 0; i < len(ui->tocRows); i++) {
            if (ui->tocRows[i].item != ui->tocSel) {
                continue;
            }
            ui->tocRightClick = ui->tocSel;
            ui->tocMenuValid = false;
            float x = kRowPadL + (float)ui->tocRows[i].depth * kIndentDx + kChevronDx;
            const TocRow& r = ui->tocRows[i];
            OpenPopupMenuAt(cx, ui->tocPopup, ui->tocRtl ? ui->tocView.w - x : x, r.top + r.dy - ui->tocScrollY);
            break;
        }
    } else if (content == SidebarContent::Favorites) {
        for (int i = 0; i < len(ui->favRows); i++) {
            if (ui->favRows[i].item != ui->favSel) {
                continue;
            }
            ui->favRightClick = ui->favSel;
            ui->favMenuValid = false;
            float x = kRowPadL + (float)ui->favRows[i].depth * kIndentDx + kChevronDx;
            OpenPopupMenuAt(cx, ui->favPopup, IsUIRtl() ? ui->favView.w - x : x,
                            (float)(i + 1) * TreeRowDy() - ui->favScrollY);
            break;
        }
    }
    AppShellInvalidate(win);
    return true;
}

// ng: gpui measures text only while painting, so whether a label is cut off
// is estimated from its length (13 px UI font, about 6.5 px a character)
static bool RowLabelTruncated(Str text, int depth, float viewDx, float extraDx) {
    float avail = viewDx - (kRowPadL + (float)depth * kIndentDx + kChevronDx) - 6 - extraDx;
    return (float)Utf8CodepointCount(text) * 6.5f > avail;
}

static gp::Bounds RowBounds(const gp::Bounds& view, float scrollY, int idx) {
    gp::Bounds b = view;
    b.y = view.y + (float)idx * TreeRowDy() - scrollY;
    b.h = TreeRowDy();
    return b;
}

// orig's TocCustomizeTooltip: where a link out of the document goes; and the
// native tree's own tip, the full label of a row that does not fit
void SidebarView::OnTocRowHover(SidebarView* self, gp::Ctx* cx, const gp::HoverEvent* ev, int64_t rowIdx) {
    MainWindow* win = self->win;
    SidebarUI* ui = Ui(win);
    TocItem* item = ev->hovered ? TocRowAt(ui, rowIdx) : nullptr;
    if (!item) {
        HoverTooltipHide(cx);
        return;
    }
    TempStr tip;
    IPageDestination* link = item->dest;
    Kind k = link ? link->GetKind() : nullptr;
    if (link && k != kindDestinationScrollTo && k != kindDestinationNone) {
        Str path = link->GetValue();
        if (len(path) == 0) {
            path = item->title;
        }
        if (len(path) > 0) {
            if (kindDestinationLaunchEmbedded == k || kindDestinationAttachment == k) {
                tip = fmt(Tr("Attachment: %s").s, path);
            } else {
                tip = str::DupTemp(path);
            }
        }
    }
    float pageDx = gSettings->showTocPageNumbers && item->pageNo > 0 ? 40.f : 0.f;
    if (len(tip) == 0 && RowLabelTruncated(item->title, ui->tocRows[(int)rowIdx].depth, ui->tocView.w, pageDx)) {
        tip = str::DupTemp(item->title);
    }
    if (len(tip) == 0) {
        HoverTooltipHide(cx);
        return;
    }
    gp::Bounds rowBounds = ui->tocView;
    rowBounds.y = ui->tocView.y + ui->tocRows[(int)rowIdx].top - ui->tocScrollY;
    rowBounds.h = ui->tocRows[(int)rowIdx].dy;
    HoverTooltipShow(cx, tip, rowBounds);
}

void SidebarView::OnFavRowHover(SidebarView* self, gp::Ctx* cx, const gp::HoverEvent* ev, int64_t rowIdx) {
    SidebarUI* ui = Ui(self->win);
    FavTreeItem* item = ev->hovered ? FavRowAt(ui, rowIdx) : nullptr;
    if (!item || !RowLabelTruncated(item->text, ui->favRows[(int)rowIdx].depth, ui->favView.w, 0)) {
        HoverTooltipHide(cx);
        return;
    }
    HoverTooltipShow(cx, item->text, RowBounds(ui->favView, ui->favScrollY, (int)rowIdx));
}

void SidebarView::OnTocScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    Ui(self->win)->tocScrollY = ev->offsetY;
    gp::Notify(cx);
}

void SidebarView::OnTocFilter(SidebarView* self, gp::Ctx* cx, const gp::InputEvent* ev) {
    if (ev->kind != gp::InputEventKind::Change) {
        return;
    }
    TocFilterChanged(self->win);
    gp::Notify(cx);
}

void SidebarView::OnTocClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    ToggleTocBox(self->win);
    gp::Notify(cx);
}

void SidebarView::OnTocLocate(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    ExpandTocToCurrentPage(self->win);
    gp::Notify(cx);
}

void SidebarView::OnTocAction(SidebarView* self, gp::Ctx* cx, const gp::ActionEvent* ev) {
    MainWindow* win = self->win;
    TocContextMenuCommand(win, Ui(win)->tocRightClick, (int)ev->arg);
    gp::Notify(cx);
}

void SidebarView::OnFavRowClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t rowIdx) {
    MainWindow* win = self->win;
    SidebarUI* ui = Ui(win);
    FavTreeItem* item = FavRowAt(ui, rowIdx);
    if (!item) {
        return;
    }
    ui->favSel = item;
    // Parent rows with children: leave expand/collapse to the tree; only
    // navigate when the click is a leaf (or a single-favorite file row).
    // The tree toggles from its +/- box and on a double-click
    if (len(item->children) > 0) {
        bool isDblClick = ev->clickCount > 0 && (ev->clickCount % 2) == 0;
        if (isDblClick || ClickOnChevron(ev, ui->favRows[(int)rowIdx].depth, IsUIRtl())) {
            item->isExpanded = !item->isExpanded;
        }
        gp::Notify(cx);
        return;
    }
    GoToFavForTreeItem(win, item);
    gp::Notify(cx);
}

void SidebarView::OnFavRowDown(SidebarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t rowIdx) {
    if (!IsContextClick(ev->button, ev->modifiers)) {
        return;
    }
    SidebarUI* ui = Ui(self->win);
    ui->favRightClick = FavRowAt(ui, rowIdx);
    ui->rdownOnRow = true;
    gp::Notify(cx);
}

void SidebarView::OnFavScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    Ui(self->win)->favScrollY = ev->offsetY;
    gp::Notify(cx);
}

void SidebarView::OnFavFilter(SidebarView* self, gp::Ctx* cx, const gp::InputEvent* ev) {
    if (ev->kind != gp::InputEventKind::Change) {
        return;
    }
    FavFilterChanged(self->win);
    gp::Notify(cx);
}

// orig's OnCloseClick: hides the panel; on the Favorites tab, closes the tab
void SidebarView::OnFavClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    MainWindow* win = self->win;
    WindowTab* tab = win->CurrentTab();
    if (tab && tab->IsFavoritesTab()) {
        if (WindowTab* favTab = FindFavoritesTab(win)) {
            CloseTab(favTab, false);
        }
        gp::Notify(cx);
        return;
    }
    ToggleFavorites(win);
    gp::Notify(cx);
}

void SidebarView::OnFavAction(SidebarView* self, gp::Ctx* cx, const gp::ActionEvent* ev) {
    MainWindow* win = self->win;
    FavContextMenuCommand(win, Ui(win)->favRightClick, (int)ev->arg);
    gp::Notify(cx);
}

// orig's OnFavSplitterMove: the bookmarks pane ends where the cursor is
void SidebarView::OnFavSplitter(SidebarView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    int contentDy = win->canvasRc.dy;
    int tocDy = (int)ev->event.y - win->canvasRc.y;
    tocDy = limitValue(tocDy, kTocMinDy, std::max(kTocMinDy, contentDy - kTocMinDy));
    if (tocDy == gSettings->tocDy) {
        return;
    }
    logf("OnFavSplitter: tocDy %d\n", tocDy);
    gSettings->tocDy = tocDy;
    gp::Notify(cx);
}

// the splitter between the middle and bottom panes sets the middle one's height
void SidebarView::OnMiddleSplitter(SidebarView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    int contentDy = win->canvasRc.dy;
    int tocDy = TopPaneDy(win);
    int restDy = contentDy - tocDy - kSplitterDy;
    int middleDy = (int)ev->event.y - win->canvasRc.y - tocDy - kSplitterDy;
    middleDy = limitValue(middleDy, kTocMinDy, std::max(kTocMinDy, restDy - kTocMinDy));
    if (middleDy == gSettings->sidebarMiddleDy) {
        return;
    }
    gSettings->sidebarMiddleDy = middleDy;
    gp::Notify(cx);
}

void SidebarView::OnFavSplitterDone(SidebarView*, gp::Ctx* cx, const gp::MouseUpEvent*) {
    logf("OnFavSplitterDone: tocDy %d\n", gSettings->tocDy);
    ScheduleSaveSettings();
    gp::Notify(cx);
}

void SidebarView::OnThumbClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t pageNo) {
    DisplayModel* dm = self->win->AsFixed();
    if (!dm || pageNo < 1 || pageNo > dm->PageCount()) {
        return;
    }
    SidebarUI* ui = Ui(self->win);
    if ((ev->modifiers.Secondary() || ev->modifiers.shift) && CanRecognizePages(self->win->CurrentTab())) {
        if (!len(ui->thumbOcrPages) && ui->thumbSelectedPage > 0) {
            ui->thumbOcrAnchor = ui->thumbSelectedPage;
            VecAppend(ui->thumbOcrPages, ui->thumbSelectedPage);
        }
        SelectOcrThumbnail(ui->thumbOcrPages, ui->thumbOcrAnchor, (int)pageNo, ev->modifiers.shift,
                           ev->modifiers.Secondary());
        gp::Notify(cx);
        return;
    }
    VecClear(ui->thumbOcrPages);
    ui->thumbOcrAnchor = (int)pageNo;
    dm->GoToPage((int)pageNo, 0, true);
    ui->thumbSelectedPage = (int)pageNo;
    ui->thumbSelectionPinned = true;
    ui->thumbRevealPage = (int)pageNo;
    gp::Notify(cx);
}

static uint32_t ActThumbOcr() {
    static uint32_t id = gp::ActionOf(GStrL("sumatra::ThumbOcr"));
    return id;
}

static uint32_t ActThumbRedoOcr() {
    static uint32_t id = gp::ActionOf(GStrL("sumatra::ThumbRedoOcr"));
    return id;
}

void SidebarView::OnThumbOcr(SidebarView* self, gp::Ctx*, const gp::ActionEvent* ev) {
    auto* ui = Ui(self->win);
    if (self->win->AsFixed() != ui->thumbOcrDoc) {
        return;
    }
    int page = (int)ev->arg;
    Vec<int> pages;
    if (VecContains(ui->thumbOcrPages, page)) {
        pages = ui->thumbOcrPages;
    } else {
        VecAppend(pages, page);
    }
    auto mode = ev->action == ActThumbRedoOcr() ? OcrPageMode::Redo : OcrPageMode::Add;
    RecognizeTextOnPages(self->win, pages, {}, mode);
}

void SidebarView::OnThumbScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    Ui(self->win)->thumbScrollY = ev->offsetY;
    gp::Notify(cx);
}

void SidebarView::OnThumbClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    SidebarToggleThumbnails(self->win);
    gp::Notify(cx);
}

void SidebarView::OnPanelView(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t arg) {
    SidebarSlot slot = (SidebarSlot)(arg >> 3);
    SidebarContent content = (SidebarContent)(arg & 7);
    if (!ContentAvailable(self->win, content)) {
        return;
    }
    SetPanelContent(self->win, slot, content);
    if (content == SidebarContent::Bookmarks) {
        LoadTocTree(self->win);
    } else if (content == SidebarContent::Favorites) {
        PopulateFavTreeIfNeeded(self->win);
    }
    ScheduleSaveSettings();
    gp::Notify(cx);
}

// --- building ---------------------------------------------------------------

static gpc::PopupMenu* PopupFromModel(gp::Ctx* cx, MenuModel* model, Str id, uint32_t action) {
    gpc::PopupMenu* menu = gpc::PopupMenu::New(cx, GpuiDup(cx->a, id))->MinW(200);
    for (const MenuItemModel& it : model->items) {
        if (it.separator) {
            menu->Separator();
            continue;
        }
        menu->MenuWithAction(GpuiDup(cx->a, it.title), action, (intptr_t)it.cmdId);
        menu->Disabled(it.disabled);
        menu->Checked(it.checked);
    }
    return menu;
}

static gp::El* PaneHeader(MainWindow* win, gp::Ctx* cx, bool selectors, SidebarSlot slot, Str title, Str closeId,
                          gp::Listener onClose) {
    const gp::Theme& th = gp::ThemeNow(cx->app);
    SidebarApplyDpi(win);
    int iconPx = Ui(win)->viewIconPx;
    gp::El* row = gp::Div(cx->a)
                      ->FlexRowDir(cx->app)
                      ->W(gp::kFill)
                      ->H(std::max(kPaneHeaderDy, (float)iconPx))
                      ->Shrink0()
                      ->ItemsCenter()
                      ->PadX(6)
                      ->Gap(4);
    if (selectors) {
        SidebarContent selected = SlotContent(win, slot);
        int slotIdx = (int)slot;
        SidebarContent contents[] = {SidebarContent::Bookmarks, SidebarContent::Thumbnails, SidebarContent::Favorites,
                                     SidebarContent::Signatures, SidebarContent::Layers};
        gp::IconName icons[] = {gp::IconName::BookOpen, gp::IconName::GalleryVerticalEnd, gp::IconName::Star,
                                gp::IconName::None, gp::IconName::Eye};
        Str tips[] = {Tr("Bookmarks"), Tr("Thumbnails"), Tr("Favorites"), Tr("Signatures"), Tr("Layers")};
        for (int i = 0; i < dimofi(contents); i++) {
            // Signatures and Layers are about the document: only in its panel,
            // only when it has them
            bool docOnly = contents[i] == SidebarContent::Signatures || contents[i] == SidebarContent::Layers;
            if (docOnly && (slot != SidebarSlot::Top || !ContentAvailable(win, contents[i]))) {
                continue;
            }
            int64_t arg = (slotIdx << 3) | (int)contents[i];
            // gpui has no signature icon: orig's
            gpc::ButtonIcon* icon = nullptr;
            if (contents[i] == SidebarContent::Signatures) {
                icon = gpc::ButtonIcon::New(
                    cx, gpc::Icon::New(cx, gp::IconName::None)->Data(ToGpui(Str(gIconSidebarSignatures))));
            } else {
                icon = gpc::ButtonIcon::New(cx, icons[i]);
            }
            auto* button = gpc::Button::New(cx, GpuiDup(cx->a, fmt("sidebar-view-%d-%d", slotIdx, i)))
                               ->Icon(icon)
                               ->Ghost()
                               ->Compact()
                               ->WithSize(gp::UiSize::XSmall)
                               ->Size((float)iconPx)
                               ->Selected(selected == contents[i])
                               ->Disabled(!ContentAvailable(win, contents[i]))
                               ->Tooltip(ToGpui(tips[i]))
                               ->OnClick(gp::ListenTo(Ui(win)->view, &SidebarView::OnPanelView, arg));
            row->Child(button->IntoEl()->BoundsOut(&Ui(win)->viewIconBounds[slotIdx][i]));
        }
        row->Child(gp::Div(cx->a)->Flex1());
        if (selected == SidebarContent::Bookmarks) {
            auto* locate = gpc::Button::New(cx, GpuiDup(cx->a, fmt("toc-locate-%d", slotIdx)))
                               ->Icon(gpc::ButtonIcon::New(
                                   cx, gpc::Icon::New(cx, gp::IconName::None)->Data(ToGpui(Str(gIconCurrentLocation)))))
                               ->Ghost()
                               ->Compact()
                               ->WithSize(gp::UiSize::XSmall)
                               ->Size((float)iconPx)
                               ->Disabled(!ContentAvailable(win, SidebarContent::Bookmarks))
                               ->Tooltip(ToGpui(Tr("Expand to Current Page")))
                               ->OnClick(gp::ListenTo(Ui(win)->view, &SidebarView::OnTocLocate));
            row->Child(locate->IntoEl()->BoundsOut(&Ui(win)->locateBounds));
        }
    } else {
        row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, title))
                       ->Font(12)
                       ->Bold()
                       ->Fg(th.mutedFg)
                       ->Flex1()
                       ->TextStart(cx->app)
                       ->Truncate());
    }
    row->Child(gpc::Button::New(cx, GpuiDup(cx->a, closeId))
                   ->Icon(gp::IconName::Close)
                   ->Ghost()
                   ->Compact()
                   ->WithSize(gp::UiSize::XSmall)
                   ->Size((float)iconPx)
                   ->Tooltip(ToGpui(Tr("Close")))
                   ->OnClick(onClose)
                   ->IntoEl());
    return row;
}

// scroll `scrollY` so that row `idx` is inside the viewport
static float ScrollToRow(float scrollY, float viewH, int idx, int nRows) {
    if (idx < 0 || viewH <= 0) {
        return scrollY;
    }
    return gp::VirtualListScrollToRow(nRows, TreeRowDy(), idx, scrollY, viewH, gp::ScrollStrategy::Top);
}

// a row's expand / collapse marker; the row's own click handler decides whether
// the click landed on it (see ClickOnChevron)
// orig's ResolveTreeFilterItemColors: the selected row of a focused tree is
// the system highlight; selected but unfocused (and a multi-match "current
// page" row) is a subtle accent of the tree background
static void TreeRowColors(bool isSelected, bool hasFocus, Color* bgOut, Color* txtOut) {
    if (isSelected && hasFocus) {
        *bgOut = SysHighlightBgColor();
        *txtOut = SysHighlightTextColor();
        return;
    }
    *txtOut = ThemeWindowTextColor();
    if (isSelected) {
        *bgOut = AccentColor(ThemeControlBackgroundColor(), 40);
        return;
    }
    *bgOut = kColorUnset;
}

// the Explorer theme's hot-tracked item (TVS_TRACKSELECT). Its light blue is
// a fixed color of the visual style; other themes get an accent of their own
// background instead of a light bar under light text
static Color TreeRowHotColor() {
    if (IsCurrentThemeDefault()) {
        return MkRgb(0xe5, 0xf3, 0xff);
    }
    return AccentColor(ThemeControlBackgroundColor(), 20);
}

static gp::El* TreeRow(gp::Ctx* cx, int depth, bool rtl) {
    float indent = kRowPadL + (float)depth * kIndentDx;
    gp::El* row = gp::Div(cx->a)->W(gp::kFill)->ItemsCenter();
    return rtl ? row->FlexRowReverse()->PadR(indent)->PadL(6) : row->FlexRow()->PadL(indent)->PadR(6);
}

// The hover background runs from the label to the trailing edge, leaving the chevron clear.
static gp::El* TreeRowLabelBox(gp::Ctx* cx, gp::El* row, Color bg, bool rtl) {
    gp::El* box = gp::Div(cx->a)->Flex1()->MinW(0)->H(gp::kFill)->ItemsCenter()->PadX(2);
    if (rtl) {
        box->FlexRowReverse()->TextRight();
    } else {
        box->FlexRow();
    }
    if (bg != kColorUnset) {
        row->Bg(ToGpui(bg));
    } else {
        box->HoverBg(ToGpui(TreeRowHotColor()));
    }
    return box;
}

// orig's tree has the Explorer visual style (SetWindowTheme(hwnd, L"Explorer")),
// whose expand glyph on Windows 10 / 11 is a chevron in the text color: ">"
// collapsed, "v" expanded. gpui's chevron icons at 16 px are that size
static gp::El* RowChevron(gp::Ctx* cx, bool hasChildren, bool expanded, Color col, bool rtl) {
    gp::El* box = gp::Div(cx->a)->W(kChevronDx)->H(TreeRowDy())->Shrink0()->ItemsCenter()->PadL(1);
    if (!hasChildren) {
        return box;
    }
    gp::IconName ic =
        expanded ? gp::IconName::ChevronDown : (rtl ? gp::IconName::ChevronLeft : gp::IconName::ChevronRight);
    box->Child(gp::IconEl(cx->a, ic, 16)->Fg(ToGpui(col)));
    return box;
}

struct SidebarThumbTask {
    SidebarThumbCache* cache = nullptr;
    int pageNo = 0;
    Pixmap* bitmap = nullptr;
};

struct SidebarThumbWorker {
    SidebarThumbCache* cache = nullptr;
    Vec<int> pages;
    Vec<Location> locs;
    int next = 0; // pages[next] is rendered next
};

// in the colors the view shows the page in: page colors, Invert Colors,
// grayscale (#6681)
Pixmap* RenderPageThumb(EngineBase* engine, int pageNo, Location loc, int rotation) {
    int boxPage = loc.IsValid() && engine->isReflowable ? 1 : pageNo;
    RectF pageRect = engine->PageMediabox(boxPage);
    if (pageRect.IsEmpty()) {
        return nullptr;
    }
    pageRect = engine->Transform(pageRect, boxPage, 1.0f, rotation);
    if (pageRect.dx <= 0 || pageRect.dy <= 0) {
        return nullptr;
    }
    float zoom = (float)kThumbDx / pageRect.dx;
    pageRect.dy = std::min(pageRect.dy, (float)kThumbDy / zoom);
    pageRect = engine->Transform(pageRect, boxPage, 1.0f, rotation, true);
    RenderPageArgs args(pageNo, zoom, rotation, &pageRect, RenderTarget::View);
    args.loc = loc;
    Pixmap* bmp = gRenderCache ? gRenderCache->RenderInViewColors(engine, args) : engine->RenderPage(args);
    return PixmapToBgr(bmp);
}

static void FinishSidebarThumb(SidebarThumbTask* task) {
    SidebarThumbCache* cache = task->cache;
    int idx = task->pageNo - 1;
    if (!cache->job.IsDetached() && idx >= 0 && idx < len(cache->thumbs)) {
        SidebarThumb& thumb = cache->thumbs[idx];
        if (task->bitmap) {
            FreePixmap(thumb.bitmap);
            thumb.bitmap = task->bitmap;
            task->bitmap = nullptr;
            if (thumb.img) {
                gp::RenderImageRelease(thumb.img);
                thumb.img = nullptr;
            }
        } else {
            thumb.failed = true;
        }
        AppShellInvalidate(cache->win);
    }
    FreePixmap(task->bitmap);
    delete task;
}

static void FinishSidebarWorker(SidebarThumbCache* cache) {
    if (cache->job.Finish()) {
        DeleteThumbCache(cache);
        return;
    }
    AppShellInvalidate(cache->win);
}

// Without threads (see kUiSliceMs) this runs in slices, each posting the next
static void RenderSidebarThumbs(SidebarThumbWorker* worker) {
    SidebarThumbCache* cache = worker->cache;
    u64 sliceStart = GetTickCount64();
    while (cache->renderEngine && worker->next < len(worker->pages)) {
        if (cache->job.IsCanceled()) {
            break;
        }
        if (!kHasThreads && GetTickCount64() - sliceStart >= (u64)kUiSliceMs) {
            uitask::Post(MkFunc0<SidebarThumbWorker>(RenderSidebarThumbs, worker), "SidebarThumbnailRender");
            return;
        }
        int i = worker->next++;
        auto* task = new SidebarThumbTask;
        task->cache = cache;
        task->pageNo = worker->pages[i];
        task->bitmap = RenderPageThumb(cache->renderEngine, task->pageNo, worker->locs[i], cache->rotation);
        uitask::Post(MkFunc0<SidebarThumbTask>(FinishSidebarThumb, task));
    }
    uitask::Post(MkFunc0<SidebarThumbCache>(FinishSidebarWorker, cache));
    delete worker;
}

static SidebarThumbCache* EnsureThumbCache(MainWindow* win) {
    SidebarUI* ui = Ui(win);
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        DetachThumbCache(ui);
        return nullptr;
    }
    int rotation = dm->GetRotation();
    int pageCount = dm->PageCount();
    SidebarThumbCache* cache = ui->thumbCache;
    if (cache && (cache->owner != dm || cache->rotation != rotation || len(cache->thumbs) != pageCount)) {
        DetachThumbCache(ui);
        cache = nullptr;
    }
    if (cache) {
        return cache;
    }
    cache = new SidebarThumbCache;
    cache->owner = dm;
    cache->win = win;
    cache->rotation = rotation;
    cache->renderEngine = dm->GetEngine();
    cache->renderEngine->AddRef();
    for (int i = 0; i < pageCount; i++) {
        VecAppend(cache->thumbs, SidebarThumb{});
    }
    ui->thumbCache = cache;
    return cache;
}

static void StartSidebarThumbs(MainWindow* win, int firstPage, int lastPage) {
    SidebarThumbCache* cache = EnsureThumbCache(win);
    DisplayModel* dm = win->AsFixed();
    if (!cache || !dm || cache->job.IsRunning()) {
        return;
    }
    auto* worker = new SidebarThumbWorker;
    EngineBase* engine = dm->GetEngine();
    firstPage = limitValue(firstPage, 1, dm->PageCount());
    lastPage = limitValue(lastPage, firstPage, dm->PageCount());
    for (int pageNo = firstPage; pageNo <= lastPage; pageNo++) {
        SidebarThumb& thumb = cache->thumbs[pageNo - 1];
        if (thumb.bitmap || thumb.failed) {
            continue;
        }
        VecAppend(worker->pages, pageNo);
        VecAppend(worker->locs, engine->LocationFromPageNo(pageNo));
    }
    if (len(worker->pages) == 0) {
        delete worker;
        return;
    }
    worker->cache = cache;
    cache->job.Start();
    auto fn = MkFunc0<SidebarThumbWorker>(RenderSidebarThumbs, worker);
    if (kHasThreads) {
        RunAsync(fn, StrL("SidebarThumbnailRender"));
    } else {
        uitask::Post(fn, "SidebarThumbnailRender");
    }
}

// the page colors changed: drop the thumbnails, painting renders them again
void SidebarRefreshThumbnails(MainWindow* win) {
    if (win && win->sidebar) {
        DetachThumbCache(win->sidebar);
    }
}

void SidebarRefreshThumbnailPage(MainWindow* win, int pageNo) {
    SidebarUI* ui = win ? win->sidebar : nullptr;
    SidebarThumbCache* cache = ui ? ui->thumbCache : nullptr;
    int idx = pageNo - 1;
    if (!cache || idx < 0 || idx >= len(cache->thumbs)) {
        return;
    }
    if (cache->job.IsRunning()) {
        DetachThumbCache(ui);
        return;
    }
    SidebarThumb& thumb = cache->thumbs[idx];
    FreePixmap(thumb.bitmap);
    thumb.bitmap = nullptr;
    if (thumb.img) {
        gp::RenderImageRelease(thumb.img);
        thumb.img = nullptr;
    }
    thumb.failed = false;
    StartSidebarThumbs(win, pageNo, pageNo);
}

static gp::ImageLoadState SidebarThumbLoad(gp::PaintApp* pa, void* user, gp::RenderImage** imgOut) {
    auto* thumb = (SidebarThumb*)user;
    if (!thumb->img && thumb->bitmap) {
        thumb->img = RenderImageFromPixmap(pa, thumb->bitmap);
    }
    *imgOut = thumb->img;
    return thumb->img ? gp::ImageLoadState::Ready : gp::ImageLoadState::Loading;
}

static gp::El* BuildThumbPane(MainWindow* win, gp::Ctx* cx, SidebarSlot slot) {
    SidebarUI* ui = Ui(win);
    DisplayModel* dm = win->AsFixed();
    const gp::Theme& th = gp::ThemeNow(cx->app);
    gp::El* pane = gp::Div(cx->a)->FlexCol()->SizeFull()->Bg(th.tokens.sidebar);
    pane->Child(PaneHeader(win, cx, true, slot, Tr("Thumbnails"), StrL("thumb-close"),
                           gp::ListenTo(ui->view, &SidebarView::OnThumbClose)));
    if (!dm) {
        return pane;
    }
    if (ui->thumbOcrDoc != dm) {
        ui->thumbOcrDoc = dm;
        VecClear(ui->thumbOcrPages);
        ui->thumbOcrAnchor = 0;
    }
    bool canOcr = CanRecognizePages(win->CurrentTab());
    SidebarThumbCache* cache = EnsureThumbCache(win);
    int pageCount = dm->PageCount();
    VecResize(ui->thumbBounds, pageCount);
    for (int i = 0; i < pageCount; i++) {
        ui->thumbBounds[i] = {};
    }
    int currentPage = dm->CurrentPageNo();
    int cols = (win->sidebarDx - kThumbGap) / (kThumbDx + kThumbGap);
    cols = limitValue(cols, 1, kThumbMaxCols);
    int rows = (pageCount + cols - 1) / cols;
    float rowDy = (float)(kThumbDy + kThumbGap);
    bool keepSelected = ui->thumbSelectionPinned && dm->PageVisible(ui->thumbSelectedPage);
    if (!keepSelected && ui->thumbSelectedPage != currentPage) {
        ui->thumbSelectedPage = currentPage;
        ui->thumbRevealPage = currentPage;
        ui->thumbSelectionPinned = false;
    }
    float viewH = ui->thumbView.h > 0 ? ui->thumbView.h : 400;
    if (ui->thumbRevealPage > 0) {
        int row = (ui->thumbRevealPage - 1) / cols;
        float maxScroll = std::max(0.f, (float)rows * rowDy - viewH);
        ui->thumbScrollY = std::max(0.f, std::min((float)row * rowDy - (viewH - rowDy) / 2, maxScroll));
        ui->thumbRevealPage = 0;
    }
    int firstRow = std::max(0, (int)(ui->thumbScrollY / rowDy) - 1);
    int endRow = std::min(rows, (int)((ui->thumbScrollY + viewH) / rowDy) + 2);
    gp::El* grid = gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Gap((float)kThumbGap)->Pad((float)kThumbGap);
    if (firstRow > 0) {
        grid->Child(gp::Div(cx->a)->H((float)firstRow * rowDy)->Shrink0());
    }
    for (int row = firstRow; row < endRow; row++) {
        gp::El* rowEl = gp::Div(cx->a)->FlexRow()->Gap((float)kThumbGap)->JustifyCenter()->Shrink0();
        for (int col = 0; col < cols; col++) {
            int pageNo = row * cols + col + 1;
            if (pageNo > pageCount) {
                break;
            }
            SidebarThumb* thumb = cache ? &cache->thumbs[pageNo - 1] : nullptr;
            gp::El* cell = gp::Div(cx->a)
                               ->FlexCol()
                               ->W((float)kThumbDx)
                               ->H((float)kThumbDy)
                               ->Shrink0()
                               ->ItemsCenter()
                               ->JustifyCenter()
                               ->Bg(gp::Rgba{0xff, 0xff, 0xff, 0xff})
                               ->PathClick(GpuiDup(cx->a, fmt("sidebar-thumb-%d", pageNo)))
                               ->BoundsOut(&ui->thumbBounds[pageNo - 1])
                               ->OnClick(gp::ListenTo(ui->view, &SidebarView::OnThumbClick, (intptr_t)pageNo));
            bool selected =
                len(ui->thumbOcrPages) ? VecContains(ui->thumbOcrPages, pageNo) : pageNo == ui->thumbSelectedPage;
            if (selected) {
                cell->Border(3, gp::Rgba{0, 120, 215, 0xff});
            }
            if (thumb && thumb->bitmap) {
                gp::ImageSource src = gp::ImageSource::FromCustom(SidebarThumbLoad, thumb);
                cell->Child(gp::ImageEl(cx->a, src, GStrL(""))->SizeFull()->ObjectFitMode(gp::ObjectFit::Contain));
            }
            cell->Child(gp::TextEl(cx->a, GpuiDup(cx->a, fmt("%d", pageNo)))
                            ->Font(12)
                            ->Fg(th.foreground)
                            ->Bg(th.tokens.background)
                            ->Radius(8)
                            ->PadX(6)
                            ->Absolute()
                            ->Bottom(4));
            if (canOcr) {
                auto* menu = gpc::PopupMenu::New(cx, GpuiDup(cx->a, fmt("thumb-ocr-menu-%d", pageNo)))->MinW(240);
                menu->MenuWithAction(ToGpui(Tr("Recognize Text on Selected Pages")), ActThumbOcr(), pageNo);
                menu->MenuWithAction(ToGpui(Tr("Redo OCR on Selected Pages")), ActThumbRedoOcr(), pageNo);
                auto* context = BuildContextMenu(gpc::ContextMenu::New(cx, GpuiDup(cx->a, fmt("thumb-ocr-%d", pageNo)))
                                                     ->Child(cell)
                                                     ->Menu(TrackPopup(cx, menu)));
                context->OnAction(ActThumbOcr(), gp::ListenTo(ui->view, &SidebarView::OnThumbOcr));
                context->OnAction(ActThumbRedoOcr(), gp::ListenTo(ui->view, &SidebarView::OnThumbOcr));
                cell = context;
            }
            rowEl->Child(cell);
        }
        grid->Child(rowEl);
    }
    if (endRow < rows) {
        grid->Child(gp::Div(cx->a)->H((float)(rows - endRow) * rowDy)->Shrink0());
    }
    gp::El* scroll = gp::Div(cx->a)
                         ->Id(GStrL("page-thumbnails"))
                         ->TrackFocus(SlotFocus(ui, slot))
                         ->FocusOnPress()
                         ->TabStop(false)
                         ->FocusRing()
                         ->FlexCol()
                         ->Flex1()
                         ->W(gp::kFill)
                         ->MinH(0)
                         ->ScrollY(ui->thumbScrollY)
                         ->ScrollFromPath()
                         ->OnScroll(gp::ListenTo(ui->view, &SidebarView::OnThumbScroll))
                         ->BoundsOut(&ui->thumbView)
                         ->Child(grid);
    pane->Child(scroll);
    int firstPage = firstRow * cols + 1;
    int lastPage = std::min(pageCount, endRow * cols);
    StartSidebarThumbs(win, firstPage, lastPage);
    return pane;
}

// The thumbnail pane as orig's TestSidebarThumbnails line: frame hwnd, whether
// thumbnails show, the highlighted page, and each cell in frame-client pixels.
TempStr SidebarThumbnailsResultTemp(int* exitCodeOut) {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!win) {
        if (exitCodeOut) {
            *exitCodeOut = 2;
        }
        return StrL("NOTREADY no-window");
    }
    DisplayModel* dm = win->AsFixed();
    SidebarUI* ui = win->sidebar;
    int pageCount = dm ? dm->PageCount() : 0;
    int current = ui ? ui->thumbSelectedPage : 0;
    int rendered = 0;
    if (ui && ui->thumbCache) {
        for (SidebarThumb& thumb : ui->thumbCache->thumbs) {
            if (thumb.bitmap) {
                rendered++;
            }
        }
    }
    bool showing = SidebarContentVisible(win, SidebarContent::Thumbnails);
    float s = CanvasScale(win);
    if (s <= 0.f) {
        s = 1.f;
    }
    SidebarSlot thumbsSlot;
    bool ring = ShownSlot(win, SidebarContent::Thumbnails, &thumbsSlot) && SidebarPanelHasFocus(win, thumbsSlot);
    int hwnd = 0;
#if OS_WIN
    hwnd = (int)(intptr_t)AppShellNativeHwnd(win);
#endif
    str::Builder sb;
    sb.Append(fmt("hwnd=%d thumbnails=%d count=%d current=%d rendered=%d ring=%d", hwnd, showing ? 1 : 0, pageCount,
                  current, rendered, ring ? 1 : 0));
    SidebarContent icons[] = {SidebarContent::Bookmarks, SidebarContent::Thumbnails, SidebarContent::Favorites};
    bool panelVis[] = {win->uiState.tocVisible, win->uiState.middleVisible, win->uiState.favVisible};
    SidebarSlot slots[] = {SidebarSlot::Top, SidebarSlot::Middle, SidebarSlot::Bottom};
    Str panelName[] = {StrL("top"), StrL("middle"), StrL("bottom")};
    SidebarContent panelContent[3];
    for (int p = 0; p < 3; p++) {
        panelContent[p] = SlotContent(win, slots[p]);
    }
    for (int p = 0; p < 3; p++) {
        sb.Append(fmt(" %s=%d,%d,%s,", panelName[p], hwnd, panelVis[p] ? 1 : 0, SidebarContentToStr(panelContent[p])));
        for (int i = 0; i < 3; i++) {
            sb.Append(fmt("%d", ContentAvailable(win, icons[i]) ? 1 : 0));
        }
        sb.Append(StrL(","));
        for (int i = 0; i < 3; i++) {
            sb.Append(fmt("%d", panelContent[p] == icons[i] ? 1 : 0));
        }
        sb.Append(StrL(":"));
        for (int i = 0; i < 3; i++) {
            gp::Bounds b = panelVis[p] && ui ? ui->viewIconBounds[p][i] : gp::Bounds{};
            int x = (int)(b.x / s + 0.5f);
            int y = (int)(b.y / s + 0.5f);
            int dx = (int)((b.x + b.w) / s + 0.5f) - x;
            int dy = (int)((b.y + b.h) / s + 0.5f) - y;
            sb.Append(fmt(i == 0 ? "%d,%d,%d,%d" : ";%d,%d,%d,%d", x, y, dx, dy));
        }
    }
    sb.Append(StrL(" rects="));
    int n = (showing && ui) ? std::min(pageCount, len(ui->thumbBounds)) : 0;
    for (int pageNo = 1; pageNo <= n; pageNo++) {
        gp::Bounds b = ui->thumbBounds[pageNo - 1];
        int x = (int)(b.x / s + 0.5f);
        int y = (int)(b.y / s + 0.5f);
        int dx = (int)((b.x + b.w) / s + 0.5f) - x;
        int dy = (int)((b.y + b.h) / s + 0.5f) - y;
        sb.Append(fmt("%d:%d,%d,%d,%d;", pageNo, x, y, dx, dy));
    }
    bool canLocate = ui && panelVis[0] && panelContent[0] == SidebarContent::Bookmarks;
    gp::Bounds lb = canLocate ? ui->locateBounds : gp::Bounds{};
    sb.Append(fmt(" locate=%d,%d,%d,%d", (int)(lb.x / s + 0.5f), (int)(lb.y / s + 0.5f), (int)(lb.w / s + 0.5f),
                  (int)(lb.h / s + 0.5f)));
    sb.Append(StrL(" selectedPages="));
    if (ui) {
        for (int page : ui->thumbOcrPages) {
            sb.Append(fmt("%d,", page));
        }
    }
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(sb);
}

// the bookmark rows, for tests: "OK rowDy=18 width=240 wrap=1 laidOutDx=240", then
// "row y=0 dy=36 title=..." each (#1139)
TempStr TocRowsResultTemp(int* exitCodeOut) {
    *exitCodeOut = 2;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    SidebarUI* ui = win ? Ui(win) : nullptr;
    if (!ui || len(ui->tocRows) == 0) {
        return str::DupTemp(StrL("NOTREADY no-toc\n"));
    }
    *exitCodeOut = 0;
    str::Builder out;
    int wrap = gSettings->tocWrapText ? 1 : 0;
    // laidOutDx: the width the rows were laid out for; the first frame lays
    // them out before the pane has one
    out.Append(fmt("OK rowDy=%d width=%d wrap=%d laidOutDx=%d origin=%d,%d\n", (int)TreeRowDy(), (int)ui->tocView.w,
                   wrap, (int)ui->tocLayoutKey.viewDx, (int)ui->tocView.x, (int)(ui->tocView.y - ui->tocScrollY)));
    for (const TocRow& r : ui->tocRows) {
        out.Append(fmt("row y=%d dy=%d title=%s\n", (int)r.top, (int)r.dy, r.item->title));
    }
    return ToStrTemp(out);
}

static PdfBookmarkEdit BookmarkDropZone(float fraction) {
    if (fraction < 0.25f) {
        return PdfBookmarkEdit::MoveBefore;
    }
    return fraction >= 0.75f ? PdfBookmarkEdit::MoveAfter : PdfBookmarkEdit::MoveInto;
}

void SidebarView::OnBookmarkDrag(SidebarView* self, gp::Ctx* cx, const gp::DragMoveEvent*) {
    AppShellInvalidate(self->win);
    gp::Notify(cx);
}

void SidebarView::OnBookmarkDrop(SidebarView* self, gp::Ctx* cx, const gp::DropEvent* ev, int64_t idx) {
    auto* ui = Ui(self->win);
    auto* source = TocRowAt(ui, ev->drag.ix);
    if (source && source == ev->drag.data && ev->el.h > 0) {
        auto edit = BookmarkDropZone((ev->y - ev->el.y) / ev->el.h);
        DropPdfBookmark(self->win, source, TocRowAt(ui, idx), edit);
        gp::Notify(cx);
    }
}

struct TocRowsUser {
    MainWindow* win = nullptr;
    SidebarUI* ui = nullptr;
    gp::Listener click = {};
    gp::Listener down = {};
    gp::Listener hover = {};
    gp::Listener drop = {};
    gp::Listener drag = {};
    TocItem* source = nullptr;
    bool hasFocus = false;
};

static gp::El* TocListRow(void* user, gp::Ctx* cx, int i) {
    auto* u = (TocRowsUser*)user;
    SidebarUI* ui = u->ui;
    if (!ui || i < 0 || i >= len(ui->tocRows)) {
        return nullptr;
    }
    MainWindow* win = u->win;
    TocItem* item = ui->tocRows[i].item;
    int depth = ui->tocRows[i].depth;
    float rowDy = ui->tocRows[i].dy;
    bool isWrapped = rowDy > TreeRowDy();
    bool isSel = len(win->tocBookmarkSelection) ? IsPdfBookmarkSelected(win, item) : item == ui->tocSel;
    bool isMatch = TocItemIsMultiHighlight(win, item);
    gp::El* row = TreeRow(cx, depth, ui->tocRtl)
                      ->H(rowDy)
                      ->PathClick(GpuiDup(cx->a, fmt("toc-row-%d", i)))
                      ->Cursor(gp::CursorKind::Pointer)
                      ->OnClick(gp::ListenerArg(u->click, i))
                      ->OnMouseDown(gp::ListenerArg(u->down, i))
                      ->OnHover(gp::ListenerArg(u->hover, i));
    if (u->drag.IsValid() && item->id > 0) {
        row->OnDrag(GStrL("pdf-bookmark"), i, item)
            ->OnDragMove(u->drag)
            ->OnDrop(GStrL("pdf-bookmark"), gp::ListenerArg(u->drop, i));
        float y = cx->win->mouseY - ui->tocView.y + ui->tocScrollY - ui->tocRows[i].top;
        if (u->source && y >= 0 && y < rowDy) {
            auto edit = BookmarkDropZone(y / rowDy);
            if (CanDropPdfBookmark(u->source, item, edit)) {
                gp::Rgba color = ToGpui(SysHighlightBgColor());
                if (edit == PdfBookmarkEdit::MoveBefore) {
                    row->BorderT(2, color);
                } else if (edit == PdfBookmarkEdit::MoveAfter) {
                    row->BorderB(2, color);
                } else {
                    row->Border(2, color);
                }
            }
        }
    }
    Color bgCol, txtCol;
    TreeRowColors(isSel || isMatch, isSel && u->hasFocus, &bgCol, &txtCol);
    txtCol = TocItemTextColor(item, bgCol, txtCol, isSel && u->hasFocus);
    row->Child(RowChevron(cx, item->child != nullptr, item->IsExpanded(), txtCol, ui->tocRtl));
    gp::El* labelBox = TreeRowLabelBox(cx, row, bgCol, ui->tocRtl);
    gp::Rgba fg = ToGpui(txtCol);
    gp::El* label;
    StrVec filterWords;
    SplitFilterToWords(SidebarTocFilterTextTemp(win), filterWords);
    if (isWrapped) {
        row->ItemsStart();
        labelBox->ItemsStart()->PadT(2);
        label = gp::TextEl(cx->a, GpuiDup(cx->a, item->title))
                    ->Font(TreeFontPx())
                    ->Fg(fg)
                    ->Flex1()
                    ->MinW(0)
                    ->Wrap()
                    ->LineHeight(kWrapLineHeight)
                    ->ClipY();
        if (bit::IsSet(item->fontFlags, kFontBitBold)) {
            label->Bold();
        }
        if (bit::IsSet(item->fontFlags, kFontBitItalic)) {
            label->Italic();
        }
    } else if (len(filterWords) > 0) {
        label = FilterHighlightText(cx, item->title, filterWords, fg, 13)->Flex1()->MinW(0)->ClipX();
    } else {
        label =
            gp::TextEl(cx->a, GpuiDup(cx->a, item->title))->Font(TreeFontPx())->Fg(fg)->Flex1()->MinW(0)->Truncate();
        if (bit::IsSet(item->fontFlags, kFontBitBold)) {
            label->Bold();
        }
        if (bit::IsSet(item->fontFlags, kFontBitItalic)) {
            label->Italic();
        }
    }
    if (ui->tocRtl) {
        label->TextRight();
    }
    labelBox->Child(label);
    if (gSettings->showTocPageNumbers && win->ctrl && item->pageNo > 0) {
        TempStr pageLabel = win->ctrl->GetPageLabelTemp(item->pageNo);
        if (len(pageLabel) > 0) {
            Color pageCol = txtCol;
            if (!(isSel && u->hasFocus)) {
                Color bg = bgCol != kColorUnset ? bgCol : ThemeControlBackgroundColor();
                pageCol = MkRgb((GetRed(txtCol) * 2 + GetRed(bg)) / 3, (GetGreen(txtCol) * 2 + GetGreen(bg)) / 3,
                                (GetBlue(txtCol) * 2 + GetBlue(bg)) / 3);
            }
            labelBox->Gap(8)->Child(
                gp::TextEl(cx->a, GpuiDup(cx->a, pageLabel))->Font(TreeFontPx())->Fg(ToGpui(pageCol))->Shrink0());
        }
    }
    row->Child(labelBox);
    return row;
}

static gp::El* BuildTocPane(MainWindow* win, gp::Ctx* cx, SidebarSlot slot) {
    SidebarUI* ui = Ui(win);
    const gp::Theme& th = gp::ThemeNow(cx->app);

    UpdateTocRows(win, ui);
    int nRows = len(ui->tocRows);

    if (ui->tocReveal) {
        int idx = -1;
        for (int i = 0; i < nRows; i++) {
            if (ui->tocRows[i].item == ui->tocReveal) {
                idx = i;
                break;
            }
        }
        if (idx >= 0 && ui->tocView.h > 0) {
            float* sizes = (float*)cx->a->Alloc(nRows * (int)sizeof(float));
            for (int i = 0; i < nRows; i++) {
                sizes[i] = ui->tocRows[i].dy;
            }
            ui->tocScrollY =
                gp::VirtualListScrollToItem(sizes, nRows, idx, ui->tocScrollY, ui->tocView.h, gp::ScrollStrategy::Top);
        }
        // the pane has no height before its first layout: reveal on a later frame
        if (ui->tocView.h > 0) {
            ui->tocReveal = nullptr;
        }
    }

    // ng: the pane is inset on the right so nothing it draws sits under the
    // splitter's grab strip (orig's SplitterCtrl is a window of its own)
    gp::El* pane = gp::Div(cx->a)->FlexCol()->SizeFull()->Bg(th.tokens.sidebar);
    pane->Child(PaneHeader(win, cx, true, slot, Tr("Bookmarks"), StrL("toc-close"),
                           gp::ListenTo(Ui(win)->view, &SidebarView::OnTocClose)));

    gp::InputState* filter = EnsureInput(win, &ui->tocFilter, Tr("Search Bookmarks"));
    filter->onChange = gp::ListenTo(Ui(win)->view, &SidebarView::OnTocFilter);
    pane->CaptureKeyDown(gp::ListenTo(Ui(win)->view, &SidebarView::OnFilterKey));
    pane->Child(gp::Div(cx->a)->W(gp::kFill)->Shrink0()->PadX(6)->PadB(4)->Child(
        EditStyle(cx,
                  gpc::Input::New(cx, GStrL("toc-filter"), filter)->WithSize(gp::UiSize::Small)->W(gp::kFill)->IntoEl(),
                  filter, EditLook::Frame)
            ->Font((float)ui->filterFontPx)));

    float* sizes = nRows > 0 ? (float*)cx->a->Alloc(nRows * (int)sizeof(float)) : nullptr;
    for (int i = 0; i < nRows; i++) {
        sizes[i] = ui->tocRows[i].dy;
    }
    gp::FocusHandle treeFocus = SlotFocus(ui, slot);
    auto* rows = gp::ArenaNew<TocRowsUser>(cx->a);
    rows->win = win;
    rows->ui = ui;
    rows->click = gp::ListenTo(Ui(win)->view, &SidebarView::OnTocRowClick, 0);
    rows->down = gp::ListenTo(Ui(win)->view, &SidebarView::OnTocRowDown, 0);
    rows->hover = gp::ListenTo(Ui(win)->view, &SidebarView::OnTocRowHover, 0);
    auto* tab = win->CurrentTab();
    if (tab && !win->tocFilteredTree && !len(win->tocBookmarkSelection) && CanAccessDisk() &&
        EngineMupdfIsPdf(tab->GetEngine())) {
        rows->drag = gp::ListenTo(ui->view, &SidebarView::OnBookmarkDrag);
        rows->drop = gp::ListenTo(ui->view, &SidebarView::OnBookmarkDrop, 0);
        auto* drag = gp::WindowActiveDrag(cx);
        float x = cx->win->mouseX - ui->tocView.x;
        float y = cx->win->mouseY - ui->tocView.y;
        if (drag && cx->win->pressedMoved && str::Eq(FromGpui(drag->kind), StrL("pdf-bookmark")) && x >= 0 &&
            x < ui->tocView.w && y >= 0 && y < ui->tocView.h && TocRowAt(ui, drag->ix) == drag->data) {
            rows->source = TocRowAt(ui, drag->ix);
            int dir = y < TreeRowDy() ? -1 : y >= ui->tocView.h - TreeRowDy() ? 1 : 0;
            float limit = std::max(0.f, ui->tocListDy - ui->tocView.h);
            if ((dir < 0 && ui->tocScrollY > 0) || (dir > 0 && ui->tocScrollY < limit)) {
                u64 now = GetTickCount64();
                if (now - ui->tocDragScrollTick >= 100) {
                    ui->tocDragScrollTick = now;
                    ui->tocScrollY = std::clamp(ui->tocScrollY + dir * TreeRowDy(), 0.f, limit);
                }
                gp::WindowRequestAnimationFrame(cx->win);
            }
        }
    }
    rows->hasFocus = treeFocus.IsValid() && gp::FocusHandleIsFocused(cx->win, treeFocus);
    float rowH = nRows > 0 ? ui->tocRows[0].dy : TreeRowDy();
    gp::El* scroll = VirtualRows(cx, GStrL("toc-tree"), nRows, rowH, 0, ui->tocScrollY, TocListRow, rows, sizes)
                         ->TrackFocus(treeFocus)
                         ->FocusOnPress()
                         ->TabStop(false)
                         ->FocusRing()
                         ->Flex1()
                         ->W(gp::kFill)
                         ->MinH(0)
                         ->OnScroll(gp::ListenTo(Ui(win)->view, &SidebarView::OnTocScroll))
                         ->BoundsOut(&ui->tocView)
                         ->OnMouseDown(gp::ListenTo(Ui(win)->view, &SidebarView::OnTreeDown, 1))
                         ->OnMouseUp(gp::ListenTo(Ui(win)->view, &SidebarView::OnTreeUp, 1));

    if (!ui->tocMenuValid || ui->tocMenuFor != ui->tocRightClick) {
        DeleteMenuModel(ui->tocMenu);
        ui->tocMenu = BuildTocContextMenu(win, ui->tocRightClick);
        ui->tocMenuFor = ui->tocRightClick;
        ui->tocMenuValid = true;
    }
    // ng: the ContextMenu wraps a box around the tree, so the tree's own
    // right-press listener can keep the press from it
    gpc::PopupMenu* tocPopup = TrackPopup(cx, PopupFromModel(cx, ui->tocMenu, StrL("toc-ctx-menu"), ActTocMenu()));
    ui->tocPopup = tocPopup->state;
    gp::El* treeBox = gp::Div(cx->a)->FlexCol()->Flex1()->W(gp::kFill)->MinH(0)->Child(scroll);
    gp::El* body = BuildContextMenu(gpc::ContextMenu::New(cx, GStrL("toc-ctx"))->Child(treeBox)->Menu(tocPopup));
    body->OnAction(ActTocMenu(), gp::ListenTo(Ui(win)->view, &SidebarView::OnTocAction));
    pane->Child(body);
    return pane;
}

static gp::El* BuildFavPane(MainWindow* win, gp::Ctx* cx, SidebarSlot slot, bool selectors = true) {
    SidebarUI* ui = Ui(win);
    const gp::Theme& th = gp::ThemeNow(cx->app);

    VecReset(ui->favRows);
    if (ui->favModel && ui->favModel->root) {
        for (FavTreeItem* c : ui->favModel->root->children) {
            FlattenFav(c, 0, ui->favRows);
        }
    }
    int nRows = ui->favRows.len;

    // ng: the pane is inset on the right so nothing it draws sits under the
    // splitter's grab strip (orig's SplitterCtrl is a window of its own)
    gp::El* pane = gp::Div(cx->a)->FlexCol()->SizeFull()->Bg(th.tokens.sidebar);
    pane->Child(PaneHeader(win, cx, selectors, slot, Tr("Favorites"), StrL("fav-close"),
                           gp::ListenTo(Ui(win)->view, &SidebarView::OnFavClose)));

    gp::InputState* filter = EnsureInput(win, &ui->favFilter, Tr("Search Favorites"));
    filter->onChange = gp::ListenTo(Ui(win)->view, &SidebarView::OnFavFilter);
    pane->CaptureKeyDown(gp::ListenTo(Ui(win)->view, &SidebarView::OnFilterKey));
    pane->Child(gp::Div(cx->a)->W(gp::kFill)->Shrink0()->PadX(6)->PadB(4)->Child(EditStyle(
        cx, gpc::Input::New(cx, GStrL("fav-filter"), filter)->WithSize(gp::UiSize::Small)->W(gp::kFill)->IntoEl(),
        filter, EditLook::Frame)));

    struct FavRowsUser {
        MainWindow* win = nullptr;
        SidebarUI* ui = nullptr;
        gp::Listener click = {};
        gp::Listener down = {};
        gp::Listener hover = {};
        bool hasFocus = false;
    };
    gp::FocusHandle treeFocus = SlotFocus(ui, slot);
    auto* rows = gp::ArenaNew<FavRowsUser>(cx->a);
    rows->win = win;
    rows->ui = ui;
    rows->click = gp::ListenTo(Ui(win)->view, &SidebarView::OnFavRowClick, 0);
    rows->down = gp::ListenTo(Ui(win)->view, &SidebarView::OnFavRowDown, 0);
    rows->hover = gp::ListenTo(Ui(win)->view, &SidebarView::OnFavRowHover, 0);
    rows->hasFocus = treeFocus.IsValid() && gp::FocusHandleIsFocused(cx->win, treeFocus);
    auto rowFn = [](void* user, gp::Ctx* cx, int i) -> gp::El* {
        auto* u = (FavRowsUser*)user;
        SidebarUI* ui = u->ui;
        if (!ui || i < 0 || i >= len(ui->favRows)) {
            return nullptr;
        }
        FavTreeItem* item = ui->favRows[i].item;
        int depth = ui->favRows[i].depth;
        bool isSel = item == ui->favSel;
        gp::El* row = TreeRow(cx, depth, IsUIRtl())
                          ->H(TreeRowDy())
                          ->PathClick(GpuiDup(cx->a, fmt("fav-row-%d", i)))
                          ->Cursor(gp::CursorKind::Pointer)
                          ->OnClick(gp::ListenerArg(u->click, i))
                          ->OnMouseDown(gp::ListenerArg(u->down, i))
                          ->OnHover(gp::ListenerArg(u->hover, i));
        Color bgCol, txtCol;
        TreeRowColors(isSel, u->hasFocus, &bgCol, &txtCol);
        gp::Rgba fg = ToGpui(txtCol);
        bool hasChildren = len(item->children) > 0;
        row->Child(RowChevron(cx, hasChildren, item->isExpanded, txtCol, IsUIRtl()));
        gp::El* labelBox = TreeRowLabelBox(cx, row, bgCol, IsUIRtl());
        Str text = item->text;
        int nameLen = item->fileNameLen;
        bool hasName = item->fileNameOffset == 0 && nameLen > 0 && nameLen < len(text);
        StrVec filterWords;
        SplitFilterToWords(SidebarFavFilterTextTemp(u->win), filterWords);
        if (len(filterWords) > 0) {
            int boldLen = hasName ? nameLen : 0;
            labelBox->Child(FilterHighlightText(cx, text, filterWords, fg, 13, 0, boldLen)->Flex1()->MinW(0)->ClipX());
        } else if (hasName) {
            Str name = Str(text.s, nameLen);
            Str rest = Str(text.s + nameLen, len(text) - nameLen);
            labelBox->Child(gp::TextEl(cx->a, GpuiDup(cx->a, name))->Font(TreeFontPx())->Bold()->Fg(fg)->Shrink0());
            labelBox->Child(gp::TextEl(cx->a, GpuiDup(cx->a, rest))
                                ->Font(TreeFontPx())
                                ->Fg(fg)
                                ->Flex1()
                                ->MinW(0)
                                ->TextStart(cx->app)
                                ->Truncate());
        } else {
            labelBox->Child(gp::TextEl(cx->a, GpuiDup(cx->a, text))
                                ->Font(TreeFontPx())
                                ->Fg(fg)
                                ->Flex1()
                                ->MinW(0)
                                ->TextStart(cx->app)
                                ->Truncate());
        }
        row->Child(labelBox);
        return row;
    };
    gp::El* scroll = VirtualRows(cx, GStrL("fav-tree"), nRows, TreeRowDy(), 0, ui->favScrollY, rowFn, rows)
                         ->TrackFocus(treeFocus)
                         ->FocusOnPress()
                         ->TabStop(false)
                         ->FocusRing()
                         ->Flex1()
                         ->W(gp::kFill)
                         ->MinH(0)
                         ->OnScroll(gp::ListenTo(Ui(win)->view, &SidebarView::OnFavScroll))
                         ->BoundsOut(&ui->favView)
                         ->OnMouseDown(gp::ListenTo(Ui(win)->view, &SidebarView::OnTreeDown, 0))
                         ->OnMouseUp(gp::ListenTo(Ui(win)->view, &SidebarView::OnTreeUp, 0));

    if (!ui->favMenuValid || ui->favMenuFor != ui->favRightClick) {
        DeleteMenuModel(ui->favMenu);
        ui->favMenu = BuildFavContextMenu(win, ui->favRightClick);
        ui->favMenuFor = ui->favRightClick;
        ui->favMenuValid = true;
    }
    gpc::PopupMenu* favPopup = TrackPopup(cx, PopupFromModel(cx, ui->favMenu, StrL("fav-ctx-menu"), ActFavMenu()));
    ui->favPopup = favPopup->state;
    gp::El* treeBox = gp::Div(cx->a)->FlexCol()->Flex1()->W(gp::kFill)->MinH(0)->Child(scroll);
    gp::El* body = BuildContextMenu(gpc::ContextMenu::New(cx, GStrL("fav-ctx"))->Child(treeBox)->Menu(favPopup));
    body->OnAction(ActFavMenu(), gp::ListenTo(Ui(win)->view, &SidebarView::OnFavAction));
    pane->Child(body);

    if (ui->favWantFocus) {
        ui->favWantFocus = false;
        gp::InputFocus(filter, cx->app, cx->win);
    }
    return pane;
}

// --- layers -----------------------------------------------------------------

static void ReloadLayerRows(MainWindow* win, SidebarUI* ui) {
    EngineBase* engine = LayersEngine(win);
    if (!ui->layersStale && ui->layersFor == engine) {
        return;
    }
    if (ui->layersFor != engine) {
        ui->layerSel = -1;
        ui->layersScrollY = 0;
    }
    DeleteVecMembers(ui->layerRows);
    EngineMupdfGetLayerRows(engine, ui->layerRows);
    ui->layersFor = engine;
    ui->layersStale = false;
}

// orig's ToggleLayerRow: turns the row's layer on or off and re-renders the
// pages and their thumbnails
static void ToggleLayer(MainWindow* win, int row) {
    SidebarUI* ui = Ui(win);
    if (row < 0 || !EngineMupdfToggleLayerRow(LayersEngine(win), row)) {
        return;
    }
    ui->layersStale = true;
    DetachThumbCache(ui);
    MainWindowRerender(win);
    AppShellInvalidate(win);
}

void SidebarView::OnLayerClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t row) {
    SidebarUI* ui = Ui(self->win);
    ui->layerSel = (int)row;
    ToggleLayer(self->win, (int)row);
    gp::Notify(cx);
}

void SidebarView::OnLayersScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    Ui(self->win)->layersScrollY = ev->offsetY;
    gp::Notify(cx);
}

void SidebarView::OnLayersClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    SidebarToggleLayers(self->win);
    gp::Notify(cx);
}

//  [indent][checkbox / radio] text      a label has no box; a locked layer is disabled
static gp::El* BuildLayersPane(MainWindow* win, gp::Ctx* cx, SidebarSlot slot) {
    SidebarUI* ui = Ui(win);
    const gp::Theme& th = gp::ThemeNow(cx->app);
    ReloadLayerRows(win, ui);

    gp::El* pane = gp::Div(cx->a)->FlexCol()->SizeFull()->Bg(th.tokens.sidebar);
    pane->Child(PaneHeader(win, cx, true, slot, Tr("Layers"), StrL("layers-close"),
                           gp::ListenTo(ui->view, &SidebarView::OnLayersClose)));

    gp::FocusHandle focus = SlotFocus(ui, slot);
    struct LayerRowsUser {
        SidebarUI* ui = nullptr;
        gp::Listener click = {};
        bool hasFocus = false;
    };
    auto* rows = gp::ArenaNew<LayerRowsUser>(cx->a);
    rows->ui = ui;
    rows->click = gp::ListenTo(ui->view, &SidebarView::OnLayerClick, 0);
    rows->hasFocus = focus.IsValid() && gp::FocusHandleIsFocused(cx->win, focus);
    auto rowFn = [](void* user, gp::Ctx* cx, int i) -> gp::El* {
        auto* u = (LayerRowsUser*)user;
        if (!u->ui || i < 0 || i >= len(u->ui->layerRows)) {
            return nullptr;
        }
        const PdfLayerRow* layer = u->ui->layerRows[i];
        Color bgCol, txtCol;
        TreeRowColors(i == u->ui->layerSel, u->hasFocus, &bgCol, &txtCol);
        gp::El* row = gp::Div(cx->a)
                          ->FlexRowDir(cx->app)
                          ->W(gp::kFill)
                          ->H(TreeRowDy() + 4)
                          ->ItemsCenter()
                          ->PadE(6, cx->app)
                          ->PadS(kRowPadL + (float)layer->depth * kIndentDx, cx->app)
                          ->Bg(ToGpui(bgCol));
        Str id = fmt("layer-%d", i);
        Str text = layer->text;
        if (layer->kind == PdfLayerKind::Label) {
            row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, text))
                           ->TextStart(cx->app)
                           ->Font(TreeFontPx())
                           ->Fg(ToGpui(txtCol))
                           ->Flex1()
                           ->MinW(0)
                           ->Truncate());
        } else if (layer->kind == PdfLayerKind::Radio) {
            row->Child(gpc::Radio::New(cx, GpuiDup(cx->a, id))
                           ->Label(GpuiDup(cx->a, text))
                           ->Checked(layer->on)
                           ->Disabled(layer->locked)
                           ->WithSize(gp::UiSize::Small)
                           ->TabStop(false)
                           ->OnClick(gp::ListenerArg(u->click, i))
                           ->IntoEl());
        } else {
            row->Child(gpc::Checkbox::New(cx, GpuiDup(cx->a, id))
                           ->Label(GpuiDup(cx->a, text))
                           ->Checked(layer->on)
                           ->Disabled(layer->locked)
                           ->WithSize(gp::UiSize::Small)
                           ->TabStop(false)
                           ->OnClick(gp::ListenerArg(u->click, i))
                           ->IntoEl());
        }
        return row;
    };
    gp::El* scroll =
        VirtualRows(cx, GStrL("layers-list"), len(ui->layerRows), TreeRowDy() + 4, 0, ui->layersScrollY, rowFn, rows)
            ->TrackFocus(focus)
            ->FocusOnPress()
            ->TabStop(false)
            ->FocusRing()
            ->Flex1()
            ->W(gp::kFill)
            ->MinH(0)
            ->OnScroll(gp::ListenTo(ui->view, &SidebarView::OnLayersScroll));
    pane->Child(gp::Div(cx->a)->FlexCol()->Flex1()->W(gp::kFill)->MinH(0)->PadY(2)->Child(scroll));
    return pane;
}

// for tests: how many red and blue pixels page 1 has, rendered at 100% the way
// the window renders it (the cached display list)
static TempStr PageRedBlueTemp(EngineBase* engine) {
    if (!engine) {
        return {};
    }
    RenderPageArgs args(1, 1.f, 0, nullptr, RenderTarget::View);
    // takes bmp
    Pixmap* rgb = PixmapToBgra(engine->RenderPage(args));
    int red = 0;
    int blue = 0;
    for (int y = 0; rgb && rgb->data && y < rgb->height; y++) {
        const u8* row = rgb->data + ((size_t)y * (size_t)rgb->stride);
        for (int x = 0; x < rgb->width; x++) {
            const u8* px = row + ((size_t)x * 4);
            int b = px[0];
            int g = px[1];
            int r = px[2];
            red += (r > 180 && g < 80 && b < 80) ? 1 : 0;
            blue += (b > 180 && r < 80 && g < 80) ? 1 : 0;
        }
    }
    FreePixmap(rgb);
    return fmt("red=%d blue=%d\n", red, blue);
}

// -dbg-control's TestLayers, as orig's LayersStateTemp: "toggle <row>", "show"
// or "colors", then one "<depth> <kind> <on> <text>" line per row, kind being
// label, checkbox or radio
TempStr SidebarTestLayers(MainWindow* win, Str action) {
    SidebarUI* ui = Ui(win);
    if (str::StartsWith(action, StrL("toggle "))) {
        ToggleLayer(win, ParseInt(Str(action.s + 7, len(action) - 7)));
    } else if (str::Eq(action, StrL("show")) && !SidebarContentVisible(win, SidebarContent::Layers)) {
        SidebarToggleLayers(win);
    }
    ReloadLayerRows(win, ui);
    str::Builder out;
    if (str::Eq(action, StrL("colors"))) {
        out.Append(PageRedBlueTemp(LayersEngine(win)));
    }
    out.Append(fmt("panel=%d\n", SidebarContentVisible(win, SidebarContent::Layers) ? 1 : 0));
    out.Append(fmt("states=%s\n", EngineMupdfChangedLayerStatesTemp(LayersEngine(win))));
    for (PdfLayerRow* row : ui->layerRows) {
        Str kind = StrL("checkbox");
        if (row->kind == PdfLayerKind::Label) {
            kind = StrL("label");
        } else if (row->kind == PdfLayerKind::Radio) {
            kind = StrL("radio");
        }
        out.Append(fmt("%d %s %d %s\n", row->depth, kind, row->on ? 1 : 0, row->text));
    }
    return ToStrTemp(out);
}

// Up / Down move the selection, Space turns the selected row's layer on or off
static bool LayersOnKeyDown(MainWindow* win, SidebarUI* ui, int vkey) {
    int n = len(ui->layerRows);
    if (n == 0) {
        return false;
    }
    if (vkey == VK_SPACE) {
        ToggleLayer(win, ui->layerSel);
        return true;
    }
    if (vkey == VK_UP || vkey == VK_DOWN) {
        int sel = ui->layerSel + (vkey == VK_DOWN ? 1 : -1);
        ui->layerSel = limitValue(sel, 0, n - 1);
        AppShellInvalidate(win);
        return true;
    }
    return false;
}

// --- signatures -------------------------------------------------------------

// the rows follow the current tab: another tab's selection doesn't carry over
static PdfSigResult* SigRows(MainWindow* win, SidebarUI* ui) {
    WindowTab* tab = win->CurrentTab();
    if (ui->sigFor != tab) {
        ui->sigFor = tab;
        ui->sigSel = -1;
        ui->sigScrollY = 0;
    }
    return TabSignatures(tab);
}

// orig's SignaturesCtrl::OnSelected: a row goes to its signature's page
void SidebarSelectSignature(MainWindow* win, int row) {
    SidebarUI* ui = Ui(win);
    PdfSigResult* res = SigRows(win, ui);
    if (!res || row < 0 || row >= len(res->entries)) {
        return;
    }
    ui->sigSel = row;
    GoToSignature(win, res->entries[row]);
    AppShellInvalidate(win);
}

bool SidebarSignaturesFocused(MainWindow* win) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!tab || tab->sidebarContent != SidebarContent::Signatures) {
        return false;
    }
    return SidebarPanelHasFocus(win, SidebarSlot::Top);
}

// a double click opens the signature's dialog, as orig's onDoubleClick
void SidebarView::OnSigRowClick(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t row) {
    SidebarSelectSignature(self->win, (int)row);
    if (ev->clickCount >= 2) {
        ShowSignatureDialog(self->win, (int)row);
    }
    gp::Notify(cx);
}

void SidebarView::OnSigScroll(SidebarView* self, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    Ui(self->win)->sigScrollY = ev->offsetY;
    gp::Notify(cx);
}

void SidebarView::OnSigClose(SidebarView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    HidePanel(self->win, SidebarSlot::Top);
    ScheduleSaveSettings();
    gp::Notify(cx);
}

//  [icon] signer             orig's SignaturesCtrl::DrawRow: the verdict's icon,
//         status             the signer over the status in a dimmer color
static gp::El* BuildSignaturesPane(MainWindow* win, gp::Ctx* cx, SidebarSlot slot) {
    SidebarUI* ui = Ui(win);
    const gp::Theme& th = gp::ThemeNow(cx->app);
    PdfSigResult* res = SigRows(win, ui);

    gp::El* pane = gp::Div(cx->a)->FlexCol()->SizeFull()->Bg(th.tokens.sidebar);
    pane->Child(PaneHeader(win, cx, true, slot, Tr("Signatures"), StrL("signatures-close"),
                           gp::ListenTo(ui->view, &SidebarView::OnSigClose)));

    gp::FocusHandle focus = SlotFocus(ui, slot);
    if (ui->sigWantFocus && focus.IsValid()) {
        ui->sigWantFocus = false;
        gp::FocusHandleFocus(cx->win, focus);
    }
    struct SigRowsUser {
        SidebarUI* ui = nullptr;
        PdfSigResult* res = nullptr;
        bool hasFocus = false;
    };
    auto* rows = gp::ArenaNew<SigRowsUser>(cx->a);
    rows->ui = ui;
    rows->res = res;
    rows->hasFocus = focus.IsValid() && gp::FocusHandleIsFocused(cx->win, focus);
    int n = res ? len(res->entries) : 0;
    auto rowFn = [](void* user, gp::Ctx* cx, int i) -> gp::El* {
        auto* u = (SigRowsUser*)user;
        if (!u->res || i < 0 || i >= len(u->res->entries)) {
            return nullptr;
        }
        const PdfSigEntry* e = u->res->entries[i];
        Color bgCol, txtCol;
        TreeRowColors(i == u->ui->sigSel, u->hasFocus, &bgCol, &txtCol);
        gp::El* row = gp::Div(cx->a)
                          ->PathClick(GpuiDup(cx->a, fmt("signature-%d", i)))
                          ->FlexRowDir(cx->app)
                          ->W(gp::kFill)
                          ->H((float)kSigRowDy)
                          ->Shrink0()
                          ->ItemsCenter()
                          ->PadX((float)kSigRowPadDx)
                          ->Gap((float)kSigRowPadDx)
                          ->OnClick(gp::ListenTo(u->ui->view, &SidebarView::OnSigRowClick, (int64_t)i));
        if (bgCol != kColorUnset) {
            row->Bg(ToGpui(bgCol));
        } else {
            row->HoverBg(ToGpui(TreeRowHotColor()));
        }
        row->Child(gpc::Icon::New(cx, gp::IconName::None)
                       ->Data(ToGpui(Str(SigVerdictIcon(e->verdict))))
                       ->Size((float)kSigRowIconDx)
                       ->Color(ToGpui(SigVerdictColor(e->verdict)))
                       ->IntoEl());
        Str signer = len(e->signer) > 0 ? e->signer : Tr("Unknown signer");
        gp::El* text = gp::Div(cx->a)->FlexCol()->Flex1()->MinW(0)->Gap(2);
        text->Child(gp::TextEl(cx->a, GpuiDup(cx->a, signer))
                        ->TextStart(cx->app)
                        ->Font(TreeFontPx())
                        ->Fg(ToGpui(txtCol))
                        ->W(gp::kFill)
                        ->Truncate());
        text->Child(gp::TextEl(cx->a, GpuiDup(cx->a, Tr(e->status)))
                        ->TextStart(cx->app)
                        ->Font(TreeFontPx())
                        ->Fg(ToGpui(AccentColor(txtCol, 40)))
                        ->W(gp::kFill)
                        ->Truncate());
        row->Child(text);
        return row;
    };
    gp::El* scroll = VirtualRows(cx, GStrL("signatures-list"), n, (float)kSigRowDy, 0, ui->sigScrollY, rowFn, rows)
                         ->TrackFocus(focus)
                         ->FocusOnPress()
                         ->TabStop(false)
                         ->FocusRing()
                         ->Flex1()
                         ->W(gp::kFill)
                         ->MinH(0)
                         ->OnScroll(gp::ListenTo(ui->view, &SidebarView::OnSigScroll));
    pane->Child(scroll);
    return pane;
}

// orig's list box keys: Up / Down move the selection (and go to the page),
// Enter opens the dialog
static bool SigOnKeyDown(MainWindow* win, SidebarUI* ui, int vkey) {
    PdfSigResult* res = SigRows(win, ui);
    int n = res ? len(res->entries) : 0;
    if (n == 0) {
        return false;
    }
    if (vkey == VK_RETURN && ui->sigSel >= 0) {
        ShowSignatureDialog(win, ui->sigSel);
        return true;
    }
    if (vkey == VK_UP || vkey == VK_DOWN) {
        int sel = ui->sigSel + (vkey == VK_DOWN ? 1 : -1);
        SidebarSelectSignature(win, limitValue(sel, 0, n - 1));
        return true;
    }
    return false;
}

// the top pane's height with the bottom one showing (TocDy), and the middle
// one's (SidebarMiddleDy); the bottom pane takes the rest
static int TopPaneDy(MainWindow* win) {
    int contentDy = win->canvasRc.dy;
    int nPanes = win->uiState.middleVisible ? 3 : 2;
    int tocDy = gSettings->tocDy > 0 ? gSettings->tocDy : contentDy / nPanes;
    return limitValue(tocDy, kTocMinDy, std::max(kTocMinDy, contentDy - (nPanes - 1) * kTocMinDy));
}

static int MiddlePaneDy(MainWindow* win, int tocDy) {
    int restDy = win->canvasRc.dy - tocDy - kSplitterDy;
    int middleDy = gSettings->sidebarMiddleDy > 0 ? gSettings->sidebarMiddleDy : restDy / 2;
    return limitValue(middleDy, kTocMinDy, std::max(kTocMinDy, restDy - kTocMinDy));
}

gp::El* SidebarBuild(MainWindow* win, gp::Ctx* cx) {
    bool tocVisible = win->uiState.tocVisible;
    bool favVisible = win->uiState.favVisible;
    if (!tocVisible && !favVisible) {
        return nullptr;
    }
    EnsureView(win, cx);
    SidebarResolveContents(win);
    auto build = [&](SidebarSlot slot) -> gp::El* {
        SidebarContent content = SlotContent(win, slot);
        if (content == SidebarContent::Thumbnails) {
            return BuildThumbPane(win, cx, slot);
        }
        if (content == SidebarContent::Favorites) {
            return BuildFavPane(win, cx, slot);
        }
        if (content == SidebarContent::Layers) {
            return BuildLayersPane(win, cx, slot);
        }
        if (content == SidebarContent::Signatures) {
            return BuildSignaturesPane(win, cx, slot);
        }
        return BuildTocPane(win, cx, slot);
    };

    if (tocVisible && !favVisible) {
        return build(SidebarSlot::Top);
    }
    if (!tocVisible && favVisible) {
        return build(SidebarSlot::Bottom);
    }
    // both panes: orig's favSplitter between them. TocDy is the height of the
    // bookmarks pane.
    const gp::Theme& th = gp::ThemeNow(cx->app);
    int tocDy = TopPaneDy(win);
    bool middle = win->uiState.middleVisible;
    int middleDy = middle ? MiddlePaneDy(win, tocDy) : 0;
    gp::El* col = gp::Div(cx->a)->FlexCol()->SizeFull();
    col->Child(gp::Div(cx->a)->FlexCol()->W(gp::kFill)->H((float)tocDy)->Shrink0()->Child(build(SidebarSlot::Top)));
    col->Child(gp::Div(cx->a)->H((float)kSplitterDy)->W(gp::kFill)->Shrink0()->Bg(th.border));
    if (middle) {
        gp::El* pane = build(SidebarSlot::Middle);
        col->Child(gp::Div(cx->a)->FlexCol()->W(gp::kFill)->H((float)middleDy)->Shrink0()->Child(pane));
        col->Child(gp::Div(cx->a)->H((float)kSplitterDy)->W(gp::kFill)->Shrink0()->Bg(th.border));
    }
    col->Child(gp::Div(cx->a)->FlexCol()->Flex1()->MinH(0)->W(gp::kFill)->Child(build(SidebarSlot::Bottom)));
    // ng: the grab strip goes last and absolute, so it is the topmost hit rect
    // over the splitter's row (a later sibling's rect would win otherwise)
    col->Child(gp::Div(cx->a)
                   ->Absolute()
                   ->Left(0)
                   ->Top((float)tocDy)
                   ->H((float)kSplitterDy)
                   ->W(gp::kFill)
                   ->Cursor(gp::CursorKind::RowResize)
                   ->PathClick(GStrL("fav-splitter"))
                   ->OnDrag(GStrL("sumatra-fav-splitter"))
                   ->OnDragMove(gp::ListenTo(Ui(win)->view, &SidebarView::OnFavSplitter))
                   ->OnMouseUp(gp::ListenTo(Ui(win)->view, &SidebarView::OnFavSplitterDone))
                   ->OnMouseUpOut(gp::ListenTo(Ui(win)->view, &SidebarView::OnFavSplitterDone)));
    if (middle) {
        col->Child(gp::Div(cx->a)
                       ->Absolute()
                       ->Left(0)
                       ->Top((float)(tocDy + kSplitterDy + middleDy))
                       ->H((float)kSplitterDy)
                       ->W(gp::kFill)
                       ->Cursor(gp::CursorKind::RowResize)
                       ->PathClick(GStrL("middle-splitter"))
                       ->OnDrag(GStrL("sumatra-middle-splitter"))
                       ->OnDragMove(gp::ListenTo(Ui(win)->view, &SidebarView::OnMiddleSplitter))
                       ->OnMouseUp(gp::ListenTo(Ui(win)->view, &SidebarView::OnFavSplitterDone))
                       ->OnMouseUpOut(gp::ListenTo(Ui(win)->view, &SidebarView::OnFavSplitterDone)));
    }
    return col;
}

// ng: the Favorites tab (CmdFavoriteShowInTab) is the favorites pane filling
// the canvas instead of the sidebar. orig reparents the same child window.
gp::El* SidebarBuildFavTab(MainWindow* win, gp::Ctx* cx) {
    EnsureView(win, cx);
    return BuildFavPane(win, cx, SidebarSlot::Bottom, false);
}
