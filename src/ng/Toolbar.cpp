/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's Toolbar.cpp builds a tree of virtual controls in a window of its
// own and keeps it in sync by poking at single items. Here the row is made of
// gpui elements every frame, so the tables, the layout rules, the availability
// / enabled / checked policy and the tooltips are orig's while the painting is
// gpui's.

#include "gui/GpuiBridge.h"
#include "base/File.h"
#include "base/UITask.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "TextSelection.h"
#include "ProgressUpdateUI.h"
#include "TextSearch.h"
#include "DisplayModel.h"
#include "PagePosition.h"
#include "Commands.h"
#include "ShortcutParse.h"
#include "Accelerators.h"
#include "Translations.h"
#include "CommandAvailability.h"
#include "Theme.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "WindowTab.h"
#include "gui/AppShell.h"
#include "gui/DocCanvas.h"
#include "SearchAndDDE.h"
#include "FindBar.h"
#include "SvgIcons.h"
#include "Menu.h"
#include "MenuDefs.h"
#include "ReadAloud.h"
#include "Annotation.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "AnnotPlacement.h"
#include "gui/DialogWidgets.h"
#include "SumatraDialogs.h"
#include "Toolbar.h"
#include "ToolbarCommon.h"

#include "SumatraLog.h"

// those are not real commands but we have to refer to toolbar buttons
// is by a command

// --- colors -----------------------------------------------------------------

// --- sizes ------------------------------------------------------------------

// --- the button tables ------------------------------------------------------

// --- availability and enabled state -----------------------------------------

static bool IsCmdChecked(MainWindow* win, int cmdId) {
    if (!win->IsDocLoaded()) {
        return false;
    }
    DisplayMode dm = win->ctrl->GetDisplayMode();
    float zoomVirtual = win->ctrl->GetZoomVirtual();
    switch (cmdId) {
        case CmdZoomFitWidthAndContinuous:
            return dm == DisplayMode::Continuous && zoomVirtual == kZoomFitWidth;
        case CmdZoomFitPageAndSinglePage:
            return dm == DisplayMode::SinglePage && zoomVirtual == kZoomFitPage;
        case CmdToggleAutoOcr: {
            auto* tab = win->CurrentTab();
            return tab && tab->autoOcr;
        }
        case CmdToggleAIChat:
            return AIChatGetTabPanelOpen(win->CurrentTab()) != AIChatBackend::None;
        default:
            return false;
    }
}

// --- toolbar mode -----------------------------------------------------------

// --- annotation colors (orig's) ---------------------------------------------

void AnnotPresetColors(int cmdId, Vec<Color>& out) {
    Str* list = AnnotPresetColorList(cmdId);
    if (!list) {
        return;
    }
    ParseColorList(*list, out, 0);
}

// --- the gpui view ----------------------------------------------------------

struct ToolbarView;

// one row or cell of the drop-down that is up, for the -dbg-control dump.
// `text` is owned. The vec does not run destructors, so free it by hand.
struct HoverDumpItem {
    gp::Bounds bounds{};
    int cmdId = 0;
    bool isCurrent = false;
    bool isRight = false;
    Str text;
};

struct ToolbarSplitState {
    gp::Entity<gp::PopupMenuState> popup;
    bool hovered = false;
    bool hoverOnDropdown = false;
    bool menuWasOpen = false;
};

struct ToolbarUI {
    float pageDigitDx = 0;
    // the font size pageDigitDx was measured at
    float pageDigitFontPx = 0;
    gp::Entity<ToolbarView> view;
    // laid-out rect of each built button, parallel to btnCmds
    Vec<gp::Bounds> btnBounds;
    // the command each slot carries, so a rect can be found by command id
    Vec<int> btnCmds;
    // the row's items in order, for ToolbarDy to wrap them: a btnBounds slot,
    // or minus a fixed width (a separator)
    Vec<int> rowItems;
    // the zoom levels the drop-down that is up lists
    Vec<int> stripCmds;
    // the rows/cells of the drop-down that is up, and the box around them.
    // gpui writes the rects back through BoundsOut on the next layout.
    Vec<HoverDumpItem> hoverItems;
    gp::Bounds hoverBox{};
    // the first frame centres on a guess; the next one uses the laid-out width
    bool hoverRecenter = false;
    // pinned once that width is known, so a later zoom cannot slide the strip
    bool hoverPosLocked = false;
    float hoverLockX = 0;
    gp::SliderState inkThickness;
    bool inkThicknessInit = false;
    ToolbarSplitState readAloud;
    ToolbarSplitState ocr;
    // the toolbar's own right-click menu and the rect it is placed against
    gp::Entity<gp::PopupMenuState> ctxPopup;
    gp::Bounds ctxBounds{};
    bool ctxMenuHasItems = false;

    ~ToolbarUI();
};

struct ToolbarView {
    MainWindow* win = nullptr;

    static void OnButton(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx);
    static void OnButtonHover(ToolbarView* self, gp::Ctx* cx, const gp::HoverEvent* ev, int64_t idx);
    static void OnStripCell(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId);
    static void OnAnnotSwatch(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx);
    static void OnAnnotColorsEdit(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId);
    static void OnInkThickness(ToolbarView* self, gp::Ctx* cx, const gp::SliderEvent* ev);
    static void OnPageInput(ToolbarView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnChapterInput(ToolbarView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnButtonUp(ToolbarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev, int64_t idx);
    static void OnItemUp(ToolbarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev);
    static void OnBarDown(ToolbarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev);
    static void OnBarUp(ToolbarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev);
    static void OnContextMenuAction(ToolbarView* self, gp::Ctx* cx, const gp::ActionEvent* ev);
    static void OnBarWheel(ToolbarView* self, gp::Ctx* cx, const gp::ScrollWheelEvent* ev);
    static void OnStripHover(ToolbarView* self, gp::Ctx* cx, const gp::HoverEvent* ev);
    static void OnBarHover(ToolbarView* self, gp::Ctx* cx, const gp::HoverEvent* ev);
    static void OnSplitMenuItem(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId);
    static void OnSplitButtonMove(ToolbarView* self, gp::Ctx* cx, const gp::MouseMoveEvent* ev, int64_t cmdId);
    static void OnSplitButtonDown(ToolbarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t cmdId);
};

static uint32_t ActToolbarMenu() {
    static uint32_t id = gp::ActionOf(GStrL("sumatra::ToolbarMenu"));
    return id;
}

static void FreeHoverItems(ToolbarUI* ui) {
    if (!ui) {
        return;
    }
    for (HoverDumpItem& it : ui->hoverItems) {
        str::Free(it.text);
        it.text = {};
    }
    VecClear(ui->hoverItems);
    ui->hoverBox = {};
}

static void ResetHoverLock(ToolbarUI* ui) {
    if (!ui) {
        return;
    }
    ui->hoverPosLocked = false;
}

ToolbarUI::~ToolbarUI() {
    FreeHoverItems(this);
}

Toolbar::~Toolbar() {
    str::Free(pageTotalPrefix);
    str::Free(pageTotalNumber);
    str::Free(pageTotal);
    str::Free(chapterTotal);
    delete pageEdit;
    delete chapterEdit;
    delete ui;
}

static Toolbar* Tb(MainWindow* win) {
    if (win && !win->toolbar) {
        win->toolbar = new Toolbar();
    }
    return win ? win->toolbar : nullptr;
}

static ToolbarUI* Ui(MainWindow* win) {
    Toolbar* tb = Tb(win);
    if (!tb->ui) {
        tb->ui = new ToolbarUI();
    }
    return tb->ui;
}

// --- the API the rest of the app calls --------------------------------------

void CreateToolbar(MainWindow* win) {
    Toolbar* tb = Tb(win);
    tb->iconSize = ToolbarIconSize();
    tb->rowDy = ToolbarRowDy(tb->iconSize);
    win->isToolbarVisible = ShouldShowToolbar(win);
    win->isToolbarOverlay = ShouldOverlayToolbar(win);
    PopulateToolbarLayout();
    PopulateCustomToolbarButtons();
}

// ng: the row is rebuilt from the tables every frame, so "re-create" only has
// to drop the parsed layout and let the next frame read the settings again
void ReCreateToolbar(MainWindow* win) {
    gLayoutParsed = false;
    CreateToolbar(win);
    AppShellInvalidate(win);
}

// ToolbarCustomLayout changed (the Customize Toolbar dialog)
void RebuildToolbarsForLayout() {
    for (MainWindow* win : gWindows) {
        ReCreateToolbar(win);
        ToolbarUpdateStateForWindow(win, true);
        UpdateFindbox(win);
        // force the relayout
        win->lastViewPortSize = Size{};
        win->RedrawAll(true);
    }
}

void DestroyToolbar(MainWindow* win) {
    HideToolbarHoverDropdown(win);
    delete win->toolbar;
    win->toolbar = nullptr;
}

// is the annotation ("Edit PDF") row shown for this window?
static bool AnnotRowVisible(MainWindow* win) {
    if (!win || !win->pdfAnnotationsToolbarEnabled) {
        return false;
    }
    WindowTab* tab = win->CurrentTab();
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    return EngineMupdfIsPdf(engine) && EngineSupportsAnnotations(engine);
}

void SetPdfAnnotationsToolbarEnabled(MainWindow* win, bool enabled) {
    if (!win || win->pdfAnnotationsToolbarEnabled == enabled) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    if (!EngineMupdfIsPdf(engine) || !EngineSupportsAnnotations(engine)) {
        return;
    }
    if (win->pdfAnnotationsToolbarEnabled) {
        FinishInkAnnotationPlacement(win);
        // a half-placed line / shape / stamp is editing UI too: its notification
        // and cross cursor would outlive the mode it belongs to
        CancelAnnotationPlacement(win);
    }
    win->pdfAnnotationsToolbarEnabled = enabled;
    if (!enabled) {
        // leaving the mode leaves no editing UI behind
        if (tab && tab->selectedAnnotation) {
            SetSelectedAnnotation(tab, nullptr);
        }
        HideAnnotEditToolbar(win);
        UpdateAnnotFilterToolbar(win);
    }
    logf("EditPDF: %s\n", enabled ? StrL("on") : StrL("off"));
    AppShellSyncCanvasSize(win);
    AppShellInvalidate(win);
}

// How many rows the buttons wrap onto in a toolbar dx wide. Widths are the
// last layout's: a narrowed window gets its rows on the next frame, and before
// the first layout everything is one row.
static int ToolbarRowsForWidth(MainWindow* win, int dx) {
    ToolbarUI* ui = Ui(win);
    int rows = 1;
    int x = 0;
    for (int item : ui->rowItems) {
        int w = item < 0 ? -item : (item < len(ui->btnBounds) ? (int)ui->btnBounds[item].w : 0);
        // not laid out yet, or nothing to show: it takes no room
        if (w <= 0) {
            continue;
        }
        if (x > 0 && x + w > dx) {
            rows++;
            x = 0;
        }
        x += w;
    }
    return rows;
}

// ng: the shell asks for this before it builds the frame, so this is also
// where the mode is re-read (orig reacts to the commands that change it)
int ToolbarDy(MainWindow* win) {
    Toolbar* tb = Tb(win);
    if (tb->rowDy == 0) {
        CreateToolbar(win);
    }
    ShowOrHideToolbar(win);
    if (!win->isToolbarVisible || win->isToolbarOverlay) {
        return 0;
    }
    // orig's ToolbarDyForWidth: the buttons wrap in a narrow window
    int rowDx = win->frameRc.dx - 2 * AppShellFrameBorder(win) - 2 * DpiScale(4);
    int rows = ToolbarRowsForWidth(win, rowDx);
    return (rows + (AnnotRowVisible(win) ? 1 : 0)) * tb->rowDy;
}

// The row a document tab gets, for sizing a document while Home is current.
int ToolbarDocTabDy(MainWindow* win) {
    if (win->InPresentation() || win->isQuickLook || ToolbarModeForWindow(win) != kToolbarShow) {
        return 0;
    }
    return Tb(win)->rowDy;
}

// ng: every button's state is recomputed while the row is built, so these are
// only a repaint request. They keep orig's names so the callers stay unchanged.
void ToolbarUpdateStateForWindow(MainWindow* win, bool) {
    AppShellInvalidate(win);
}

void UpdateToolbarButtonsToolTipsForWindow(MainWindow* win) {
    AppShellInvalidate(win);
}

void SetToolbarButtonEnableState(MainWindow* win, int, bool) {
    AppShellInvalidate(win);
}

void SetToolbarButtonCheckedState(MainWindow* win, int, bool) {
    AppShellInvalidate(win);
}

void UpdateToolbarState(MainWindow* win) {
    AppShellInvalidate(win);
}

void UpdateToolbarAfterThemeChange(MainWindow* win) {
    AppShellInvalidate(win);
}

void UpdateFindbox(MainWindow* win) {
    AppShellInvalidate(win);
}

// One line per toolbar button and one per Edit PDF button, same shape as
// orig's dump. The harness matches `annotation-idx` for Undo, Redo and Save.
static TempStr HoverDropdownStateTemp(MainWindow* win);

// orig's tooltip of a main toolbar button. Custom text buttons keep their name;
// the zoom field is a text button of ours.
static TempStr MainToolbarTipTemp(int idx, const ToolbarButtonInfo& bi) {
    bool translate = idx < gLayoutButtonsCount && (!bi.isText || bi.cmdId == CmdZoomCustom);
    return ToolbarTipTemp(bi.cmdId, bi.toolTip, translate);
}

TempStr ToolbarButtonsResultTemp(int* exitCodeOut) {
    str::Builder out;
    MainWindow* win = len(gWindows) == 0 ? nullptr : gWindows[0];
    if (!win || !win->toolbar) {
        *exitCodeOut = 1;
        out.Append(StrL("ERROR no-toolbar\n"));
        return ToStrTemp(out);
    }
    PopulateToolbarLayout();
    PopulateCustomToolbarButtons();
    auto* ctx = NewBuildMenuCtx(win->CurrentTab(), Point{0, 0});
    AutoCall delCtx(DeleteBuildMenuCtx, ctx);

    int n = TotalButtonsCount();
    Vec<bool> hidden;
    for (int i = 0; i < n; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        bool hide = false;
        if (bi.cmdId != WarningMsgId && bi.cmdId != 0) {
            hide = !IsCmdAvailable(win, bi.cmdId, ctx);
        }
        VecAppend(hidden, hide);
    }
    bool prevVisibleNonSep = false;
    int lastSep = -1;
    for (int i = 0; i < n; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        if (bi.cmdId == 0) {
            hidden[i] = !prevVisibleNonSep;
            prevVisibleNonSep = false;
            if (!hidden[i]) {
                lastSep = i;
            }
            continue;
        }
        if (!hidden[i]) {
            prevVisibleNonSep = true;
            lastSep = -1;
        }
    }
    if (lastSep >= 0) {
        hidden[lastSep] = true;
    }

    int nTools = 0;
    for (int i = 0; i < n; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        if (!hidden[i] && bi.cmdId != 0 && bi.cmdId != PageInfoId && len(bi.toolTip) > 0) {
            nTools++;
        }
    }
    out.Append(fmt("buttons=%d tooltipTools=%d\n", n, nTools));
    out.Append(fmt("zoomText=%s\n", ToolbarZoomTextTemp(win)));
    for (int i = 0; i < gLayoutButtonsCount; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        if (bi.cmdId == CmdZoomCustom && bi.isText) {
            out.Append(fmt("zoomTip=%s\n", MainToolbarTipTemp(i, bi)));
        }
    }

    int toolIdx = 0;
    for (int i = 0; i < n; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        // the page box has no icon but still owns a bounds slot
        Rect r{};
        if (!hidden[i] && bi.cmdId != 0) {
            r = GetToolbarButtonRect(win, bi.cmdId);
        }
        // the drop-down takes its button's tooltip, so the bubble does not sit on it
        Str text = bi.toolTip;
        if (win->toolbar->hoverCmdId == bi.cmdId) {
            text = StrL("");
        }
        out.Append(fmt("idx=%d cmd=%d hidden=%d rect=%d,%d,%d,%d text=%s\n", i, bi.cmdId, hidden[i] ? 1 : 0, r.x, r.y,
                       r.x + r.dx, r.y + r.dy, text));
        bool enabled = bi.cmdId != 0 && IsCmdEnabled(win, bi.cmdId, ctx);
        out.Append(fmt("button-enabled idx=%d enabled=%d text=%s\n", i, enabled ? 1 : 0, text));
        if (!hidden[i] && bi.cmdId != 0 && bi.cmdId != PageInfoId && len(bi.toolTip) > 0) {
            out.Append(fmt("tool=%d uid=%d rect=%d,%d,%d,%d\n", toolIdx, bi.cmdId, r.x, r.y, r.x + r.dx, r.y + r.dy));
            toolIdx++;
        }
    }

    bool annotationsVisible = AnnotRowVisible(win);
    bool buttonsEnabled = !IsPlacingAnnotation(win);
    out.Append(fmt("annotationButtons=%d visible=%d\n", kPdfAnnotationButtonsCount, annotationsVisible ? 1 : 0));
    WindowTab* tab = win->CurrentTab();
    TempStr base = tab ? path::GetBaseNameTemp(tab->filePath) : TempStr{};
    for (int i = 0; i < kPdfAnnotationButtonsCount; i++) {
        const ToolbarButtonInfo& bi = gPdfAnnotationButtons[i];
        bool isSep = bi.cmdId == 0 || !HasToolbarButtonContent(bi);
        CommandVisibility v =
            isSep ? CommandVisibility::Hide : GetCommandVisibility(bi.cmdId, *ctx, CommandSurface::Toolbar);
        bool shown = annotationsVisible && !CommandShouldRemove(v);
        bool enabled = shown && buttonsEnabled && !CommandShouldDisable(v);
        Rect r{};
        if (shown) {
            r = GetToolbarButtonRect(win, bi.cmdId);
        }
        Str tip{};
        bool tipTaken = win->toolbar->hoverCmdId == bi.cmdId;
        if (!tipTaken && len(bi.toolTip) > 0) {
            if (bi.cmdId == CmdSaveAnnotations && len(base) > 0) {
                tip = ToolbarTipTemp(bi.cmdId, fmt(Tr("Save changes to %s").s, base), false);
            } else {
                tip = ToolbarTipTemp(bi.cmdId, bi.toolTip, true);
            }
        }
        out.Append(fmt("annotation-idx=%d cmd=%d hidden=%d enabled=%d rect=%d,%d,%d,%d text=%s tip=%s\n", i, bi.cmdId,
                       shown ? 0 : 1, enabled ? 1 : 0, r.x, r.y, r.x + r.dx, r.y + r.dy, bi.toolTip, tip));
    }
    out.Append(AnnotFilterToolbarStateTemp(win));
    out.Append(HoverDropdownStateTemp(win));
    *exitCodeOut = 0;
    return ToStrTemp(out);
}

Rect GetToolbarButtonRect(MainWindow* win, int cmdId) {
    if (!win || !win->toolbar || !win->toolbar->ui) {
        return {};
    }
    if (!win->isToolbarVisible && !win->toolbar->overlayShown) {
        return {};
    }
    ToolbarUI* ui = win->toolbar->ui;
    for (int i = 0; i < len(ui->btnCmds); i++) {
        if (ui->btnCmds[i] == cmdId) {
            return FromGpui(ui->btnBounds[i]);
        }
    }
    return {};
}

// ng: orig pushes the label into a VirtText; here it lands in the Toolbar and
// the next frame draws it. Returns true when it changed.
static bool ComputePageText(MainWindow* win, int pageCount) {
    Toolbar* tb = Tb(win);
    tb->hasChapters = ShowChapterUi(win->ctrl);

    if (pageCount > 0 && tb->hasChapters) {
        str::ReplaceWithCopy(&tb->chapterTotal, fmt(" / %d", win->ctrl->ChapterCount()));
    }
    ToolbarPageText text = GetToolbarPageText(win->ctrl, pageCount);
    if (tb->pageTotalDigits == text.digits && str::Eq(tb->pageTotalPrefix, text.prefix) &&
        str::Eq(tb->pageTotalNumber, text.number) && str::Eq(tb->pageTotal, text.suffix)) {
        return false;
    }
    tb->pageTotalDigits = text.digits;
    str::ReplaceWithCopy(&tb->pageTotalPrefix, text.prefix);
    str::ReplaceWithCopy(&tb->pageTotalNumber, text.number);
    str::ReplaceWithCopy(&tb->pageTotal, text.suffix);
    return true;
}

void UpdateToolbarPageText(MainWindow* win, int pageCount, bool) {
    if (ComputePageText(win, pageCount)) {
        AppShellInvalidate(win);
    }
}

// --- the overlay toolbar ----------------------------------------------------

static void SetOverlayShown(MainWindow* win, bool shown) {
    Toolbar* tb = Tb(win);
    if (shown == tb->overlayShown) {
        return;
    }
    tb->overlayShown = shown;
    tb->overlayHide.Cancel();
    logf("ToolbarOverlay: %s\n", shown ? StrL("shown") : StrL("hidden"));
    AppShellInvalidate(win);
}

void RevealOverlayToolbar(MainWindow* win) {
    if (!win->isToolbarOverlay) {
        return;
    }
    Tb(win)->overlayHide.Cancel();
    SetOverlayShown(win, true);
}

// when the overlay toolbar sits at the bottom, lift it above the horizontal
// scrollbar so it doesn't cover it. The height is reserved even when the
// scrollbar isn't currently visible, so the toolbar's position is stable.
static int OverlayToolbarBottomScrollbarOffset() {
    if (ScrollbarsAreHidden()) {
        return 0;
    }
    if (ScrollbarsUseOverlay()) {
        // smart/overlay: the thick overlay scrollbar height
        return DpiScale(16);
    }
    return DpiGetSystemMetrics(SM_CYHSCROLL);
}

// top of the overlay toolbar in frame coords (orig's OverlayToolbarRect)
static int OverlayToolbarY(MainWindow* win) {
    Rect canvas = win->canvasRc;
    if (!ToolbarAtBottom()) {
        // below a revealed hidden caption (#6537)
        return std::max(canvas.y, AppShellRevealedCaptionDy(win));
    }
    return canvas.y + canvas.dy - Tb(win)->rowDy - OverlayToolbarBottomScrollbarOffset();
}

// orig's reveal band: it spans the full canvas width so the toolbar also
// appears when the mouse is to the left or right of it, and extends a bit past
// the toolbar (toward the page) so it shows before the cursor reaches it
static Rect OverlayRevealBand(MainWindow* win) {
    Rect canvas = win->canvasRc;
    int rowDy = Tb(win)->rowDy;
    int my = DpiScale(16);
    int tbY = OverlayToolbarY(win);
    int bandY = ToolbarAtBottom() ? (tbY - my) : tbY;
    return Rect{canvas.x, bandY, canvas.dx, rowDy + my};
}

// re-evaluate overlay toolbar visibility based on the cursor's position; the
// canvas calls this on every mouse move, as orig's does
void UpdateOverlayToolbarForMouse(MainWindow* win, Point ptInFrame) {
    if (!win->isToolbarOverlay) {
        return;
    }
    Toolbar* tb = Tb(win);
    bool show = OverlayRevealBand(win).Contains(ptInFrame) || IsToolbarPageBoxFocused(win);
    if (show) {
        RevealOverlayToolbar(win);
        return;
    }
    // don't hide immediately; give the user kDelayToolbarHide to come back
    if (tb->overlayShown && !tb->overlayHide.IsArmed()) {
        tb->overlayHide.Arm(kDelayToolbarHide);
    }
}

void ShowOrHideToolbar(MainWindow* win) {
    bool show = ShouldShowToolbar(win);
    bool overlay = ShouldOverlayToolbar(win);
    if (show == win->isToolbarVisible && overlay == win->isToolbarOverlay) {
        return;
    }
    bool enteredOverlay = overlay && !win->isToolbarOverlay;
    win->isToolbarVisible = show;
    win->isToolbarOverlay = overlay;
    Toolbar* tb = Tb(win);
    if (!overlay) {
        tb->overlayShown = false;
        tb->overlayHide.Cancel();
    }
    if (enteredOverlay) {
        // reveal immediately on entering overlay mode (e.g. via F8) so the
        // change is visible; it auto-hides after kDelayToolbarHide
        tb->overlayShown = true;
        tb->overlayHide.Arm(kDelayToolbarHide);
    }
    // move the focus out of the toolbar when it goes away
    if (!show && !overlay && IsToolbarPageBoxFocused(win) && win->gpuiWin) {
        InputBlurWhereFocused(tb->pageEdit, win->gpuiWin);
        InputBlurWhereFocused(tb->chapterEdit, win->gpuiWin);
    }
    AppShellInvalidate(win);
}

// --- the zoom drop-down -----------------------------------------------------

static bool CmdIsAnnotColorDropdown(int cmdId) {
    return AnnotPresetColorSetting(cmdId) != nullptr;
}

static bool CmdHasHoverDropdown(MainWindow* win, int cmdId) {
    return (IsConfigureViewButton(cmdId) && win->AsFixed()) || cmdId == CmdZoomIn || cmdId == CmdZoomOut ||
           cmdId == CmdSaveAnnotations || CmdIsAnnotColorDropdown(cmdId);
}

void HideToolbarHoverDropdown(MainWindow* win) {
    Toolbar* tb = win ? win->toolbar : nullptr;
    if (!tb) {
        return;
    }
    tb->hoverCmdId = 0;
    tb->hoverAnchorCmdId = 0;
    tb->hoverPendingCmdId = 0;
    tb->hoverOpen.Cancel();
    tb->hoverClose.Cancel();
    DismissConfigureViewDropdown(win);
    if (tb->ui) {
        FreeHoverItems(tb->ui);
        ResetHoverLock(tb->ui);
    }
}

static bool ZoomHoverGroup(int cmdId) {
    return cmdId == CmdZoomIn || cmdId == CmdZoomOut;
}

// Keep the panel and its anchor when crossing between paired buttons.
static void SwitchHoverButton(MainWindow* win, int cmdId) {
    Toolbar* tb = win->toolbar;
    int anchor = tb->hoverAnchorCmdId;
    bool same = (ZoomHoverGroup(anchor) && ZoomHoverGroup(cmdId)) ||
                (IsConfigureViewButton(anchor) && IsConfigureViewButton(cmdId));
    if (!same) {
        HideToolbarHoverDropdown(win);
        tb->hoverGen++;
        tb->hoverAnchorCmdId = cmdId;
    }
    tb->hoverCmdId = cmdId;
}

// dips of the frame to screen pixels. The dump's rects are screen pixels, the
// same as orig's VirtHost::ToScreen.
static Rect HoverBoundsScreen(MainWindow* win, gp::Bounds b) {
    float k = CanvasScale(win);
    if (!(k > 0)) {
        k = 1;
    }
#if !OS_WIN
    // content rect and gpui bounds are both points; CanvasScale is dips per pixel
    k = 1;
#endif
    Point origin = AppShellContentOrigin(win);
    int ox = origin.x;
    int oy = origin.y;
    int x = ox + (int)(b.x / k + 0.5f);
    int y = oy + (int)(b.y / k + 0.5f);
    int x2 = ox + (int)((b.x + b.w) / k + 0.5f);
    int y2 = oy + (int)((b.y + b.h) / k + 0.5f);
    return Rect{x, y, x2 - x, y2 - y};
}

// The rows/cells of the drop-down that is up, in screen coordinates.
static TempStr HoverDropdownStateTemp(MainWindow* win) {
    Toolbar* tb = win ? win->toolbar : nullptr;
    ToolbarUI* ui = tb ? tb->ui : nullptr;
    int cmd = tb ? tb->hoverCmdId : 0;
    if (!ui || cmd == 0 || ui->hoverBox.w < 1 || ui->hoverBox.h < 1 || (len(ui->hoverItems) == 0 && !tb->viewPopup)) {
        return fmt("dropdown cmd=%d items=0\n", cmd);
    }
    str::Builder out;
    Rect box = HoverBoundsScreen(win, ui->hoverBox);
    Color bg = TbBgColor();
    Color shade = TbSubtleBgColor();
    out.Append(fmt("dropdown cmd=%d items=%d box=%d,%d,%d,%d bg=%u shade=%u gen=%d\n", cmd, len(ui->hoverItems), box.x,
                   box.y, box.Right(), box.Bottom(), (unsigned)bg, (unsigned)shade, tb->hoverGen));
    for (int i = 0; i < len(ui->hoverItems); i++) {
        HoverDumpItem& it = ui->hoverItems[i];
        Rect r = HoverBoundsScreen(win, it.bounds);
        out.Append(fmt("dropdown-item idx=%d cmd=%d current=%d rect=%d,%d,%d,%d text=%s\n", i, it.cmdId,
                       it.isCurrent ? 1 : 0, r.x, r.y, r.Right(), r.Bottom(), it.text));
        out.Append(fmt("dropdown-dip idx=%d rect=%d,%d,%d,%d\n", i, (int)it.bounds.x, (int)it.bounds.y,
                       (int)(it.bounds.x + it.bounds.w), (int)(it.bounds.y + it.bounds.h)));
        if (it.isRight) {
            out.Append(fmt("dropdown-right idx=%d\n", i));
        }
    }
    return ToStrTemp(out);
}

// The overlay is relative to the frame. Anchor its bottom edge when the
// toolbar is below the document so the panel can grow upward as it lays out.
static gp::El* PlaceHoverPanel(MainWindow* win, gp::El* panel, Rect anchor) {
    if (ToolbarAtBottom()) {
        return panel->Bottom((float)(win->frameRc.dy - anchor.y));
    }
    return panel->Top((float)anchor.Bottom());
}

// Slots for the items about to be built. Reserve first so BoundsOut pointers
// stay put while the elements are created.
static void BeginHoverDump(ToolbarUI* ui, int n) {
    FreeHoverItems(ui);
    VecReserve(ui->hoverItems, n);
}

static HoverDumpItem* AddHoverDumpItem(ToolbarUI* ui, int cmdId, Str text, bool isCurrent, bool isRight) {
    HoverDumpItem it;
    it.cmdId = cmdId;
    it.isCurrent = isCurrent;
    it.isRight = isRight;
    it.text = str::Dup(text);
    VecAppend(ui->hoverItems, it);
    return &ui->hoverItems[len(ui->hoverItems) - 1];
}

struct ToolbarHoverMenuItem {
    Str svgIcon;
    Str text;
    int cmdId = 0;
    bool enabled = true;
};

static gp::El* ToolbarIcon(gp::Ctx* cx, Str svg, int iconSize, Color col);

// orig's NewToolbarHoverMenu / ToolbarHoverRow
static gp::El* NewToolbarHoverMenu(MainWindow* win, gp::Ctx* cx, const Vec<ToolbarHoverMenuItem>& items) {
    Toolbar* tb = Tb(win);
    ToolbarUI* ui = Ui(win);
    const gp::Theme& th = gp::ThemeNow(cx->app);
    BeginHoverDump(ui, len(items));
    gp::El* box = gp::Div(cx->a)
                      ->FlexCol()
                      ->ItemsStretch()
                      ->Absolute()
                      ->Bg(ToGpui(TbBgColor()))
                      ->Border(1, th.border)
                      ->BoundsOut(&ui->hoverBox)
                      ->OnHover(gp::ListenTo(ui->view, &ToolbarView::OnStripHover));
    for (const ToolbarHoverMenuItem& it : items) {
        Color col = it.enabled ? TbTextColor() : TbDisabledColor();
        HoverDumpItem* slot = AddHoverDumpItem(ui, it.cmdId, it.text, false, false);
        gp::El* row = gp::Div(cx->a)
                          ->FlexRow()
                          ->ItemsCenter()
                          ->PadX((float)DpiScale(kHoverRowPadX))
                          ->PadY((float)DpiScale(kHoverRowPadY))
                          ->Gap((float)DpiScale(kHoverRowIconGapX))
                          ->BoundsOut(&slot->bounds);
        if (it.enabled) {
            row->HoverBg(ToGpui(TbHoverColor()))
                ->PathClick(GpuiDup(cx->a, fmt("tb-hover-row-%d", it.cmdId)))
                ->OnClick(gp::ListenTo(ui->view, &ToolbarView::OnStripCell, (intptr_t)it.cmdId));
        }
        row->Child(ToolbarIcon(cx, it.svgIcon, tb->iconSize, col));
        row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, it.text))->Font(12)->Fg(ToGpui(col)));
        TempStr shortcut = ShortcutsForCmdTemp(it.cmdId, 1);
        if (len(shortcut) > 0) {
            // right-aligned and dimmer, the way a menu shows its accelerator
            row->Child(gp::Div(cx->a)->Flex1()->MinW((float)DpiScale(kHoverRowShortcutGapX - kHoverRowIconGapX)));
            row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, shortcut))->Font(12)->Fg(ToGpui(TbDisabledColor())));
        }
        box->Child(row);
    }
    return box;
}

// The Save button's drop-down: the three ways to end an editing session.
static gp::El* BuildSaveHoverMenu(MainWindow* win, gp::Ctx* cx) {
    Rect anchor = GetToolbarButtonRect(win, CmdSaveAnnotations);
    if (anchor.IsEmpty()) {
        return nullptr;
    }
    WindowTab* tab = win->CurrentTab();
    auto* ctx = NewBuildMenuCtx(tab, Point{0, 0});
    AutoCall delCtx(DeleteBuildMenuCtx, ctx);
    bool dirty = ctx->hasUnsavedAnnotations;

    TempStr base = tab ? path::GetBaseNameTemp(tab->filePath) : TempStr{};
    Str saveText = Tr("Save Changes to Existing PDF");
    if (len(base) > 0) {
        saveText = fmt(Tr("Save Changes to %s").s, base);
    }

    Vec<ToolbarHoverMenuItem> items;
    VecAppend(items, {Str(gIconSave), saveText, CmdSaveAnnotations, dirty});
    VecAppend(items, {Str(gIconSaveToNewFile), Tr("Save Changes to a New PDF"), CmdSaveAnnotationsNewFile, dirty});
    VecAppend(items, {Str(gIconTrash), Tr("Discard Changes"), CmdDiscardChanges, dirty});
    gp::El* box = NewToolbarHoverMenu(win, cx, items);
    // Align the left edges of the button and menu.
    return PlaceHoverPanel(win, box->Left((float)anchor.x), anchor);
}

static gp::El* StripCell(MainWindow* win, gp::Ctx* cx, Str text, int cmdId, bool isCurrent, bool isRightHalf) {
    gp::El* cell = gp::Div(cx->a)
                       ->FlexRow()
                       ->ItemsCenter()
                       ->JustifyCenter()
                       ->MinW(44)
                       ->PadX((float)DpiScale(kHoverCellPadX))
                       ->PadY((float)DpiScale(kHoverRowPadY))
                       ->HoverBg(ToGpui(TbHoverColor()))
                       ->PathClick(GpuiDup(cx->a, fmt("tb-zoom-%d", cmdId)))
                       ->OnClick(gp::ListenTo(Ui(win)->view, &ToolbarView::OnStripCell, (intptr_t)cmdId));
    if (isRightHalf) {
        cell->Bg(ToGpui(TbSubtleBgColor()));
    }
    // every cell keeps the border, so boxing the current level does not change
    // the strip's width and slide it out from under the mouse
    Color edge = isCurrent ? TbTextColor() : (isRightHalf ? TbSubtleBgColor() : TbBgColor());
    cell->Border(1, ToGpui(edge));
    cell->Child(gp::TextEl(cx->a, GpuiDup(cx->a, text))->Font(12)->Fg(ToGpui(TbTextColor())));
    return cell;
}

// The zoom buttons' drop-down: the levels as a compact pyramid centred on the
// button, the one in use boxed. A pyramid rather than one long row: the middle
// of the list goes in the top row, next to the button, and each row below it
// holds what surrounds the middle, down to the two extremes.
static gp::El* BuildZoomStrip(MainWindow* win, gp::Ctx* cx) {
    Toolbar* tb = Tb(win);
    ToolbarUI* ui = Ui(win);
    int anchorCmd = tb->hoverAnchorCmdId != 0 ? tb->hoverAnchorCmdId : tb->hoverCmdId;
    Rect anchor = GetToolbarButtonRect(win, anchorCmd);
    if (anchor.IsEmpty() || !win->ctrl) {
        return nullptr;
    }
    Vec<ZoomHoverLevel> levels;
    ZoomHoverLevels(levels);
    int n = len(levels);
    if (n == 0) {
        return nullptr;
    }
    int currentIdx = ZoomHoverCurrentIdx(win, levels);
    VecReset(ui->stripCmds);
    // last frame's width. The guess below is only for the frame it first opens,
    // before gpui has laid the pyramid out.
    float laidW = ui->hoverBox.w;
    BeginHoverDump(ui, n);
    for (int i = 0; i < n; i++) {
        AddHoverDumpItem(ui, levels[i].cmdId, ZoomLevelStrExact(levels[i].zoom), i == currentIdx, false);
    }

    const gp::Theme& th = gp::ThemeNow(cx->app);
    gp::El* box = gp::Div(cx->a)
                      ->FlexCol()
                      ->ItemsStretch()
                      ->Absolute()
                      ->Bg(ToGpui(TbBgColor()))
                      ->Border(1, th.border)
                      ->BoundsOut(&ui->hoverBox)
                      ->OnHover(gp::ListenTo(ui->view, &ToolbarView::OnStripHover));

    int top = HoverPyramidTopRow(n);
    int lo = (n - top) / 2;
    int hi = lo + top;
    // orig's isRightHalf: the top row splits at its own middle, and everything
    // past that point is on the larger side in every row
    int firstRight = lo + (top / 2);

    // orig's PaintHoverDropdownRightHalf: the values above the middle get their
    // own ground, and each band runs to the right edge, covering the empty
    // space beside a short row as well. The two equal fillers center the row
    auto addRow = [&](int a0, int a1, int b0, int b1) {
        gp::El* row = gp::Div(cx->a)->FlexRow()->ItemsStretch()->W(gp::kFill);
        row->Child(gp::Div(cx->a)->Flex1());
        auto addCell = [&](int i) {
            bool isRight = i >= firstRight;
            ui->hoverItems[i].isRight = isRight;
            Str text = ui->hoverItems[i].text;
            gp::El* cell = StripCell(win, cx, text, levels[i].cmdId, i == currentIdx, isRight);
            cell->BoundsOut(&ui->hoverItems[i].bounds);
            row->Child(cell);
            VecAppend(ui->stripCmds, levels[i].cmdId);
        };
        for (int i = a0; i < a1; i++) {
            addCell(i);
        }
        for (int i = b0; i < b1; i++) {
            addCell(i);
        }
        row->Child(gp::Div(cx->a)->Flex1()->Bg(ToGpui(TbSubtleBgColor())));
        box->Child(row);
    };

    addRow(lo, hi, 0, 0);
    int rowLen = top - 1;
    while (lo > 0 || hi < n) {
        int nLeft = std::min(lo, (rowLen + 1) / 2);
        int nRight = std::min(n - hi, rowLen - nLeft);
        nLeft = std::min(lo, rowLen - nRight);
        addRow(lo - nLeft, lo, hi, hi + nRight);
        lo -= nLeft;
        hi += nRight;
        rowLen = std::max(rowLen - 1, 1);
    }

    // hangs off the middle of the button (orig's centerOnButton), then stays put
    float x = ui->hoverLockX;
    if (!ui->hoverPosLocked || ui->hoverRecenter) {
        float stripDx = laidW > 1 ? laidW : (float)(top * (DpiScale(kHoverCellPadX) * 2 + 44));
        x = (float)anchor.x + ((float)anchor.dx - stripDx) / 2;
        x = limitValue(x, 0.f, std::max(0.f, (float)win->frameRc.dx - stripDx));
        if (laidW > 1) {
            ui->hoverPosLocked = true;
            ui->hoverLockX = x;
        } else {
            ui->hoverRecenter = true;
        }
    }
    return PlaceHoverPanel(win, box->Left(x), anchor);
}

// what the button is, as its tooltip says, since the drop-down takes the
// tooltip's place
static Str AnnotButtonTitle(int cmdId) {
    for (int pi = 0; pi < kPdfAnnotationButtonsCount; pi++) {
        const ToolbarButtonInfo& bi = gPdfAnnotationButtons[pi];
        if (bi.cmdId == cmdId && len(bi.toolTip) > 0) {
            return trans::GetTranslation(bi.toolTip);
        }
    }
    return {};
}

// An annotation button's drop-down (orig's BuildAnnotColorsHoverMenu /
// MakeAnnotColorsPanel): a label, the preset colors as discs with the one the
// button makes its annotations in ringed, a pencil that opens the color dialog
// on the whole set, plus the ink Thickness slider.
static gp::El* BuildAnnotColorStrip(MainWindow* win, gp::Ctx* cx) {
    Toolbar* tb = Tb(win);
    int cmdId = tb->hoverCmdId;
    Rect anchor = GetToolbarButtonRect(win, cmdId);
    if (anchor.IsEmpty()) {
        return nullptr;
    }
    Color current = AnnotColorForCmd(cmdId);
    EnsureAnnotPresetColor(cmdId, current);
    Vec<Color> colors;
    AnnotPresetColors(cmdId, colors);
    if (len(colors) == 0) {
        return nullptr;
    }
    ToolbarUI* ui = Ui(win);
    bool hasThickness = cmdId == CmdCreateAnnotInk;
    int width = 0;
    if (hasThickness) {
        width = limitValue(gSettings->annotations.inkBorderWidth, kInkThicknessMin, kInkThicknessMax);
    }
    // the slider is one more slot; reserving after the swatches would move the
    // bounds the swatches already point at
    BeginHoverDump(ui, len(colors) + (hasThickness ? 1 : 0));
    for (int i = 0; i < len(colors); i++) {
        bool on = SameColorAndAlpha(colors[i], current);
        AddHoverDumpItem(ui, cmdId, SerializeColorTemp(colors[i]), on, false);
    }
    int sliderIdx = -1;
    if (hasThickness) {
        sliderIdx = len(ui->hoverItems);
        AddHoverDumpItem(ui, cmdId, fmt("thickness=%d", width), false, false);
    }
    VecReset(ui->stripCmds);

    const gp::Theme& th = gp::ThemeNow(cx->app);
    gp::El* box = gp::Div(cx->a)
                      ->FlexCol()
                      ->Gap(6)
                      ->Pad((float)DpiScale(6))
                      ->Absolute()
                      ->Bg(ToGpui(TbBgColor()))
                      ->Border(1, th.border)
                      ->BoundsOut(&ui->hoverBox)
                      ->OnHover(gp::ListenTo(ui->view, &ToolbarView::OnStripHover));
    // a note's color fills its icon, behind the note
    Str label = (cmdId == CmdCreateAnnotText) ? Tr("Background Color") : Tr("Color");
    gp::El* labelRow = gp::Div(cx->a)->FlexRow()->ItemsCenter()->JustifyBetween()->Gap((float)DpiScale(16));
    labelRow->Child(gp::TextEl(cx->a, GpuiDup(cx->a, label))->Font(12)->Fg(ToGpui(TbTextColor())));
    Str title = AnnotButtonTitle(cmdId);
    if (len(title) > 0) {
        labelRow->Child(gp::TextEl(cx->a, GpuiDup(cx->a, title))->Font(12)->Fg(ToGpui(TbTextColor())));
    }
    box->Child(labelRow);

    gp::El* colorRow = gp::Div(cx->a)->FlexRow()->ItemsCenter()->Gap(4);
    float d = (float)DpiScale(20);
    for (int i = 0; i < len(colors); i++) {
        Color c = colors[i];
        // the swatch's command id is the color, tagged so OnAnnotSwatch can
        // tell it from a zoom cell
        gp::El* sw = gp::Div(cx->a)
                         ->W(d)
                         ->H(d)
                         ->Radius(d / 2)
                         ->Bg(ToGpui(c))
                         ->Cursor(gp::CursorKind::Pointer)
                         ->BoundsOut(&ui->hoverItems[i].bounds)
                         ->PathClick(GpuiDup(cx->a, fmt("tb-annot-col-%d", i)))
                         ->OnClick(gp::ListenTo(ui->view, &ToolbarView::OnAnnotSwatch, (intptr_t)i));
        if (SameColorAndAlpha(c, current)) {
            sw->Border(2, ToGpui(TbTextColor()));
        } else {
            sw->Border(1, ToGpui(TbEdgeColor()));
        }
        colorRow->Child(sw);
    }
    // the pencil opens the color dialog on the whole set
    float pad = (float)DpiScale(kAnnotSwatchPad);
    gp::El* editBtn = gp::Div(cx->a)
                          ->Pad(pad)
                          ->HoverBg(ToGpui(TbHoverColor()))
                          ->Cursor(gp::CursorKind::Pointer)
                          ->Tip(ToGpui(Tr("Edit colors")))
                          ->PathClick(GStrL("tb-annot-col-edit"))
                          ->OnClick(gp::ListenTo(ui->view, &ToolbarView::OnAnnotColorsEdit, (intptr_t)cmdId));
    editBtn->Child(ToolbarIcon(cx, Str(gIconEditAnnotations), tb->iconSize, TbTextColor()));
    colorRow->Child(editBtn);
    box->Child(colorRow);
    float stripDx = (float)(len(colors) * (DpiScale(20) + 4) + 2 * DpiScale(6)) + (float)tb->iconSize + 2 * pad;
    if (hasThickness) {
        if (!ui->inkThicknessInit) {
            ui->inkThickness = gp::SliderStateNew(kInkThicknessMin, kInkThicknessMax, gp::SliderSingle((float)width));
            ui->inkThicknessInit = true;
        } else if (!ui->inkThickness.dragging) {
            gp::SliderSetValue(&ui->inkThickness, gp::SliderSingle((float)width));
        }
        gp::El* sliderRow = gp::Div(cx->a)->FlexRow()->ItemsCenter()->Gap(6);
        sliderRow->Child(gp::TextEl(cx->a, ToGpui(Tr("Thickness")))->Font(12)->Fg(th.foreground));
        // ng: the listener goes to the component; Slider::IntoEl() replaces
        // the one set on the state
        sliderRow->Child(gpc::Slider::New(cx, GStrL("tb-ink-thickness"), &ui->inkThickness)
                             ->OnChange(gp::ListenTo(ui->view, &ToolbarView::OnInkThickness))
                             ->W(160)
                             ->IntoEl()
                             ->BoundsOut(&ui->hoverItems[sliderIdx].bounds));
        sliderRow->Child(gp::TextEl(cx->a, GpuiDup(cx->a, fmt("%d", width)))->Font(12)->Fg(th.foreground)->MinW(16));
        box->Child(sliderRow);
        stripDx = std::max(stripDx, (float)DpiScale(240));
    }
    float x = (float)anchor.x + ((float)anchor.dx - stripDx) / 2;
    x = limitValue(x, 0.f, std::max(0.f, (float)win->frameRc.dx - stripDx));
    return PlaceHoverPanel(win, box->Left(x), anchor);
}

// --- the row ----------------------------------------------------------------

// a separator is a gap between button groups, not a line
static gp::El* ToolbarSeparator(gp::Ctx* cx, int rowDy) {
    return gp::Div(cx->a)->W((float)DpiScale(12))->H((float)rowDy)->Shrink0();
}

// orig's toolbar font: UIFontSize when set, no bigger than the button row
// leaves room for; ng's own defPx otherwise
static float TbFontPx(Toolbar* tb, float defPx) {
    int px = GetUserUiFontSize();
    if (px <= 0) {
        return defPx;
    }
    int maxPx = tb->iconSize - 2 * DpiScale(2) - 2;
    return (float)std::max(std::min(px, maxPx), 9);
}

static gp::El* ToolbarIcon(gp::Ctx* cx, Str svg, int iconSize, Color col) {
    return gpc::Icon::New(cx, gp::IconName::None)
        ->Data(ToGpui(svg))
        ->Size((float)iconSize)
        ->Color(ToGpui(col))
        ->IntoEl();
}

static ToolbarSplitState& SplitState(ToolbarUI* ui, int cmdId) {
    return cmdId == CmdToggleAutoOcr ? ui->ocr : ui->readAloud;
}

static gpc::PopupMenu* SplitPopupFromModel(MainWindow* win, gp::Ctx* cx, MenuModel* model, Str id) {
    gpc::PopupMenu* menu = gpc::PopupMenu::New(cx, GpuiDup(cx->a, id))->MinW(220);
    if (!model) {
        return menu;
    }
    int i = -1;
    for (const MenuItemModel& it : model->items) {
        i++;
        if (it.separator) {
            menu->Separator();
            continue;
        }
        gp::Str label = GpuiDup(cx->a, ParseMenuAccelTextTemp(it.title).display);
        if (it.submenu) {
            TempStr subId = fmt("%s-%d", id, i);
            menu->Submenu(label, SplitPopupFromModel(win, cx, it.submenu, subId));
            menu->Disabled(it.disabled);
            continue;
        }
        // ng: a menu item's action is dispatched from the focused element,
        // which the button is no ancestor of, so the items call back directly
        menu->Menu(label)->OnClick(gp::ListenTo(Ui(win)->view, &ToolbarView::OnSplitMenuItem, (intptr_t)it.cmdId));
        menu->Disabled(it.disabled);
        menu->Checked(it.checked);
    }
    return menu;
}

static gpc::PopupMenu* ToolbarContextPopupFromModel(gp::Ctx* cx, MenuModel* model, Str id) {
    gpc::PopupMenu* menu = gpc::PopupMenu::New(cx, GpuiDup(cx->a, id))->MinW(200);
    if (!model) {
        return menu;
    }
    int i = -1;
    for (const MenuItemModel& it : model->items) {
        i++;
        if (it.separator) {
            menu->Separator();
            continue;
        }
        gp::Str label = GpuiDup(cx->a, ParseMenuAccelTextTemp(it.title).display);
        if (it.submenu) {
            TempStr subId = fmt("%s-%d", id, i);
            menu->Submenu(label, ToolbarContextPopupFromModel(cx, it.submenu, subId));
            menu->Disabled(it.disabled);
            continue;
        }
        menu->MenuWithAction(label, ActToolbarMenu(), (intptr_t)it.cmdId);
        menu->Disabled(it.disabled);
        menu->Checked(it.checked);
    }
    return menu;
}

// orig's VirtIconButton::DropdownDx(): the width of the arrow inside the button
constexpr int kIconBtnDropdownDx = 12;

static void ShowSplitMenu(MainWindow* win, gp::Ctx* cx, int cmdId) {
    OpenPopupMenuAt(cx, SplitState(Ui(win), cmdId).popup, 0, (float)Tb(win)->rowDy);
    AppShellInvalidate(win);
}

// orig's VirtIconButton with hasDropdown: the arrow is part of the button, the
// hover lights up the half the mouse is over and the click's x decides whether
// the command or the menu runs
static gp::El* ToolbarSplitGroup(MainWindow* win, gp::Ctx* cx, int cmdId, gp::El* b, gp::El* icon, Color fg,
                                 bool enabled) {
    Toolbar* tb = Tb(win);
    ToolbarUI* ui = Ui(win);
    auto& split = SplitState(ui, cmdId);
    auto* state = split.popup.Get(cx);
    bool ocr = cmdId == CmdToggleAutoOcr;
    MenuModel* menu = nullptr;
    if (state && state->open) {
        if (ocr) {
            auto* ctx = NewBuildMenuCtx(win->CurrentTab(), {});
            menu = BuildMenuFromDef(menuDefOcr, ctx);
            DeleteBuildMenuCtx(ctx);
        } else {
            ReadAloudLoadVoices();
            menu = new MenuModel();
            RebuildReadAloudMenu(win, menu);
        }
    }

    int iconPad = DpiScale(6);
    int dropDx = DpiScale(kIconBtnDropdownDx);
    b->PadX(0)
        ->W((float)(tb->iconSize + 2 * iconPad + dropDx))
        ->OnMouseMove(gp::ListenTo(ui->view, &ToolbarView::OnSplitButtonMove, (intptr_t)cmdId))
        ->OnMouseDown(gp::ListenTo(ui->view, &ToolbarView::OnSplitButtonDown, (intptr_t)cmdId));
    gp::El* action = gp::Div(cx->a)->FlexRow()->Flex1()->H((float)tb->rowDy)->ItemsCenter()->JustifyCenter();
    action->Child(icon);
    gp::El* drop =
        gp::Div(cx->a)->FlexRow()->W((float)dropDx)->H((float)tb->rowDy)->Shrink0()->ItemsCenter()->JustifyCenter();
    // U+25BE: the same small filled triangle as the Win32 TBSTYLE_EX_DRAWDDARROWS glyph
    drop->Child(gp::TextEl(cx->a, GStrL("\xE2\x96\xBE"))->Font(14)->Fg(ToGpui(fg)));
    if (enabled && split.hovered) {
        (split.hoverOnDropdown ? drop : action)->Bg(ToGpui(TbHoverColor()));
    }
    b->Child(action);
    b->Child(drop);

    Str menuId = ocr ? StrL("tb-ocr-menu") : StrL("tb-tts-menu");
    gpc::PopupMenu* popup = TrackPopup(cx, SplitPopupFromModel(win, cx, menu, menuId));
    DeleteMenuModel(menu);
    split.popup = popup->state;
    gp::El* group = gp::Div(cx->a)->FlexRow()->H((float)tb->rowDy)->Shrink0()->ItemsCenter()->Child(b);
    return BuildContextMenu(
        gpc::ContextMenu::New(cx, ocr ? GStrL("tb-ocr-ctx") : GStrL("tb-tts-ctx"))->Child(group)->Menu(popup));
}

static gp::El* ToolbarButton(MainWindow* win, gp::Ctx* cx, int idx, const ToolbarButtonInfo& bi, bool enabled,
                             bool checked) {
    Toolbar* tb = Tb(win);
    ToolbarUI* ui = Ui(win);
    int iconPad = DpiScale(6);
    Color fg = enabled ? TbTextColor() : TbDisabledColor();

    gp::El* b = gp::Div(cx->a)
                    ->FlexRow()
                    ->H((float)tb->rowDy)
                    ->Shrink0()
                    ->ItemsCenter()
                    ->JustifyCenter()
                    ->PadX((float)iconPad)
                    ->BoundsOut(&ui->btnBounds[idx])
                    // ng: gpui tracks the hover by click path, so a disabled
                    // button has one too, or it gets no tooltip / drop-down
                    ->PathClick(GpuiDup(cx->a, fmt("tb-btn-%d", idx)))
                    ->OnHover(gp::ListenTo(ui->view, &ToolbarView::OnButtonHover, (intptr_t)idx));
    if (checked) {
        b->Bg(ToGpui(TbSelectedColor()));
    }
    bool hasDropdown = ToolbarHasSplitMenu(bi.cmdId);
    if (enabled) {
        if (!hasDropdown) {
            b->HoverBg(ToGpui(TbHoverColor()));
        }
        b->Cursor(gp::CursorKind::Pointer)
            ->OnClick(gp::ListenTo(ui->view, &ToolbarView::OnButton, (intptr_t)idx))
            ->OnMouseUp(gp::ListenTo(ui->view, &ToolbarView::OnButtonUp, (intptr_t)idx));
    } else {
        // a disabled button still owns the right click: it must not open the
        // toolbar's own context menu
        b->OnMouseUp(gp::ListenTo(ui->view, &ToolbarView::OnItemUp));
    }
    bool noTranslate = idx >= gLayoutButtonsCount;
    if (bi.isText && bi.cmdId == CmdZoomCustom && !noTranslate) {
        // orig's ToolbarZoomButton: as wide as the widest zoom, so the buttons
        // after it don't move as the zoom changes
        float fontPx = TbFontPx(tb, 13);
        float widest = gp::MeasureText(&cx->win->paint, ToGpui(StrL("8888%")), fontPx, 0).w;
        b->W(widest + (float)(2 * iconPad));
        TempStr label = ToolbarZoomTextTemp(win);
        b->Child(gp::TextEl(cx->a, GpuiDup(cx->a, label))->Font(fontPx)->Fg(ToGpui(fg)));
        return b;
    }
    if (bi.isText) {
        Str label = noTranslate ? bi.toolTip : trans::GetTranslation(bi.toolTip);
        b->Child(gp::TextEl(cx->a, GpuiDup(cx->a, label))->Font(TbFontPx(tb, 13))->Fg(ToGpui(fg)));
        return b;
    }
    Str svg = bi.svgIcon ? bi.svgIcon : Str(bi.icon);
    // orig swaps the Read Aloud icon while a voice is speaking
    if (bi.cmdId == CmdToggleReadAloud && ReadAloudIsPlaying()) {
        svg = Str(gIconPauseSpeaking);
    }
    if (hasDropdown) {
        return ToolbarSplitGroup(win, cx, bi.cmdId, b, ToolbarIcon(cx, svg, tb->iconSize, fg), fg, enabled);
    }
    b->W((float)(tb->iconSize + 2 * iconPad));
    b->Child(ToolbarIcon(cx, svg, tb->iconSize, fg));
    return b;
}

// orig's gPdfAnnotationButtons row, under the toolbar. A placement mode owns
// the page until it ends, so every button is disabled for its duration.
static gp::El* BuildAnnotRow(MainWindow* win, gp::Ctx* cx, BuildMenuCtx* ctx) {
    if (!AnnotRowVisible(win)) {
        return nullptr;
    }
    Toolbar* tb = Tb(win);
    ToolbarUI* ui = Ui(win);
    bool buttonsEnabled = !IsPlacingAnnotation(win);

    // RTL packs this row to the right. The empty rest still drags the window.
    gp::El* row = gp::Div(cx->a)
                      ->W(gp::kFill)
                      ->H((float)tb->rowDy)
                      ->Shrink0()
                      ->ItemsCenter()
                      ->PadX((float)DpiScale(4))
                      ->Bg(ToGpui(TbBgColor()))
                      ->OnHover(gp::ListenTo(ui->view, &ToolbarView::OnBarHover))
                      ->OnScrollWheel(gp::ListenTo(ui->view, &ToolbarView::OnBarWheel));
    if (IsUIRtl()) {
        row->FlexRowReverse();
    } else {
        row->FlexRow();
    }
    bool prevVisibleNonSep = false;
    for (int i = 0; i < kPdfAnnotationButtonsCount; i++) {
        ToolbarButtonInfo bi = gPdfAnnotationButtons[i];
        if (bi.cmdId == 0 || !HasToolbarButtonContent(bi)) {
            if (prevVisibleNonSep) {
                row->Child(ToolbarSeparator(cx, tb->rowDy));
            }
            prevVisibleNonSep = false;
            continue;
        }
        // toolbar surface: Apply Redactions is omitted until this session has a mark
        CommandVisibility v = GetCommandVisibility(bi.cmdId, *ctx, CommandSurface::Toolbar);
        if (CommandShouldRemove(v)) {
            continue;
        }
        bool enabled = buttonsEnabled && !CommandShouldDisable(v);
        VecAppend(ui->btnCmds, bi.cmdId);
        row->Child(ToolbarButton(win, cx, len(ui->btnCmds) - 1, bi, enabled, IsCmdChecked(win, bi.cmdId)));
        prevVisibleNonSep = true;
    }
    row->Child(gp::Div(cx->a)->Flex1()->H(gp::kFill)->Click(gp::ClickWinCaption));
    return row;
}

// the page number box: "Page:" / "Chapter:", the chapter box for a document
// that has chapters, the page box and the " / N" after it
static void AddPageInfo(MainWindow* win, gp::Ctx* cx, gp::El* row) {
    Toolbar* tb = Tb(win);
    ToolbarUI* ui = Ui(win);
    Color fg = TbTextColor();
    // Old toolbar: the label HWND was text + kTextPaddingRight + kButtonSpacingX
    // so "Page:" and "/ N" were not flush against the edit
    float pageGap = (float)(DpiScale(kTextPaddingRight) + DpiScale(kButtonSpacingX));
    float smallGap = (float)DpiScale(4);
    float editDx = (float)DpiScale(52);
    float pageFontPx = TbFontPx(tb, 13);

    // the group stands in for the page box when a rect is asked for
    int idx = len(ui->btnCmds);
    VecAppend(ui->btnCmds, PageInfoId);
    gp::El* group =
        gp::Div(cx->a)->FlexRow()->H((float)tb->rowDy)->Shrink0()->ItemsCenter()->BoundsOut(&ui->btnBounds[idx]);

    auto text = [&](Str s, float padL, float padR) {
        return gp::TextEl(cx->a, GpuiDup(cx->a, s))->Font(pageFontPx)->Fg(ToGpui(fg))->PadL(padL)->PadR(padR);
    };
    auto edit = [&](gp::Str id, gp::InputState* st) {
        gp::El* e = EditStyle(cx,
                              gpc::Input::New(cx, id, st)
                                  ->WithSize(gp::UiSize::Small)
                                  ->Align(gpc::InputAlign::Right)
                                  ->W(editDx)
                                  ->IntoEl(),
                              st, EditLook::Frame);
        // right-click edits have their own menu, not the toolbar's
        e->OnMouseUp(gp::ListenTo(ui->view, &ToolbarView::OnItemUp));
        // the Small input's own font unless UIFontSize says otherwise
        return GetUserUiFontSize() > 0 ? e->Font(pageFontPx) : e;
    };

    group->Child(text(tb->hasChapters ? Tr("Chapter:") : Tr("Page:"), smallGap, pageGap));
    if (tb->hasChapters) {
        group->Child(edit(GStrL("tb-chapter"), tb->chapterEdit));
        group->Child(text(tb->chapterTotal, pageGap, smallGap));
        group->Child(text(Tr("Page:"), smallGap, pageGap));
    }
    group->Child(edit(GStrL("tb-page"), tb->pageEdit));
    if (tb->pageTotalDigits == 0) {
        group->Child(text(tb->pageTotal, pageGap, smallGap));
    } else {
        if (ui->pageDigitDx == 0 || ui->pageDigitFontPx != pageFontPx) {
            ui->pageDigitDx =
                MaxPageDigitWidth([&](Str s) { return gp::MeasureText(&cx->win->paint, ToGpui(s), pageFontPx, 0).w; });
            ui->pageDigitFontPx = pageFontPx;
        }
        bool hasPrefix = len(tb->pageTotalPrefix) > 0;
        if (hasPrefix) {
            group->Child(text(tb->pageTotalPrefix, pageGap, 0));
        }
        float numberDx = tb->pageTotalDigits * ui->pageDigitDx;
        float padL = hasPrefix ? 0 : pageGap;
        group->Child(text(tb->pageTotalNumber, padL, 0)->W(numberDx + padL)->Shrink0()->TextRight());
        group->Child(text(tb->pageTotal, 0, smallGap));
    }
    row->Child(group);
}

static bool IsAllDigits(gp::Str s, int64_t) {
    for (int i = 0; i < s.len; i++) {
        if (s.s[i] < '0' || s.s[i] > '9') {
            return false;
        }
    }
    return true;
}

static gp::InputState* EnsureLocationEdit(MainWindow* win, gp::InputState** slot) {
    if (*slot) {
        return *slot;
    }
    auto* s = new gp::InputState();
    s->focus = gp::FocusHandleNew(win->gpuiWin ? win->gpuiWin->app : nullptr);
    s->validate = IsAllDigits;
    *slot = s;
    return s;
}

static void SetEditText(gp::InputState* st, Str s) {
    if (!str::Eq(FromGpui(gp::InputValue(st)), s)) {
        gp::InputSetValue(st, ToGpui(s));
    }
}

// ng: orig pushes the page number into the edit from PageNoChanged and
// UpdateToolbarPageText; the row is rebuilt from the model here, so the boxes
// are synced on the way in - unless one has the focus and is being typed into
static void SyncLocationEdits(MainWindow* win) {
    Toolbar* tb = win->toolbar;
    if (IsToolbarPageBoxFocused(win)) {
        return;
    }
    DocController* ctrl = win->ctrl;
    if (!ctrl) {
        SetEditText(tb->pageEdit, {});
        SetEditText(tb->chapterEdit, {});
        return;
    }
    if (tb->hasChapters) {
        Location cur = ctrl->CurrentLocation();
        SetEditText(tb->chapterEdit, fmt("%d", cur.chapter));
        SetEditText(tb->pageEdit, fmt("%d", cur.page));
        return;
    }
    SetEditText(tb->chapterEdit, {});
    SetEditText(tb->pageEdit, ctrl->GetPageLabelTemp(ctrl->CurrentPageNo()));
}

gp::El* ToolbarBuild(MainWindow* win, gp::Ctx* cx) {
    Toolbar* tb = Tb(win);
    ToolbarUI* ui = Ui(win);
    if (!ui->view.IsValid()) {
        ui->view = gp::EntityNewState<ToolbarView>(cx->app);
    }
    ui->view.Get(cx)->win = win;

    if (tb->rowDy == 0) {
        CreateToolbar(win);
    }
    bool floating = win->isToolbarOverlay;
    if (!win->isToolbarVisible && !floating) {
        return nullptr;
    }
    if (floating && !tb->overlayShown) {
        // the canvas reveals it from its mouse move, as orig does
        return nullptr;
    }

    PopulateToolbarLayout();
    PopulateCustomToolbarButtons();
    EnsureLocationEdit(win, &tb->pageEdit);
    EnsureLocationEdit(win, &tb->chapterEdit);
    tb->pageEdit->onChange = gp::ListenTo(ui->view, &ToolbarView::OnPageInput);
    tb->chapterEdit->onChange = gp::ListenTo(ui->view, &ToolbarView::OnChapterInput);
    ComputePageText(win, win->ctrl ? win->ctrl->PageCount() : 0);
    SyncLocationEdits(win);

    int n = TotalButtonsCount();
    // gpui writes each button's laid-out rect back through BoundsOut, so the
    // slots have to exist (and keep their address) before the row is built
    VecReset(ui->btnCmds);
    while (len(ui->btnBounds) < n + kPdfAnnotationButtonsCount + 1) {
        VecAppend(ui->btnBounds, gp::Bounds{});
    }

    auto* ctx = NewBuildMenuCtx(win->CurrentTab(), Point{0, 0});
    AutoCall delCtx(DeleteBuildMenuCtx, ctx);

    MenuModel* ctxModel = BuildMenuFromDef(menuDefContextToolbar, ctx);
    ui->ctxMenuHasItems = len(ctxModel->items) > 0;
    gpc::PopupMenu* ctxPopup = TrackPopup(cx, ToolbarContextPopupFromModel(cx, ctxModel, StrL("tb-ctx-menu")));
    DeleteMenuModel(ctxModel);
    ui->ctxPopup = ctxPopup->state;

    Vec<bool> hidden;
    for (int i = 0; i < n; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        bool hide = false;
        if (bi.cmdId != WarningMsgId && bi.cmdId != 0) {
            hide = !IsCmdAvailable(win, bi.cmdId, ctx);
        }
        VecAppend(hidden, hide);
    }
    // drop a separator that would sit next to another, or at either end
    // (Read Aloud is hidden by default, which would otherwise leave ||)
    bool prevVisibleNonSep = false;
    int lastSep = -1;
    for (int i = 0; i < n; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        if (bi.cmdId == 0) {
            hidden[i] = !prevVisibleNonSep;
            prevVisibleNonSep = false;
            if (!hidden[i]) {
                lastSep = i;
            }
            continue;
        }
        if (!hidden[i]) {
            prevVisibleNonSep = true;
            lastSep = -1;
        }
    }
    if (lastSep >= 0) {
        hidden[lastSep] = true;
    }

    const gp::Theme& th = gp::ThemeNow(cx->app);
    // RTL packs the buttons to the right. The empty rest still drags the window.
    // A docked toolbar wraps its buttons onto as many rows as ToolbarDy gave it;
    // the floating one keeps its one-row width.
    int rows = floating ? 1 : (ToolbarDy(win) / tb->rowDy) - (AnnotRowVisible(win) ? 1 : 0);
    gp::El* row = gp::Div(cx->a)
                      ->H((float)(std::max(rows, 1) * tb->rowDy))
                      ->Shrink0()
                      ->ItemsCenter()
                      ->PadX((float)DpiScale(4))
                      ->Bg(ToGpui(TbBgColor()))
                      ->OnHover(gp::ListenTo(ui->view, &ToolbarView::OnBarHover))
                      ->OnScrollWheel(gp::ListenTo(ui->view, &ToolbarView::OnBarWheel));
    if (IsUIRtl()) {
        row->FlexRowReverse();
    } else {
        row->FlexRow();
    }
    if (!floating) {
        row->W(gp::kFill)->FlexWrap();
    }
    VecReset(ui->rowItems);
    for (int i = 0; i < n; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        if (hidden[i]) {
            continue;
        }
        if (bi.cmdId == PageInfoId) {
            VecAppend(ui->rowItems, len(ui->btnCmds));
            AddPageInfo(win, cx, row);
            continue;
        }
        if (bi.cmdId == 0 || !HasToolbarButtonContent(bi)) {
            VecAppend(ui->rowItems, -DpiScale(12));
            row->Child(ToolbarSeparator(cx, tb->rowDy));
            continue;
        }
        bool enabled = IsCmdEnabled(win, bi.cmdId, ctx);
        VecAppend(ui->rowItems, len(ui->btnCmds));
        VecAppend(ui->btnCmds, bi.cmdId);
        row->Child(ToolbarButton(win, cx, len(ui->btnCmds) - 1, bi, enabled, IsCmdChecked(win, bi.cmdId)));
    }
    if (!floating) {
        // one row high: a full-height spacer made the last row as tall as the
        // whole toolbar and pushed it under the canvas
        row->Child(gp::Div(cx->a)->Flex1()->H((float)tb->rowDy)->Click(gp::ClickWinCaption));
    }

    if (tb->wantPageFocus) {
        tb->wantPageFocus = false;
        gp::InputFocus(tb->pageEdit, cx->app, cx->win);
    }
    if (tb->wantSelectAll) {
        gp::InputState* edit = tb->wantSelectAll;
        tb->wantSelectAll = nullptr;
        gp::InputSelectAll(edit, cx->app, cx->win);
    }

    if (!floating) {
        // orig's PaintToolbarEdge: the default theme separates the toolbar
        // from the canvas with a hairline. Use the document background, not
        // ThemeEdgeColor: on Light that is #c0c0c0 and reads as a dark strip
        // against the page. It is the toolbar's own last row of pixels
        gp::El* box = gp::Div(cx->a)
                          ->FlexCol()
                          ->W(gp::kFill)
                          ->Shrink0()
                          ->BoundsOut(&ui->ctxBounds)
                          ->OnMouseDown(gp::ListenTo(ui->view, &ToolbarView::OnBarDown), gp::DispatchPhase::Capture)
                          ->OnMouseUp(gp::ListenTo(ui->view, &ToolbarView::OnBarUp));
        gp::El* line = nullptr;
        if (IsCurrentThemeDefault() && !ThemeColorizeControls()) {
            Color canvasBg;
            ThemeDocumentColors(canvasBg);
            line = gp::Div(cx->a)->Absolute()->Left(0)->W(gp::kFill)->H(1)->Bg(ToGpui(canvasBg));
        }
        gp::El* annotRow = BuildAnnotRow(win, cx, ctx);
        if (ToolbarAtBottom()) {
            if (annotRow) {
                box->Child(annotRow);
            }
            box->Child(row);
            if (line) {
                box->Child(line->Top(0));
            }
        } else {
            box->Child(row);
            if (annotRow) {
                box->Child(annotRow);
            }
            if (line) {
                box->Child(line->Bottom(0));
            }
        }
        // gpui's ContextMenu keeps the popup in the tree; its own right-press
        // opening is stopped by OnBarDown so the menu opens on release, as orig's
        gp::El* outer = gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Shrink0()->Child(box);
        gp::El* body = BuildContextMenu(gpc::ContextMenu::New(cx, GStrL("tb-ctx"))->Child(outer)->Menu(ctxPopup));
        body->OnAction(ActToolbarMenu(), gp::ListenTo(ui->view, &ToolbarView::OnContextMenuAction));
        return body;
    }
    // orig floats the bar at its natural width, centered over the canvas. The
    // container it sits in is transparent and has no listener, so gpui gives it
    // no hit rect and the canvas keeps the mouse beside the bar.
    row->Border(1, th.border);
    row->BoundsOut(&ui->ctxBounds)
        ->OnMouseDown(gp::ListenTo(ui->view, &ToolbarView::OnBarDown), gp::DispatchPhase::Capture)
        ->OnMouseUp(gp::ListenTo(ui->view, &ToolbarView::OnBarUp));
    Rect canvas = win->canvasRc;
    float y = (float)OverlayToolbarY(win);
    gp::El* box = gp::Div(cx->a)
                      ->FlexRow()
                      ->JustifyCenter()
                      ->Absolute()
                      ->Left((float)canvas.x)
                      ->Top(y)
                      ->W((float)canvas.dx)
                      ->H((float)tb->rowDy);
    gp::El* outer = gp::Div(cx->a)->FlexRow()->H((float)tb->rowDy)->Shrink0()->Child(row);
    gp::El* body = BuildContextMenu(gpc::ContextMenu::New(cx, GStrL("tb-ctx"))->Child(outer)->Menu(ctxPopup));
    body->OnAction(ActToolbarMenu(), gp::ListenTo(ui->view, &ToolbarView::OnContextMenuAction));
    box->Child(body);
    return box;
}

// Build the toolbar drop-down over the canvas after the row so the
// button rects it hangs off are the ones the last frame laid out.
gp::El* ToolbarOverlayBuild(MainWindow* win, gp::Ctx* cx) {
    Toolbar* tb = win->toolbar;
    if (!tb || tb->hoverCmdId == 0) {
        return nullptr;
    }
    if (IsConfigureViewButton(tb->hoverCmdId)) {
        Rect anchor = GetToolbarButtonRect(win, tb->hoverAnchorCmdId);
        if (anchor.IsEmpty() || !win->AsFixed()) {
            return nullptr;
        }
        auto* panel = ConfigureViewDropdownBuild(win, cx, anchor);
        if (!panel) {
            return nullptr;
        }
        auto* ui = Ui(win);
        return PlaceHoverPanel(win, panel, anchor)
            ->StopMouseDown()
            ->BoundsOut(&ui->hoverBox)
            ->OnHover(gp::ListenTo(ui->view, &ToolbarView::OnStripHover));
    }
    if (tb->hoverCmdId == CmdSaveAnnotations) {
        return BuildSaveHoverMenu(win, cx);
    }
    if (CmdIsAnnotColorDropdown(tb->hoverCmdId)) {
        return BuildAnnotColorStrip(win, cx);
    }
    return BuildZoomStrip(win, cx);
}

// --- listeners --------------------------------------------------------------

void ToolbarView::OnButton(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win) || !ev || ev->button != gp::MouseButton::Left) {
        return;
    }
    ToolbarUI* ui = Ui(win);
    if (idx < 0 || idx >= len(ui->btnCmds)) {
        return;
    }
    int cmdId = ui->btnCmds[(int)idx];
    if (ToolbarHasSplitMenu(cmdId)) {
        auto& split = SplitState(ui, cmdId);
        if (split.menuWasOpen) {
            split.menuWasOpen = false;
            return;
        }
        // the arrow inside the button opens the menu
        float dropDx = (float)DpiScale(kIconBtnDropdownDx);
        if (ev->el.w > 0 && ev->x >= ev->el.x + ev->el.w - dropDx) {
            ShowSplitMenu(win, cx, cmdId);
            return;
        }
    }
    HideToolbarHoverDropdown(win);
    // orig leaves the pending id on the button, so resting there does not open
    // the drop-down again: a save just ended the session those rows are for
    if (cmdId == CmdSaveAnnotations || CmdIsAnnotColorDropdown(cmdId) || IsConfigureViewButton(cmdId)) {
        Tb(win)->hoverPendingCmdId = cmdId;
    }
    ExecuteCmd(win, cmdId);
    gp::Notify(cx);
}

// orig's OnToolbarButtonClicked fires for any mouse button: a right click
// opens the button's drop-down when it has one, anything else runs the command
void ToolbarView::OnButtonUp(ToolbarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev, int64_t idx) {
    bool context = IsContextClick(ev->button, ev->modifiers);
    if (context) {
        // the button owns its right click; it must not reach the toolbar's menu
        gp::WindowStopPropagation(cx);
    }
    if (!context && ev->button != gp::MouseButton::Middle) {
        return;
    }
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    ToolbarUI* ui = Ui(win);
    if (idx < 0 || idx >= len(ui->btnCmds)) {
        return;
    }
    int cmdId = ui->btnCmds[(int)idx];
    // right-click: the drop-down, not the button's command
    if (context && ToolbarHasSplitMenu(cmdId)) {
        ShowSplitMenu(win, cx, cmdId);
        return;
    }
    if (context && CmdHasHoverDropdown(win, cmdId)) {
        Toolbar* tb = Tb(win);
        // already up for this button: a second right-click leaves that one
        if (tb->hoverCmdId != cmdId) {
            SwitchHoverButton(win, cmdId);
        }
        tb->hoverPendingCmdId = 0;
        tb->hoverOpen.Cancel();
        tb->hoverClose.Cancel();
        HoverTooltipHide(cx);
        gp::Notify(cx);
        return;
    }
    gp::ClickEvent click;
    click.button = ev->button;
    OnButton(self, cx, &click, idx);
}

void ToolbarView::OnItemUp(ToolbarView*, gp::Ctx* cx, const gp::MouseUpEvent* ev) {
    if (ev && IsContextClick(ev->button, ev->modifiers)) {
        gp::WindowStopPropagation(cx);
    }
}

// ng: gpui's ContextMenu would open from the right press; orig's menu opens
// when the button comes up on an empty part of the toolbar
void ToolbarView::OnBarDown(ToolbarView*, gp::Ctx* cx, const gp::MouseDownEvent* ev) {
    if (!ev || !IsContextClick(ev->button, ev->modifiers)) {
        return;
    }
    HoverTooltipHide(cx);
    gp::WindowStopPropagation(cx);
}

void ToolbarView::OnBarUp(ToolbarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev) {
    if (!ev || !IsContextClick(ev->button, ev->modifiers)) {
        return;
    }
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    ToolbarUI* ui = Ui(win);
    if (!ui->ctxMenuHasItems) {
        return;
    }
    HideToolbarHoverDropdown(win);
    OpenPopupMenuAt(cx, ui->ctxPopup, ev->x - ui->ctxBounds.x, ev->y - ui->ctxBounds.y);
    AppShellInvalidate(win);
    gp::Notify(cx);
}

void ToolbarView::OnButtonHover(ToolbarView* self, gp::Ctx* cx, const gp::HoverEvent* ev, int64_t idx) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    Toolbar* tb = Tb(win);
    ToolbarUI* ui = Ui(win);
    if (idx < 0 || idx >= len(ui->btnCmds)) {
        return;
    }
    int cmdId = ui->btnCmds[(int)idx];
    if (ToolbarHasSplitMenu(cmdId)) {
        auto& split = SplitState(ui, cmdId);
        if (split.hovered != ev->hovered) {
            split.hovered = ev->hovered;
            if (!ev->hovered) {
                split.hoverOnDropdown = false;
            }
            AppShellInvalidate(win);
        }
    }
    if (!ev->hovered) {
        if (tb->hoverPendingCmdId == cmdId) {
            tb->hoverPendingCmdId = 0;
            tb->hoverOpen.Cancel();
        }
        HoverTooltipHide(cx);
        return;
    }
    tb->overlayHide.Cancel();
    // a button with a drop-down opens it instead of showing a tooltip once the
    // mouse has rested on it; buttons in the same group share the one that is up
    if (CmdHasHoverDropdown(win, cmdId)) {
        tb->hoverClose.Cancel();
        if (tb->hoverCmdId != 0) {
            SwitchHoverButton(win, cmdId);
        } else if (tb->hoverPendingCmdId != cmdId) {
            tb->hoverPendingCmdId = cmdId;
            tb->hoverOpen.Arm(kOpenHoverDropdownDelay);
        }
    } else if (tb->hoverCmdId != 0 && !tb->hoverClose.IsArmed()) {
        tb->hoverClose.Arm(kCloseHoverDropdownDelayMs);
    }
    // the tooltip is orig's: the label plus the command's shortcut
    Str tip;
    for (int i = 0, n = TotalButtonsCount(); i < n; i++) {
        const ToolbarButtonInfo& bi = GetToolbarButtonInfoByIdx(i);
        if (bi.cmdId != cmdId || len(bi.toolTip) == 0) {
            continue;
        }
        tip = MainToolbarTipTemp(i, bi);
        if (cmdId == CmdToggleReadAloud || cmdId == CmdPauseReadAloud) {
            // tooltip reflects what clicking the button will do
            Str label = Tr("Read Aloud");
            if (ReadAloudIsPlaying()) {
                label = Tr("Pause Reading");
            } else if (CanContinueReadAloud(win->CurrentTab())) {
                label = Tr("Continue Reading");
            }
            tip = ToolbarTipTemp(cmdId, label, false);
        }
        break;
    }
    if (len(tip) == 0) {
        for (int pi = 0; pi < kPdfAnnotationButtonsCount; pi++) {
            const ToolbarButtonInfo& bi = gPdfAnnotationButtons[pi];
            if (bi.cmdId != cmdId || len(bi.toolTip) == 0) {
                continue;
            }
            Str label = bi.toolTip;
            // the Save button names the file it writes to, as the list does
            WindowTab* tab = win->CurrentTab();
            TempStr base = tab ? path::GetBaseNameTemp(tab->filePath) : TempStr{};
            if (cmdId == CmdSaveAnnotations && len(base) > 0) {
                tip = ToolbarTipTemp(cmdId, fmt(Tr("Save changes to %s").s, base), false);
                break;
            }
            tip = ToolbarTipTemp(cmdId, label, true);
            break;
        }
    }
    if (len(tip) > 0 && tb->hoverCmdId != cmdId) {
        HoverTooltipShow(cx, tip, ui->btnBounds[(int)idx]);
    }
    gp::Notify(cx);
}

// ng: a command run from a gpui popup runs while the popup still holds the
// keyboard and the mouse, so it goes through the ui task queue
struct SplitMenuCmd {
    MainWindow* win;
    int cmdId;
};

static void RunSplitMenuCmd(SplitMenuCmd* c) {
    if (IsMainWindowValidAndNotClosing(c->win)) {
        ExecuteCmd(c->win, c->cmdId);
    }
    delete c;
}

void ToolbarView::OnSplitMenuItem(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId) {
    auto* c = new SplitMenuCmd{self->win, (int)cmdId};
    uitask::Post(MkFunc0<SplitMenuCmd>(RunSplitMenuCmd, c), "SplitMenuCmd");
    gp::Notify(cx);
}

void ToolbarView::OnContextMenuAction(ToolbarView* self, gp::Ctx* cx, const gp::ActionEvent* ev) {
    auto* c = new SplitMenuCmd{self->win, (int)ev->arg};
    uitask::Post(MkFunc0<SplitMenuCmd>(RunSplitMenuCmd, c), "SplitMenuCmd");
    gp::Notify(cx);
}

// orig's VirtIconButton::OnMouseMove: which half of the button the mouse is on
void ToolbarView::OnSplitButtonMove(ToolbarView* self, gp::Ctx*, const gp::MouseMoveEvent* ev, int64_t cmdId) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    auto& split = SplitState(Ui(win), (int)cmdId);
    bool onDrop = ev->x >= ev->el.x + ev->el.w - (float)DpiScale(kIconBtnDropdownDx);
    if (onDrop == split.hoverOnDropdown && split.hovered) {
        return;
    }
    split.hovered = true;
    split.hoverOnDropdown = onDrop;
    AppShellInvalidate(win);
}

void ToolbarView::OnSplitButtonDown(ToolbarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t cmdId) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (ev->button == gp::MouseButton::Right) {
        // ng: gpui's ContextMenu would open at the press; orig's menu drops
        // under the button when the button comes up
        gp::WindowStopPropagation(cx);
    }
    auto& split = SplitState(Ui(win), (int)cmdId);
    gp::PopupMenuState* st = split.popup.Get(cx);
    split.menuWasOpen = st && st->open;
}

void ToolbarView::OnStripCell(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    HideToolbarHoverDropdown(win);
    ExecuteCmd(win, (int)cmdId);
    gp::Notify(cx);
}

// picking a color in an annotation button's drop-down makes it the color that
// button's next annotation is made in
void ToolbarView::OnAnnotSwatch(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    Toolbar* tb = Tb(win);
    int cmdId = tb->hoverCmdId;
    Vec<Color> colors;
    AnnotPresetColors(cmdId, colors);
    HideToolbarHoverDropdown(win);
    if (VecIsValidIndex(colors, (int)idx)) {
        SetAnnotPresetColor(cmdId, colors[(int)idx]);
        if (CanCreateAnnotFromSelection(win, cmdId)) {
            // with text selected, picking a color is also a request to mark it up
            ExecuteCmd(win, cmdId);
        }
    }
    gp::Notify(cx);
}

// orig's OnAnnotColorsEditClicked
void ToolbarView::OnAnnotColorsEdit(ToolbarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    HideToolbarHoverDropdown(win);

    auto* target = new AnnotColorsTarget();
    target->cmdId = (int)cmdId;

    auto* args = new ChangeColorsArgs();
    args->win = win;
    args->title = Tr("Annotation Colors");
    args->color = AnnotColorForCmd((int)cmdId);
    args->withOpacity = true;
    AnnotPresetColors((int)cmdId, args->colors);
    args->onClose = MkFunc1(AnnotColorsPicked, target);
    ShowChangeColorsDialog(args);
    gp::Notify(cx);
    AppShellInvalidate(win);
}

void ToolbarView::OnInkThickness(ToolbarView* self, gp::Ctx* cx, const gp::SliderEvent* ev) {
    if (!IsMainWindowValidAndNotClosing(self->win) || !gSettings) {
        return;
    }
    int width = limitValue((int)(ev->value.End() + 0.5f), kInkThicknessMin, kInkThicknessMax);
    gSettings->annotations.inkBorderWidth = width;
    if (ev->kind == gp::SliderEventKind::Release) {
        logf("Toolbar: ink thickness %d\n", width);
        ScheduleSaveSettings();
    }
    gp::Notify(cx);
}

// the pointer is on this drop-down, or on a button that shares it. A leave
// notification can arrive after the move that landed on the other zoom button,
// and that must not start the close.
static bool PointKeepsHover(MainWindow* win, float x, float y) {
    Toolbar* tb = Tb(win);
    if (!tb || tb->hoverCmdId == 0) {
        return false;
    }
    ToolbarUI* ui = tb->ui;
    if (ui && ui->hoverBox.w > 1 && ui->hoverBox.h > 1) {
        gp::Bounds b = ui->hoverBox;
        if (x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h) {
            return true;
        }
    }
    auto onBtn = [&](int cmdId) {
        Rect r = GetToolbarButtonRect(win, cmdId);
        return !r.IsEmpty() && x >= (float)r.x && y >= (float)r.y && x < (float)r.x + (float)r.dx &&
               y < (float)r.y + (float)r.dy;
    };
    if (onBtn(tb->hoverAnchorCmdId) || onBtn(tb->hoverCmdId)) {
        return true;
    }
    if (IsConfigureViewButton(tb->hoverAnchorCmdId)) {
        return onBtn(CmdZoomFitWidthAndContinuous) || onBtn(CmdZoomFitPageAndSinglePage);
    }
    if (ZoomHoverGroup(tb->hoverAnchorCmdId)) {
        return onBtn(CmdZoomIn) || onBtn(CmdZoomOut);
    }
    return false;
}

static bool PointerKeepsHover(MainWindow* win) {
    gp::Window* gw = win ? win->gpuiWin : nullptr;
    if (!gw) {
        return false;
    }
    return PointKeepsHover(win, gw->mouseX, gw->mouseY);
}

// the pointer is over the bar (or the drop-down): keep the overlay up
void ToolbarView::OnBarHover(ToolbarView* self, gp::Ctx* cx, const gp::HoverEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    Toolbar* tb = Tb(win);
    if (ev->hovered) {
        tb->overlayHide.Cancel();
        return;
    }
    if (tb->overlayShown) {
        tb->overlayHide.Arm(kDelayToolbarHide);
    }
    // the pointer may be on its way to the drop-down, or across to the other
    // zoom button: OnStripHover cancels, and so does landing on that button
    if (tb->hoverCmdId != 0 && !tb->hoverClose.IsArmed() && !PointerKeepsHover(win)) {
        tb->hoverClose.Arm(kCloseHoverDropdownDelayMs);
    }
    (void)cx;
}

// the drop-down itself: the pointer on it keeps it open
void ToolbarView::OnStripHover(ToolbarView* self, gp::Ctx*, const gp::HoverEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    Toolbar* tb = Tb(win);
    if (ev->hovered) {
        tb->overlayHide.Cancel();
        tb->hoverClose.Cancel();
        return;
    }
    if (tb->overlayShown) {
        tb->overlayHide.Arm(kDelayToolbarHide);
    }
    if (tb->hoverCmdId != 0 && !PointerKeepsHover(win)) {
        tb->hoverClose.Arm(kCloseHoverDropdownDelayMs);
    }
}

void ToolbarView::OnBarWheel(ToolbarView* self, gp::Ctx* cx, const gp::ScrollWheelEvent* ev) {
    DocCanvasWheelFromFrame(self->win, cx, ev);
}

// orig's OnLocationEditChar: Enter goes to the page (or chapter + page)
static void OnLocationInput(MainWindow* win, gp::Ctx* cx, const gp::InputEvent* ev, gp::InputState* edit) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded()) {
        return;
    }
    Toolbar* tb = Tb(win);
    // orig creates both boxes with selectAllOnFocus, so typing replaces the
    // page number instead of inserting into it
    // ng: gpui places the caret from the click that focused the box, after the
    // Focus event, so the selection has to be made on the next frame
    if (ev->kind == gp::InputEventKind::Focus) {
        tb->wantSelectAll = edit;
        AppShellInvalidate(win);
        return;
    }
    if (ev->kind != gp::InputEventKind::PressEnter) {
        return;
    }
    DocController* ctrl = win->ctrl;
    if (ShowChapterUi(ctrl)) {
        int chapter = ParseInt(FromGpui(gp::InputValue(tb->chapterEdit)));
        int page = ParseInt(FromGpui(gp::InputValue(tb->pageEdit)));
        Location loc = ctrl->ClampLocation({chapter, page});
        ctrl->GoToLocation(loc, true);
    } else {
        TempStr s = str::DupTemp(FromGpui(gp::InputValue(tb->pageEdit)));
        int newPageNo = ctrl->GetPageByLabel(s);
        logf("ToolbarPageBox: '%s' -> page %d\n", s, newPageNo);
        if (!ctrl->ValidPageNo(newPageNo)) {
            return;
        }
        ctrl->GoToPage(newPageNo, true);
    }
    gp::InputBlur(tb->pageEdit, cx->app, cx->win);
    gp::InputBlur(tb->chapterEdit, cx->app, cx->win);
    UpdateOverlayToolbarForMouse(win, Point{});
    gp::Notify(cx);
}

void ToolbarView::OnPageInput(ToolbarView* self, gp::Ctx* cx, const gp::InputEvent* ev) {
    OnLocationInput(self->win, cx, ev, Tb(self->win)->pageEdit);
}

void ToolbarView::OnChapterInput(ToolbarView* self, gp::Ctx* cx, const gp::InputEvent* ev) {
    OnLocationInput(self->win, cx, ev, Tb(self->win)->chapterEdit);
}

// --- the tick ---------------------------------------------------------------

void ToolbarTick(MainWindow* win, int elapsedMs) {
    Toolbar* tb = win->toolbar;
    if (!tb) {
        return;
    }
    // the open frame guessed the pyramid's width. Once gpui has laid it out,
    // rebuild so it is centred on the button.
    if (tb->ui && tb->ui->hoverRecenter && tb->hoverCmdId != 0 && tb->ui->hoverBox.w > 1) {
        tb->ui->hoverRecenter = false;
        AppShellInvalidate(win);
    }
    if (tb->hoverOpen.Tick(elapsedMs)) {
        tb->hoverGen++;
        ResetHoverLock(tb->ui);
        tb->hoverCmdId = tb->hoverPendingCmdId;
        tb->hoverAnchorCmdId = tb->hoverCmdId;
        tb->hoverPendingCmdId = 0;
        // orig's TakeHoverButtonTooltip: the drop-down takes the tooltip's place
        if (win->gpuiWin) {
            gp::TooltipRequestHide(win->gpuiWin);
        }
        AppShellInvalidate(win);
    }
    if (tb->hoverClose.Tick(elapsedMs)) {
        HideToolbarHoverDropdown(win);
        AppShellInvalidate(win);
    }
    if (tb->overlayHide.Tick(elapsedMs) && !IsToolbarPageBoxFocused(win)) {
        SetOverlayShown(win, false);
    }
}

// --- the page box -----------------------------------------------------------

// The page box is a gpui input, so tests cannot read it as a child Edit.
TempStr ToolbarPageBoxTextTemp(MainWindow* win) {
    Toolbar* tb = win ? win->toolbar : nullptr;
    if (!tb || !tb->pageEdit) {
        return StrL("");
    }
    return str::DupTemp(FromGpui(gp::InputValue(tb->pageEdit)));
}

// Last document closed, window kept: the boxes still hold the old number.
void ClearToolbarLocationEdits(MainWindow* win) {
    Toolbar* tb = win ? win->toolbar : nullptr;
    if (!tb) {
        return;
    }
    if (tb->pageEdit) {
        SetEditText(tb->pageEdit, {});
    }
    if (tb->chapterEdit) {
        SetEditText(tb->chapterEdit, {});
    }
    UpdateToolbarPageText(win, 0);
}

bool IsToolbarPageBoxFocused(MainWindow* win) {
    Toolbar* tb = win ? win->toolbar : nullptr;
    if (!tb || !win->gpuiWin) {
        return false;
    }
    if (tb->pageEdit && gp::FocusHandleIsFocused(win->gpuiWin, tb->pageEdit->focus)) {
        return true;
    }
    return tb->chapterEdit && gp::FocusHandleIsFocused(win->gpuiWin, tb->chapterEdit->focus);
}

// orig's OnMenuGoToPage: with the toolbar up, Ctrl+G moves the focus into the
// page box instead of opening the dialog
bool ToolbarHasChapterBox(MainWindow* win) {
    Toolbar* tb = win ? win->toolbar : nullptr;
    return tb && tb->hasChapters && tb->chapterEdit;
}

bool IsToolbarLocationBoxFocused(MainWindow* win, bool chapter) {
    Toolbar* tb = win ? win->toolbar : nullptr;
    if (!tb || !win->gpuiWin) {
        return false;
    }
    gp::InputState* edit = chapter ? tb->chapterEdit : tb->pageEdit;
    return edit && gp::FocusHandleIsFocused(win->gpuiWin, edit->focus);
}

void ToolbarFocusLocationBox(MainWindow* win, bool chapter) {
    Toolbar* tb = win ? win->toolbar : nullptr;
    gp::InputState* edit = tb ? (chapter ? tb->chapterEdit : tb->pageEdit) : nullptr;
    if (!edit || !win->gpuiWin) {
        return;
    }
    RevealOverlayToolbar(win);
    gp::InputFocus(edit, win->gpuiWin->app, win->gpuiWin);
    // orig creates the boxes with selectAllOnFocus
    tb->wantSelectAll = edit;
    AppShellInvalidate(win);
}

bool ToolbarFocusPageBox(MainWindow* win) {
    if (!win->isToolbarVisible && !win->isToolbarOverlay) {
        return false;
    }
    RevealOverlayToolbar(win);
    Tb(win)->wantPageFocus = true;
    AppShellInvalidate(win);
    return true;
}

// Escape leaves the page box; the shell asks before it does anything else
bool ToolbarOnEscape(MainWindow* win) {
    // orig's OnFrameKeyEsc: Esc closes an open hover drop-down first
    if (Tb(win) && Tb(win)->hoverCmdId != 0) {
        HideToolbarHoverDropdown(win);
        AppShellInvalidate(win);
        return true;
    }
    if (!IsToolbarPageBoxFocused(win)) {
        return false;
    }
    Toolbar* tb = Tb(win);
    if (win->gpuiWin) {
        InputBlurWhereFocused(tb->pageEdit, win->gpuiWin);
        InputBlurWhereFocused(tb->chapterEdit, win->gpuiWin);
    }
    UpdateOverlayToolbarForMouse(win, Point{});
    AppShellInvalidate(win);
    return true;
}
