/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: the gpui half of the application shell. It draws what orig draws with
// win32: the menu bar (from Menu.cpp's MenuModel), the tab strip (orig's
// TabsCtrl look: title, close button, plus button), the canvas area and the
// notifications. It owns no application state - every frame reads MainWindow.

#include "gui/GpuiBridge.h"
#include "VirtKeys.h"
#include "base/UITask.h"
#include "base/Launch.h"
#include "base/File.h"
#if OS_WASM
#include <emscripten/emscripten.h>
#endif

#include "gui/UIModels.h"
#include "base/Pixmap.h"
#include "gui/Dpi.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "EmbeddedResources.h"
#include "TextSelection.h"
#include "ProgressUpdateUI.h"
#include "TextSearch.h"
#include "DisplayModel.h"
#include "Commands.h"
#include "ShortcutParse.h"
#include "Accelerators.h"
#include "Translations.h"
#include "Theme.h"
#include "CommandAvailability.h"
#include "Menu.h"
#include "TipMarkup.h"
#include "Notifications.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "CanvasCommon.h"
#include "Tabs.h"
#include "HexView.h"
#include "gui/NativeFileDlg.h"
#include "gui/AppShell.h"
#include "gui/DragDrop.h"
#include "gui/WasmBridge.h"
#include "gui/GpuiTheme.h"
#include "gui/DocCanvas.h"
#include "gui/TabsUI.h"
#include "gui/TabSwitcher.h"
#include "gui/BrowserView.h"
#include "ChmModel.h"
#include "MarkdownModel.h"
#include "CommandPalette.h"
#include "Selection.h"
#include "SelectionToolbar.h"
#include "SelectionTranslate.h"
#include "LinkFollow.h"
#include "SearchAndDDE.h"
#include "FindBar.h"
#include "FindWindow.h"
#include "Toolbar.h"
#include "OverlayScrollbar.h"
#include "ReadingBar.h"
#include "ReadingAutoScroll.h"
#include "ReadAloud.h"
#include "SelectTextKeyboard.h"
#include "SumatraDialogs.h"
#include "SignatureUI.h"
#include "PdfTools.h"
#include "gui/Sidebar.h"
#include "gui/NavFilesUI.h"
#include "gui/ToolWindow.h"
#include "HomePage.h"
#include "ServerFiles.h"
#include "DocumentProperties.h"
#include "TabGroupsManage.h"
#include "Annotation.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "AnnotPlacement.h"
#include "AnnotTextPopup.h"
#include "MeasurementToolbar.h"
#include "RefHover.h"
#include "FormFields.h"
#include "ContentEditCommon.h"
#include "ImageSaveCropResize.h"
#include "Screenshot.h"
#include "ExplorerQuickLook.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "gui/DialogWidgets.h"
#include "StressTesting.h"
#include "SumatraConfig.h"

#include "SumatraLog.h"

// Command bindings carry a key context so a menu row does not pick up
// another command's stroke through Kbd::ForAction
static const char* kShellKeyContext = "SumatraWindow";

static uint32_t ActSumatraCmd() {
    static uint32_t id = gp::ActionOf(GStrL("sumatra::Cmd"));
    return id;
}

static uint32_t ActMarkupShortcut() {
    static uint32_t id = gp::ActionOf(GStrL("sumatra::MarkupShortcut"));
    return id;
}

static gp::App* gApp = nullptr;

struct ShellView {
    MainWindow* win = nullptr;
    // the caption's system menu button, as laid out on the last frame
    gp::Bounds sysMenuBtn{};
    gp::Entity<gpc::AppMenuBarState> menuBarState;
    gp::Entity<gp::PopupMenuState> menuPopupState;
    gp::Entity<gp::PopupMenuState> captionMenu;
    int menuPopupIdx = -1;
    int menuOverflow = -1;

    // The trigger that owns the press, even if hover switches to another title.
    static constexpr int kNoMenuPress = -2;
    int pressedMenu = kNoMenuPress;
    // the menus underline their access keys: Alt was pressed and is still
    // down, or a menu it opened is still up
    bool menuCues = false;
    bool altDown = false;
    // orig's SC_KEYMENU: Alt or F10 pressed and released alone puts the
    // keyboard in the menu bar. menuKey is the one that is down with nothing
    // else pressed since, menuArmedIdx the title the keyboard is on (no popup
    // yet), menuBarTemp a hidden bar shown for as long as that lasts
    int menuKey = 0;
    int menuArmedIdx = -1;
    bool menuBarTemp = false;
    // a dialog, the palette or the annotation list was built last frame: orig
    // gives each a window of its own, which has the keyboard while it is up
    bool overlayUp = false;
    bool dialogUp = false;
    // the sidebar splitter is being dragged past where it may go
    bool splitterRefused = false;
    // the app icon moved far enough to drag the window, so the release is not a click
    bool sysMenuDragged = false;
    // when the last tick ran (gp::TimeNow) and the sub-millisecond carry
    double lastTickTime = 0;
    // the elapsed seconds the loading message shows
    u64 loadingSecsShown = 0;
    double tickMsRest = 0;
    // smooth scrolling and middle-click auto-scroll: the last step, and whether
    // the next one is asked for
    double lastScrollFrame = 0;
    bool scrollFrameAsked = false;
    // 16 ms while something is moving, 100 ms while the window is idle.
    // Rearming happens off the timer callback: cancelling the timer that is
    // firing shifts the window's other timers under the dispatch loop.
    int tickTimer = 0;
    int menuRebuildTimer = 0;
    int tickMs = 0;
    int tickWanted = 0;
    bool tickRearmPosted = false;

    static gp::El* Render(ShellView* self, gp::Ctx* cx);
    static void OnCmd(ShellView* self, gp::Ctx* cx, const gp::ActionEvent* ev);
    bool resizingColumn = false;
    static void OnTabColumnResize(ShellView*, gp::Ctx*, const gp::DragMoveEvent*);
    static void OnTabColumnResized(ShellView*, gp::Ctx*, const gp::MouseUpEvent*);
    static void OnSidebarResize(ShellView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev);
    static void OnSidebarResized(ShellView* self, gp::Ctx* cx, const gp::MouseUpEvent*);
    static void OnSystemMenu(ShellView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnSystemMenuDown(ShellView* self, gp::Ctx* cx, const gp::MouseDownEvent*);
    static void OnSystemMenuDrag(ShellView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev);
    static void OnTick(ShellView* self, gp::Ctx* cx, const gp::TickEvent* ev);
    static void OnRearmTick(ShellView* self, gp::Ctx* cx, const gp::TickEvent*);
    static void OnRevealCheck(ShellView* self, gp::Ctx* cx, const gp::TickEvent*);
    static void OnMinimizeCheck(ShellView* self, gp::Ctx* cx, const gp::TickEvent*);
    static void OnScrollFrame(ShellView* self, gp::Ctx* cx, const void*);
    static void OnMenuRebuildDue(ShellView* self, gp::Ctx* cx, const gp::TickEvent*);
    static void OnMouseDown(ShellView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev);
    static void OnMenuDown(ShellView*, gp::Ctx*, const gp::MouseDownEvent*, int64_t idx);
    static void OnMenuClick(ShellView*, gp::Ctx*, const gp::ClickEvent*, int64_t idx);
    static void OnMenuUp(ShellView*, gp::Ctx*, const gp::MouseUpEvent*);
    static void OnMenuUpOut(ShellView*, gp::Ctx*, const gp::MouseUpEvent*, int64_t idx);
    static void OnKeyDown(ShellView* self, gp::Ctx* cx, const gp::KeyEvent* ev);
    static void OnKeyUp(ShellView* self, gp::Ctx* cx, const gp::KeyEvent* ev);
    static void OnCaptureKey(ShellView* self, gp::Ctx* cx, const gp::KeyEvent* ev);
    static void OnExternalDrop(ShellView* self, gp::Ctx* cx, const gp::DropEvent* ev);
    static void OnNotifClose(ShellView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t key);
    static void OnNotifLink(ShellView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t packed);
    static void OnOpenInHexView(ShellView* self, gp::Ctx* cx, const gp::ClickEvent*);
};

// ng: one per MainWindow (step 10b). Every listener is bound to this window's
// entity, so a second window dispatches into its own state.
struct ShellUI {
    gp::Entity<ShellView> view;
    gp::FocusHandle frameFocus;
    // the focused text field was on the last frame (its focus id), see
    // DropFocusFromHiddenTextField
    int textFieldDrawnId = 0;
    // the startup window stays hidden until it can show page 1 (see
    // MaybeRevealStartupWindow), not a blank page while it renders
    bool hiddenUntilReady = false;
    double hiddenSince = 0;
    int framesBuilt = 0;
    // minimized before it was on screen: done once it is (see AppShellMinimizeWindow)
    bool minimizeWhenShown = false;
};

// when the startup window came on screen (ms from process start) and why;
// -1 before. For -dbg-control's TestPerfStats
static double gStartupShownMs = -1;
static const char* gStartupShownWhy = "";

double AppShellStartupShownMs(const char** whyOut) {
    if (whyOut) {
        *whyOut = gStartupShownWhy;
    }
    return gStartupShownMs;
}

// a page that may take this long to render gets the window shown without it
constexpr int kStartupRevealMaxMs = 1000;

// The startup window comes on screen with page 1 drawn in it: once a page
// tile has been painted, or at once when there is no page to wait for (the
// home page, a document that isn't pages), or when a dialog needs the window
// (a password prompt), or after kStartupRevealMaxMs at the latest.
static void MaybeRevealStartupWindow(MainWindow* win, const char* why = nullptr) {
    ShellUI* ui = win->shell;
    if (!ui || !ui->hiddenUntilReady || !win->gpuiWin) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    // a document being loaded, or loaded with pages; not one that failed
    bool loading = tab && (tab->loadState == WindowTab::LoadState::Loading ||
                           tab->loadState == WindowTab::LoadState::LoadedPending);
    bool waitsForPage = tab && !win->IsCurrentTabAbout() && (loading || (win->IsDocLoaded() && win->AsFixed()));
    if (why) {
        // asked for: something has to happen to the window on screen
    } else if ((gp::TimeNow() - ui->hiddenSince) * 1000 >= kStartupRevealMaxMs) {
        why = "deadline";
    } else if (ToolWindowModalOf(win) || ToolWindowActiveOf(win)) {
        why = "dialog";
    } else if (ui->framesBuilt > 0 && !waitsForPage) {
        why = "no-page";
    } else if (ui->framesBuilt > 0 && win->IsDocLoaded() && CanvasFirstPaintMs() >= 0) {
        why = "page";
    }
    if (!why) {
        return;
    }
    ui->hiddenUntilReady = false;
    gStartupShownMs = AppElapsedMs();
    gStartupShownWhy = why;
    logf("MaybeRevealStartupWindow: shown after %.0f ms (%s)\n", gStartupShownMs, Str(why));
    gp::WindowSetVisible(win->gpuiWin, true, true);
}

static gp::Entity<ShellView> ShellViewOf(MainWindow* win) {
    return win->shell ? win->shell->view : gp::Entity<ShellView>{};
}

// --- the plumbing AppShell.h promises --------------------------------------

void AppShellInvalidate(MainWindow* win) {
    // a paint from inside WebView2's create loop never finishes creating
    if (BrowserViewCreateInProgress()) {
        return;
    }
    // A dialog repaints the window it was opened for when it closes, and on
    // quit it closes after that window was deleted (CloseCustomZoomDialog)
    if (!IsMainWindowValid(win)) {
        return;
    }
    if (win->gpuiWin) {
        gp::AppInvalidate(win->gpuiWin);
    }
    // what a tool window shows is this window's state
    ToolWindowsInvalidateFor(win);
}

int AppShellFrameDpi(MainWindow* win) {
    if (win && win->frameDpi > 0) {
        return win->frameDpi;
    }
    int dpi = AppShellWindowDpi(win);
    return dpi > 0 ? dpi : 96;
}

int AppShellDpiPx(MainWindow* win, int px) {
    return MulDiv(px, AppShellFrameDpi(win), 96);
}

// gpui paints at 96 DPI, so a frame DPI other than 96 has to change the
// font and icon pixel sizes. Remember it, then rebuild.
void AppShellOnDpiChanged(MainWindow* win, int dpi) {
    if (!win || dpi <= 0) {
        return;
    }
    DpiSet(dpi, dpi);
    win->frameDpi = dpi;
    SidebarApplyDpi(win);
    FindWindowApplyDpi(win);
    FindBarApplyDpi(win);
    AppShellInvalidate(win);
}

// --- the caption (orig's tabsInTitlebar) -------------------------------------

static gp::El* BuildMenuBar(ShellView* self, gp::Ctx* cx, int maxDx);

// ng: gpui sizes text in dips, so UIFontSize and TreeFontSize are dips here,
// like Annotations.PopupFontSize; at 100% that is orig's pixels
float AppUiFontPx(float defPx) {
    int px = GetUserUiFontSize();
    return px > 0 ? (float)px : defPx;
}

float AppTreeFontPx(float defPx) {
    int px = GetUserTreeFontSize();
    return px > 0 ? (float)px : defPx;
}

// what a line of text at fontPx takes, as orig's PlatformFontLineHeight
static int FontLineDy(float fontPx) {
    return (int)ceilf(fontPx * 4.f / 3.f);
}

int MenuBarDy() {
    return std::max(kMenuBarDy, FontLineDy(AppUiFontPx(kMenuBarFontPx)) + 8);
}

int TabBarDy() {
    return std::max(kTabBarDy, FontLineDy(AppUiFontPx(kTabFontPx)) + 2);
}

// gap in pixels between top of caption and tabs; this area allows dragging the window
constexpr int kCaptionTopPadding = 8;
// orig's kFrameBorderSize: with the caption the frame keeps a border around
// everything it lays out (not when maximized or fullscreen)
constexpr int kFrameBorderSize = 1;
// orig's capTabsRow1: the tab strip is 2 px taller in the one-row caption
constexpr int kTabsButtonGapX = 32;
// size (DIP) of the min/max/restore/close caption glyphs
constexpr int kCaptionGlyphDip = 10;

enum CaptionButtons {
    CB_MINIMIZE = 0,
    CB_MAXIMIZE = 1,
    CB_RESTORE = 2,
    CB_CLOSE = 3,
};

// ng: gpui opens a window with or without its client-side title bar; where it
// has one that the frame's resize borders, snapping and the maximize button's
// snap layouts work with (Windows), the port draws orig's caption in it
static bool CanHaveTabsInTitlebar() {
#if OS_WIN
    return !gPluginMode;
#else
    return false;
#endif
}

void AppShellSetClientTitleBar(MainWindow* win, bool on) {
    if (win && win->gpuiWin) {
        win->gpuiWin->opts.clientTitleBar = on;
    }
}

void SetTabsInTitlebar(MainWindow* win, bool inTitleBar) {
    if (inTitleBar == win->tabsInTitlebar) {
        return;
    }
    win->tabsInTitlebar = inTitleBar;
    if (!win->IsFullScreenOrPresentation()) {
        AppShellSetClientTitleBar(win, inTitleBar);
        AppShellFrameChanged(win);
    }
    AppShellInvalidate(win);
}

static bool ShowCaption(MainWindow* win) {
    return win->tabsInTitlebar && !win->IsFullScreenOrPresentation();
}

// orig's SyncCaptionLayout sizes: the window buttons span the padding above
// the tabs too, the app icon matches the tab band
static int CaptionWinBtnDy(MainWindow* win, bool twoRow) {
    if (twoRow) {
        return MenuBarDy();
    }
    int pad = win->isMaximized ? 0 : kCaptionTopPadding;
    return pad + TabBarDy() + 2;
}

int AppShellFrameBorder(MainWindow* win) {
    return ShowCaption(win) && !win->isMaximized ? kFrameBorderSize : 0;
}

static int CaptionDy(MainWindow* win, bool twoRow, bool tabsVisible) {
    int dy = CaptionWinBtnDy(win, twoRow);
    if (twoRow && tabsVisible && !UseVerticalTabs()) {
        dy += TabBarDy();
    }
    return dy;
}

// bottom of a revealed hidden caption in frame coordinates; 0 when there is none
int AppShellRevealedCaptionDy(MainWindow* win) {
    if (!ShowCaption(win) || gSettings->showCaption || !win->captionOverlayShown) {
        return 0;
    }
    bool twoRow = win->isMenuBarVisible && !gp::AppHasMenuBar();
    return AppShellFrameBorder(win) + CaptionDy(win, twoRow, TabsAreVisible(win));
}

bool AppShellCaptionRects(MainWindow* win, Rect* menuOut, Rect* tabsOut, int* dyOut) {
    if (!ShowCaption(win) || (!gSettings->showCaption && !win->captionOverlayShown)) {
        return false;
    }
    bool twoRow = win->isMenuBarVisible && !gp::AppHasMenuBar();
    int winBtn = CaptionWinBtnDy(win, twoRow);
    bool hasTabs = TabsAreVisible(win) && !UseVerticalTabs();
    int border = AppShellFrameBorder(win);
    int dx = win->frameRc.dx - 2 * border;
    *dyOut = border + CaptionDy(win, twoRow, TabsAreVisible(win));
    if (twoRow) {
        *menuOut =
            Rect{border + (IsUIRtl() ? 3 * winBtn : MenuBarDy()), border, dx - MenuBarDy() - 3 * winBtn, MenuBarDy()};
        *tabsOut = Rect{border, border + winBtn, dx, hasTabs ? TabBarDy() : 0};
        return true;
    }
    *menuOut = Rect{};
    *tabsOut = Rect{border + (IsUIRtl() ? 3 * winBtn + kTabsButtonGapX : TabBarDy()),
                    border + winBtn - (TabBarDy() + 2), win->tabsAvailDx, hasTabs ? (TabBarDy() + 2) : 0};
    return true;
}

// orig's DrawCaptionButton for the min / max / restore / close buttons: the
// hot / pushed ground and a Windows 11 style glyph. `user` is the button.
static void PaintCaptionButton(gp::PaintCtx* ctx, gp::El* e, void* user) {
    int button = (int)(intptr_t)user;
    gp::Bounds b = e->Bounds();
    bool isClose = (button == CB_CLOSE);
    int id = e->clickId;
    bool isHot = ctx->hoverId == id;
    bool isPushed = isHot && ctx->activeId == id;
    bool isInactive = ctx->window && !ctx->window->active;
    Color bgc = ThemeControlBackgroundColor();

    if (isHot || isPushed) {
        gp::Rgba bgCol;
        if (isClose) {
            bgCol = gp::Rgba{196, 43, 28, (uint8_t)(isPushed ? 200 : 255)};
        } else {
            bgCol = ToGpui(isPushed ? AccentColor(bgc, 40) : AccentColor(bgc, 20));
        }
        gp::CanvasFillRect(ctx, b.x, b.y, b.w, b.h, bgCol);
    }

    Color iconCol;
    if (isInactive && !isHot) {
        iconCol = MkRgb(153, 153, 153);
    } else if (isClose && (isHot || isPushed)) {
        iconCol = kColWhite;
    } else {
        iconCol = ThemeWindowTextColor();
    }
    gp::Rgba col = ToGpui(iconCol);

    // ng: orig fills Segoe Fluent Icons outlines; these are the same shapes
    // from lines
    float sz = (float)kCaptionGlyphDip;
    float x = (float)(int)(b.x + (b.w - sz) / 2);
    float y = (float)(int)(b.y + (b.h - sz) / 2);
    switch (button) {
        case CB_MINIMIZE:
            gp::CanvasFillRect(ctx, x, y + (float)(int)(sz / 2), sz, 1, col);
            break;
        case CB_MAXIMIZE:
            gp::CanvasStrokeRound(ctx, x + 0.5f, y + 0.5f, sz - 1, sz - 1, 1, 1, col);
            break;
        case CB_RESTORE: {
            // the window in front, and the top / right of the one behind it
            float d = 2;
            gp::CanvasStrokeRound(ctx, x + 0.5f, y + d + 0.5f, sz - d - 1, sz - d - 1, 1, 1, col);
            gp::CanvasFillRect(ctx, x + d, y, sz - d - 1, 1, col);
            gp::CanvasFillRect(ctx, x + sz - 1, y + 1, 1, sz - d - 1, col);
            break;
        }
        case CB_CLOSE:
            gp::CanvasLine(ctx, x, y, x + sz, y + sz, 1, col);
            gp::CanvasLine(ctx, x + sz, y, x, y + sz, 1, col);
            break;
    }
}

static gp::El* CaptionButton(gp::Ctx* cx, int button, int clickId, int size) {
    gp::El* b = gp::Div(cx->a)->W((float)size)->H((float)size)->Shrink0()->Click(clickId);
    b->customPaint = &PaintCaptionButton;
    b->customUser = (void*)(intptr_t)button;
    return b;
}

#if OS_WIN
// the icon's pixels are premultiplied BGRA, which is what gpui takes
static gp::ImageLoadState AppIconLoad(gp::PaintApp* pa, void* user, gp::RenderImage** imgOut) {
    static gp::RenderImage* img = nullptr;
    static bool tried = false;
    auto* px = (Pixmap*)user;
    if (!tried) {
        tried = true;
        if (px->stride == px->width * 4) {
            img = gp::RenderImageFromBgra(pa, px->data, px->width, px->height);
        }
    }
    *imgOut = img;
    return img ? gp::ImageLoadState::Ready : gp::ImageLoadState::Failed;
}
#endif

// orig's CB_SYSTEM_MENU: the app icon; a click opens the window menu under it
static gp::El* CaptionSystemMenuButton(ShellView* self, gp::Ctx* cx, int size) {
    MainWindow* win = self->win;
    gp::El* b = gp::Div(cx->a)
                    ->FlexRowDir(cx->app)
                    ->W((float)size)
                    ->H((float)size)
                    ->Shrink0()
                    ->ItemsCenter()
                    ->JustifyCenter()
                    ->BoundsOut(&self->sysMenuBtn)
                    ->PathClick(GStrL("sumatra-sys-menu"))
                    ->OnDrag(GStrL("sumatra-sys-menu"))
                    ->OnMouseDown(gp::Listen(cx, &ShellView::OnSystemMenuDown))
                    ->OnDragMove(gp::Listen(cx, &ShellView::OnSystemMenuDrag))
                    ->OnClick(gp::Listen(cx, &ShellView::OnSystemMenu));
#if OS_WIN
    if (Pixmap* px = AppShellAppIconPixmap(win)) {
        float k = CanvasScale(win);
        gp::ImageSource src = gp::ImageSource::FromCustom(AppIconLoad, px);
        b->Child(gp::ImageEl(cx->a, src, GStrL(""))->W((float)px->width * k)->H((float)px->height * k)->Shrink0());
    }
#else
    (void)win;
#endif
    return b;
}

// orig's CreateCaptionLayout / SyncCaptionLayout:
// single row: sys | menu | tabs | gap | min | max/restore | close
// two row:     sys | menu bar | drag | min | max/restore | close
//              tabs
// ng: the menu button is the tab strip's own first cell (gui/TabsUI.cpp)
static void BuildCaption(ShellView* self, gp::Ctx* cx, gp::El* root, bool twoRow) {
    MainWindow* win = self->win;
    const gp::Theme& th = gp::ThemeNow(cx->app);
    bool maximized = win->isMaximized;
    int winBtn = CaptionWinBtnDy(win, twoRow);
    // hamburger / app icon match the tab band; min/max/close span the pad too
    int tabBtn = twoRow ? MenuBarDy() : TabBarDy();

    gp::El* row1 = gp::Div(cx->a)
                       ->FlexRowDir(cx->app)
                       ->W(gp::kFill)
                       ->H((float)winBtn)
                       ->Shrink0()
                       ->ItemsEnd()
                       ->Bg(ToGpui(ThemeControlBackgroundColor()))
                       ->Click(gp::ClickWinCaption);
    row1->Child(CaptionSystemMenuButton(self, cx, tabBtn));
    gp::El* tabs = nullptr;
    if (twoRow) {
        int menuDx = win->frameRc.dx - 2 * AppShellFrameBorder(win) - tabBtn - 3 * winBtn;
        row1->Child(gp::Div(cx->a)
                        ->H((float)MenuBarDy())
                        ->MinW(0)
                        ->Bg(th.tokens.titleBar)
                        ->Child(BuildMenuBar(self, cx, menuDx)));
        row1->Child(gp::Div(cx->a)->Flex1()->H((float)winBtn)->Click(gp::ClickWinCaption));
        win->tabsAvailDx = 0;
        tabs = TabsUIBuild(win, cx, TabBarDy());
    } else {
        int frameDx = win->frameRc.dx - 2 * AppShellFrameBorder(win);
        win->tabsAvailDx = std::max(0, frameDx - tabBtn - kTabsButtonGapX - 3 * winBtn);
        tabs = TabsUIBuild(win, cx, (TabBarDy() + 2));
        if (tabs) {
            row1->Child(gp::Div(cx->a)->Flex1()->MinW(0)->H((float)(TabBarDy() + 2))->Child(tabs));
        } else {
            // a window without tabs still has orig's menu button
            if (gp::El* menuBtn = TabsUIMenuButton(win, cx)) {
                row1->Child(gp::Div(cx->a)
                                ->FlexRowDir(cx->app)
                                ->ItemsCenter()
                                ->H((float)(TabBarDy() + 2))
                                ->Shrink0()
                                ->Child(menuBtn));
            }
            auto* drag = gp::Div(cx->a)->Flex1()->MinW(0)->H((float)winBtn)->Click(gp::ClickWinCaption);
            if ((!SettingsUseTabs() || UseVerticalTabs()) && gSettings->showCaption) {
                WindowTab* tab = win->CurrentTab();
                Str title = tab && len(tab->frameTitle) ? tab->frameTitle : StrL("SumatraPDF");
                drag->FlexRowDir(cx->app)->ItemsCenter()->PadX(6)->Child(gp::TextEl(cx->a, GpuiDup(cx->a, title))
                                                                             ->TextStart(cx->app)
                                                                             ->Font(AppUiFontPx(kTabFontPx))
                                                                             ->Fg(ToGpui(ThemeWindowTextColor()))
                                                                             ->Flex1()
                                                                             ->Truncate());
            }
            row1->Child(drag);
        }
        row1->Child(gp::Div(cx->a)->W((float)kTabsButtonGapX)->H((float)winBtn)->Shrink0()->Click(gp::ClickWinCaption));
    }
    row1->Child(CaptionButton(cx, CB_MINIMIZE, gp::ClickWinMin, winBtn));
    row1->Child(CaptionButton(cx, maximized ? CB_RESTORE : CB_MAXIMIZE, gp::ClickWinMax, winBtn));
    row1->Child(CaptionButton(cx, CB_CLOSE, gp::ClickWinClose, winBtn));
    root->Child(row1);
    if (twoRow && tabs) {
        root->Child(tabs);
    }
}

// gpui keeps the last kFrameTraceCap frames per window; the cursor makes each
// call report only what was drawn since the previous one
TempStr AppShellFrameStatsTemp(MainWindow* win, bool reset) {
    static u64 cursor = 0;
    if (reset) {
        cursor = 0;
    }
    if (!win || !win->gpuiWin) {
        return StrL("frames=0");
    }
    gp::FrameTiming frames[gp::kFrameTraceCap];
    int n = gp::WindowCollectFrames(win->gpuiWin, &cursor, frames, gp::kFrameTraceCap);
    if (n <= 0) {
        return StrL("frames=0");
    }
    float ms[gp::kFrameTraceCap];
    double total = 0;
    double maxMs = 0;
    int over16 = 0;
    for (int i = 0; i < n; i++) {
        float v = frames[i].drawSecs * 1000.0f;
        ms[i] = v;
        total += v;
        if (v > maxMs) {
            maxMs = v;
        }
        if (v > 16.0f) {
            over16++;
        }
    }
    // insertion sort: at most kFrameTraceCap values
    for (int i = 1; i < n; i++) {
        float v = ms[i];
        int j = i - 1;
        for (; j >= 0 && ms[j] > v; j--) {
            ms[j + 1] = ms[j];
        }
        ms[j + 1] = v;
    }
    int idx = (n * 95) / 100;
    if (idx >= n) {
        idx = n - 1;
    }
    return fmt("frames=%d meanMs=%.2f p95Ms=%.2f maxMs=%.2f over16ms=%d", n, total / n, (double)ms[idx], maxMs, over16);
}

static gp::Modifiers TestMods(int mods) {
    gp::Modifiers m;
    m.control = (mods & 1) != 0;
    m.shift = (mods & 2) != 0;
    m.alt = (mods & 4) != 0;
    m.platform = (mods & 8) != 0;
    return m;
}

static gp::MouseButton TestButton(int b) {
    switch (b) {
        case 1:
            return gp::MouseButton::Right;
        case 2:
            return gp::MouseButton::Middle;
        // the side buttons, Windows' XBUTTON1 / XBUTTON2
        case 3:
            return gp::MouseButton::NavigateBack;
        case 4:
            return gp::MouseButton::NavigateForward;
    }
    return gp::MouseButton::Left;
}

// A handled key tells gpui to drop the next character. Call this when that
// key does not send a WM_CHAR, so the flag does not eat a later one.
void AppShellClearEatChar(MainWindow* win) {
    if (win && win->gpuiWin) {
        win->gpuiWin->eatChar = false;
    }
}

// A posted wheel while CHM or HTML is current. The web view is a native
// child and does not see it; the frame scrolls the page from script.
static bool ForwardTestWheelToBrowser(MainWindow* win, int delta, int mods) {
    if (!win) {
        return false;
    }
    BrowserDocController* doc = win->AsBrowser();
    if (!doc || !doc->docView || BrowserViewIsMarkdown(doc->docView)) {
        return false;
    }
    bool horizontal = delta >= 500000;
    if (horizontal) {
        delta -= 1000000;
    }
    // Command is Ctrl. Ctrl+wheel is zoom, which this page does not do.
    if ((mods & 1) || (mods & 8)) {
        return true;
    }
    if ((mods & 2) != 0) {
        horizontal = true;
    }
    int d = -delta;
    BrowserViewEval(doc->docView, horizontal ? fmt("window.scrollBy(%d, 0)", d) : fmt("window.scrollBy(0, %d)", d));
    return true;
}

// a trackpad pinch at (x, y) dips: phase 0 begin, 1 change, 2 end;
// magnification in thousandths. Replies with the zoom after it.
static TempStr TestPinchTemp(MainWindow* win, int x, int y, int phase, int milli) {
    bool handled = DocCanvasPinch(win, (PinchPhase)phase, (float)milli / 1000.f, (float)x, (float)y);
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    float zoom = dm ? dm->GetZoomVirtual(true) : 0.f;
    return fmt("OK handled=%d zoom=%.2f", handled ? 1 : 0, zoom);
}

// ng: kinds are key / keyup (a = vk, b = mods: 1 Ctrl, 2 Shift, 4 Alt,
// 8 auto-repeat), char (a = code point), down / up / click (a, b = x, y in
// dips; c = button: 0 left, 1 right, 2 middle; d = mods: 1 Ctrl, 2 Shift,
// 4 Alt, 8 Command), move (c = pressed
// button + 1, or 0), wheel (c = delta in 120ths of a notch, 1000000 + delta
// for a horizontal one) and wheelxy (a trackpad slide: c = deltaY, d = deltaX
// in 120ths of a notch, positive scrolls up / left) and pinch (see
// TestPinchTemp). k is dips per unit of a mouse x, y.
TempStr AppShellTestInput(MainWindow* win, Str kind, int a, int b, int c, int d, float k) {
    // a modal dialog in a window of its own has the input, as on screen: the
    // main window is disabled, so what a test sends "to the window" is the
    // dialog's (mouse coordinates are the dialog's client area then)
    if (ToolWindow* modal = ToolWindowModalOf(win)) {
        TempStr res = AppShellTestInputGpui(ToolWindowGpui(modal), kind, a, b, c, d, k);
        ToolWindowInvalidate(modal);
        return res;
    }
    // and so has one of orig's modeless dialogs while it is the active window
    if (gp::Window* dlgWin = DlgWindowInputTarget(win)) {
        TempStr res = AppShellTestInputGpui(dlgWin, kind, a, b, c, d, k);
        gp::AppInvalidate(dlgWin);
        return res;
    }
    // the command palette's popup window takes the keyboard while it is up.
    // The query field eats Home, arrows and Escape before the palette's handler.
    if (str::Eq(kind, StrL("key")) && CommandPaletteOnKeyDown(win, a, (b & 2) != 0, (b & 1) != 0)) {
        return StrL("OK eaten=1");
    }
    if (gp::Window* paletteWin = CommandPaletteInputWindow(win)) {
        TempStr res = AppShellTestInputGpui(paletteWin, kind, a, b, c, d, k);
        gp::AppInvalidate(paletteWin);
        return res;
    }
    if (str::Eq(kind, StrL("wheel")) && ForwardTestWheelToBrowser(win, c, d)) {
        return StrL("OK");
    }
    // a posted WM_CHAR never becomes a gpui keydown. Windows eats it in the
    // subclass proc; a real key still toggles from OnKeyDown.
    if (str::Eq(kind, StrL("char")) && SelectTextWithKeyboardOnChar(win, a)) {
        return StrL("OK");
    }
    if (str::Eq(kind, StrL("pinch"))) {
        return TestPinchTemp(win, a, b, c, d);
    }
    return AppShellTestInputGpui(win ? win->gpuiWin : nullptr, kind, a, b, c, d, k);
}

TempStr AppShellTestInputGpui(gp::Window* gw, Str kind, int a, int b, int c, int d, float k) {
    if (!gw) {
        return StrL("ERR no-window");
    }
    float x = (float)a * k;
    float y = (float)b * k;
    if (str::Eq(kind, StrL("key"))) {
        gp::KeyDownFlags flags;
        flags.held = (b & 8) != 0;
        bool eaten = gp::WindowKeyDown(gw, a, (b & 2) != 0, (b & 1) != 0, (b & 4) != 0, (b & 16) != 0, false, flags);
        // a handled key makes gpui drop the WM_CHAR that follows it. None
        // follows here, so the next "char" - another keystroke - was dropped
        gw->eatChar = false;
        return fmt("OK eaten=%d", eaten ? 1 : 0);
    }
    if (str::Eq(kind, StrL("keyup"))) {
        gp::WindowKeyUp(gw, a, (b & 2) != 0, (b & 1) != 0, (b & 4) != 0, (b & 16) != 0);
        return StrL("OK");
    }
    if (str::Eq(kind, StrL("char"))) {
        gp::WindowChar(gw, (u32)a, false, false);
        return StrL("OK");
    }
    if (str::Eq(kind, StrL("move"))) {
        gp::PlatformInput in = gp::InputMouseMove(x, y, c != 0, TestButton(c - 1), TestMods(d));
        gp::WindowDispatchInput(gw, &in);
        return StrL("OK");
    }
    if (str::Eq(kind, StrL("wheel"))) {
        bool horizontal = c >= 500000;
        if (horizontal) {
            c -= 1000000;
        }
        float delta = (float)c / 120.f * gp::WheelNotchPixels(gw->app);
        gp::PlatformInput in = gp::InputScrollWheel(x, y, horizontal ? -delta : 0.f, horizontal ? 0.f : delta, false,
                                                    TestMods(d), gp::TouchPhase::Moved);
        gp::WindowDispatchInput(gw, &in);
        return StrL("OK");
    }
    bool startScroll = str::Eq(kind, StrL("wheelxy-start"));
    if (startScroll || str::Eq(kind, StrL("wheelxy"))) {
        float notch = gp::WheelNotchPixels(gw->app);
        float dy = (float)c / 120.f * notch;
        float dx = (float)d / 120.f * notch;
        auto phase = startScroll ? gp::TouchPhase::Started : gp::TouchPhase::Moved;
        gp::PlatformInput in = gp::InputScrollWheel(x, y, dx, dy, true, gp::Modifiers{}, phase);
        gp::WindowDispatchInput(gw, &in);
        return StrL("OK");
    }
    bool isDown = str::Eq(kind, StrL("down"));
    bool isUp = str::Eq(kind, StrL("up"));
    bool isClick = str::Eq(kind, StrL("click"));
    if (!isDown && !isUp && !isClick) {
        return StrL("ERR kind");
    }
    gp::MouseButton btn = TestButton(c);
    if (isDown || isClick) {
        gp::PlatformInput mv = gp::InputMouseMove(x, y, false, btn, TestMods(d));
        gp::WindowDispatchInput(gw, &mv);
        int clicks = gp::WindowClickCount(gw, x, y, btn);
        gp::PlatformInput in = gp::InputMouseDown(btn, x, y, TestMods(d), clicks, false);
        gp::WindowDispatchInput(gw, &in);
    }
    if (isUp || isClick) {
        gp::PlatformInput in = gp::InputMouseUp(btn, x, y, TestMods(d), gp::WindowCurrentClickCount(gw));
        gp::WindowDispatchInput(gw, &in);
    }
    return StrL("OK");
}

#if OS_WIN
// Windows tests aim input at a frame or a tool window, at its client pixels
TempStr AppShellTestInputHwnd(HWND hwnd, Str kind, int a, int b, int c, int d) {
    MainWindow* win = AppShellWindowFromHwnd(hwnd);
    ToolWindow* tw = win ? nullptr : ToolWindowFromHwnd(hwnd);
    gp::Window* gw = win ? win->gpuiWin : ToolWindowGpui(tw);
    // as PostMessage to a window that closed (Esc's key up after the key down)
    if (!gw) {
        return StrL("OK gone");
    }
    gp::WinSize ws = gp::WindowSize(gw);
    float k = (ws.dipW > 0 && ws.pxW > 0) ? ws.dipW / (float)ws.pxW : 1.f;
    if (win) {
        // the frame's arrow keys scroll a CHM or markdown page, as WM_KEYDOWN does
        bool isKey = str::Eq(kind, StrL("key"));
        if ((isKey || str::Eq(kind, StrL("keyup"))) && ForwardBrowserMsg(win, isKey ? WM_KEYDOWN : WM_KEYUP, a, 0)) {
            return StrL("OK");
        }
        return AppShellTestInput(win, kind, a, b, c, d, k);
    }
    TempStr res = AppShellTestInputGpui(gw, kind, a, b, c, d, k);
    ToolWindowInvalidate(tw);
    return res;
}

// orig's WM_CONTEXTMENU: from the keyboard (-1, -1) the Apps key's menu, from a
// screen point the menu a right click there opens. Both are gpui's menus.
// False for a point outside the client area (a border): DefWindowProc's.
bool AppShellOnWmContextMenu(MainWindow* win, int screenX, int screenY) {
    gp::Window* gw = win ? win->gpuiWin : nullptr;
    HWND hwnd = AppShellNativeHwnd(win);
    if (!gw || !hwnd) {
        return false;
    }
    float k = CanvasScale(win);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (screenX == -1 && screenY == -1) {
        // orig opens it at the cursor; gpui's position is stale until the mouse moves here
        POINT cur{};
        if (GetCursorPos(&cur) && ScreenToClient(hwnd, &cur) && PtInRect(&rc, cur)) {
            gp::PlatformInput mv =
                gp::InputMouseMove((float)cur.x * k, (float)cur.y * k, false, gp::MouseButton::Left, gp::Modifiers{});
            gp::WindowDispatchInput(gw, &mv);
        }
        gp::WindowKeyDown(gw, VK_APPS, false, false, false, false, false, gp::KeyDownFlags{});
        gp::WindowKeyUp(gw, VK_APPS, false, false, false, false);
        gw->eatChar = false;
        gp::AppInvalidate(gw);
        return true;
    }

    POINT pt{screenX, screenY};
    ScreenToClient(hwnd, &pt);
    if (!PtInRect(&rc, pt)) {
        return false;
    }
    float x = (float)pt.x * k;
    float y = (float)pt.y * k;
    gp::MouseButton btn = gp::MouseButton::Right;
    gp::PlatformInput mv = gp::InputMouseMove(x, y, false, btn, gp::Modifiers{});
    gp::WindowDispatchInput(gw, &mv);
    int clicks = gp::WindowClickCount(gw, x, y, btn);
    gp::PlatformInput down = gp::InputMouseDown(btn, x, y, gp::Modifiers{}, clicks, false);
    gp::WindowDispatchInput(gw, &down);
    gp::PlatformInput up = gp::InputMouseUp(btn, x, y, gp::Modifiers{}, gp::WindowCurrentClickCount(gw));
    gp::WindowDispatchInput(gw, &up);
    gp::AppInvalidate(gw);
    return true;
}
#endif

static bool NotifShownNow(MainWindow* win, NotificationWnd* n);

// every outline row, collapsed ones included: the native tree only inserts a
// collapsed branch when a test expands it, then TVM_GETCOUNT sees them
static int CountTocItems(TocItem* item) {
    int n = 0;
    for (; item; item = item->next) {
        n++;
        n += CountTocItems(item->child);
    }
    return n;
}

TempStr AppShellUiStateTemp(MainWindow* win) {
    gp::Window* gw = win ? win->gpuiWin : nullptr;
    if (!gw || !win->shell) {
        return StrL("ERR no-window");
    }
    auto* view = (ShellView*)gp::EntityGet(gw->app, win->shell->view.id);
    auto* mb = view ? (gpc::AppMenuBarState*)gp::EntityGet(gw->app, view->menuBarState.id) : nullptr;
    // the focus is a modal dialog's while one is up in a window of its own
    ToolWindow* modal = ToolWindowModalOf(win);
    gp::Window* dlgWin = modal ? ToolWindowGpui(modal) : DlgWindowInputTarget(win);
    gp::Window* paletteWin = dlgWin ? nullptr : CommandPaletteInputWindow(win);
    gp::Window* focusWin = dlgWin ? dlgWin : paletteWin ? paletteWin : gw;
    bool edit = focusWin->input && focusWin->input->focused;
    WindowTab* tab = win->CurrentTab();
    str::Builder out;
    out.Append(fmt("focus frame=%d edit=%d id=%d", !dlgWin && !paletteWin && AppShellIsFrameFocused(win) ? 1 : 0,
                   edit ? 1 : 0, gp::WindowFocusedId(focusWin)));
    if (edit) {
        gp::Str v = gp::InputValue(focusWin->input);
        out.Append(fmt(" editText='%s'", Str{(char*)v.s, (int)v.len}));
    }
    out.Append(fmt(" menu=%d menuArmed=%d menuBarVisible=%d menuBarTemp=%d", mb ? mb->selected : -1,
                   view ? view->menuArmedIdx : -1, win->isMenuBarVisible ? 1 : 0, view && view->menuBarTemp ? 1 : 0));
    out.Append(fmt(" menuOverflow=%d", view ? view->menuOverflow : -1));
    out.Append(fmt(" page=%d findUI=%d selection=%d annotSel=%d presentation=%d fullscreen=%d mouseAction=%d",
                   win->ctrl ? win->ctrl->CurrentPageNo() : 0, IsFindUIVisible(win) ? 1 : 0, win->showSelection ? 1 : 0,
                   tab && tab->selectedAnnotation ? 1 : 0, (int)win->InPresentation(), win->IsFullScreen() ? 1 : 0,
                   (int)win->mouseAction));
    out.Append(
        fmt(" placing=%d textSelectMode=%d", IsPlacingAnnotation(win) ? 1 : 0, win->textSelectModeActive ? 1 : 0));
    int tocItems = 0;
    if (win->ctrl) {
        TocTree* tree = win->ctrl->GetToc();
        if (tree && tree->root) {
            tocItems = CountTocItems(tree->root->child);
        }
    }
    out.Append(fmt(" toc=%d tocItems=%d fav=%d tabs=%d windows=%d", win->uiState.tocVisible ? 1 : 0, tocItems,
                   win->uiState.favVisible ? 1 : 0, win->TabCount(), len(gWindows)));
    out.Append(fmt(" pageBox=%d chapterBox=%d pageText='%s'", IsToolbarLocationBoxFocused(win, false) ? 1 : 0,
                   IsToolbarLocationBoxFocused(win, true) ? 1 : 0, ToolbarPageBoxTextTemp(win)));
    out.Append(fmt(" scrollVis=%d/%d", win->scrollV.visible ? 1 : 0, win->scrollH.visible ? 1 : 0));
    // the smart bar is a later canvas child, so it paints above the page
    bool overlayV = win->scrollV.visible && IsOverlayScrollbarVisible(win->overlayScrollV);
    bool overlayH = win->scrollH.visible && IsOverlayScrollbarVisible(win->overlayScrollH);
    out.Append(fmt(" overlayV=%d overlayH=%d overlayAbove=%d", overlayV ? 1 : 0, overlayH ? 1 : 0,
                   (overlayV || overlayH) ? 1 : 0));
    out.Append(SidebarStateTemp(win));
    DisplayModel* dm = win->AsFixed();
    if (dm) {
        Rect vp = dm->GetViewPort();
        out.Append(fmt(" view=%d,%d zoom=%.1f", vp.x, vp.y, (double)dm->GetZoomReal(dm->CurrentPageNo())));
    }
    out.Append(fmt(" annotHover=%d", IsAnnotationHoverOverlayVisible(win) ? 1 : 0));
    // the tooltip gpui shows or is about to show (it is a layer of its own,
    // which a window capture does not have)
    auto* tipOverlay = (gp::TooltipOverlay*)gp::EntityGet(gw->app, gw->tooltip);
    if (!tipOverlay || !(tipOverlay->hasContent || tipOverlay->hasPending)) {
        tipOverlay = (gp::TooltipOverlay*)gp::EntityGet(gw->app, gw->rootTooltip);
    }
    if (tipOverlay && (tipOverlay->hasContent || tipOverlay->hasPending)) {
        auto& request = tipOverlay->hasContent ? tipOverlay->content : tipOverlay->pending;
        gp::Str tip = request.text;
        out.Append(fmt(" tip='%s'", Str{(char*)tip.s, (int)tip.len}));
        if (request.hasPreferredPlacement) {
            out.Append(fmt(" tipPlacement=%d", (int)request.preferredPlacement));
        }
    }
    Rect crc = win->canvasRc;
    out.Append(fmt(" canvas=%d,%d,%d,%d", crc.x, crc.y, crc.dx, crc.dy));
    if (win->overlayScrollV) {
        OverlayScrollbar* v = win->overlayScrollV;
        OverlayScrollbar* h = win->overlayScrollH;
        out.Append(fmt(" sbV=%d/%d/%d sbH=%d/%d/%d", (int)v->state, OverlayScrollbarWidth(v), v->nPos, (int)h->state,
                       OverlayScrollbarWidth(h), h->nPos));
    }
    bool dialogUp = dlgWin || DialogsAccelTable(win) != DialogAccels::All;
    out.Append(fmt(" popup=%d dialog=%d overlay=%d", IsTrackedPopupOpenInApp(gw->app) ? 1 : 0, dialogUp ? 1 : 0,
                   paletteWin || (view && view->overlayUp) ? 1 : 0));
    // macOS has no IsIconic for a test to call
    out.Append(fmt(" minimized=%d", gp::AppIsMinimized(gw) ? 1 : 0));
    // what -for-testing kept from opening in a browser or Finder
    out.Append(fmt(" launchesBlocked=%d", gExternalLaunchesBlocked));
    // the toast is drawn in the frame, so a test cannot find it as a child window
    int nNotif = 0;
    str::Builder notifs;
    for (NotificationWnd* n : GetNotifications()) {
        if (!NotifShownNow(win, n)) {
            continue;
        }
        if (nNotif > 0) {
            notifs.AppendChar('|');
        }
        notifs.Append(n->msg);
        nNotif++;
    }
    out.Append(fmt(" notif=%d notifMsg='%s' rtl=%d", nNotif, ToStrTemp(notifs), IsUIRtl() ? 1 : 0));
    return ToStrTemp(out);
}

void AppShellSuppressAltMenu(MainWindow* win) {
    if (!win || !win->gpuiWin || !win->shell) {
        return;
    }
    auto* view = (ShellView*)gp::EntityGet(win->gpuiWin->app, win->shell->view.id);
    if (view) {
        view->menuKey = 0;
    }
}

// orig's MainWindow::Focus(): bring the window to the foreground. Used by the
// DDE / reuse-instance handlers, which open a file into a running instance.
void AppShellActivateWindow(MainWindow* win) {
    if (win && win->gpuiWin) {
        gp::AppActivate(win->gpuiWin);
    }
}

#if !OS_DARWIN
void AppShellRaiseAbove(MainWindow*) {}
#endif

void AppShellMinimizeWindow(MainWindow* win) {
    if (!win || !win->gpuiWin) {
        return;
    }
    // a window that isn't on screen yet can't be minimized
    bool wasHidden = win->shell && win->shell->hiddenUntilReady;
    MaybeRevealStartupWindow(win, "minimize");
    // macOS ignores miniaturize for a window ordered front in this same turn
    // (or, not painted yet, ordered front with its next paint): minimize
    // after the next paint
    if (win->shell && (wasHidden || !gp::WindowIsVisible(win->gpuiWin))) {
        win->shell->minimizeWhenShown = true;
        AppShellInvalidate(win);
        return;
    }
    gp::AppMinimize(win->gpuiWin);
}

// F6 treats the unfocused root as the document frame, like orig's frame HWND.
bool AppShellIsFrameFocused(MainWindow* win) {
    if (!win || !win->gpuiWin || !win->shell) {
        return false;
    }
    gp::FocusHandle focused = gp::WindowFocused(win->gpuiWin);
    return !focused.IsValid() || gp::FocusHandleIsFocused(win->gpuiWin, win->shell->frameFocus);
}

#if !OS_WIN
// the OS's preferred languages, as BCP 47 tags ("zh-Hans-CN") or $LANG values
void GetSystemPreferredLocales(StrVec& out) {
    Str all = FromGpui(gp::PlatPreferredLocalesTemp());
    Split(&out, all, StrL("\n"), true);
}
#endif

void AppShellFocusFrame(MainWindow* win) {
    if (!win || !win->gpuiWin || !win->shell) {
        return;
    }
    gp::Window* gw = win->gpuiWin;
    if (gw->input) {
        gp::InputBlur(gw->input, gw->app, gw);
    }
    gp::FocusHandleFocus(gw, win->shell->frameFocus);
    AppShellInvalidate(win);
#if OS_WASM
    // gpui's key listener is on the canvas element. Focusing the frame inside
    // the window does not focus that element, so the keys never arrive.
    WasmFocusCanvas();
#endif
}

void AppShellQuit() {
#if OS_WASM
    WasmNotifyExit();
#endif
    if (gApp) {
        gp::AppQuitAll(gApp);
    }
}

#if !OS_WIN
// ng: the Windows versions drive the native frame from NativeWindow.cpp.
void AppShellSetFullScreen(MainWindow* win, bool fullScreen, bool) {
    gp::Window* gw = win ? win->gpuiWin : nullptr;
    if (!gw) {
        return;
    }
#if OS_DARWIN
    // toggleFullScreen refuses a client-titlebar window and can close it.
    // Cover the monitor, and put the old frame back on the way out.
    if (fullScreen) {
        Rect cur = FromGpui(gp::WindowFrameBounds(gw));
        if (!cur.IsEmpty()) {
            win->normalWindowRc = cur;
        }
        gp::ScreenBounds mon = gp::WindowDisplayBounds(gw);
        if (!mon.IsEmpty()) {
            gp::WindowSetFrameBounds(gw, mon);
        }
        return;
    }
    if (!win->normalWindowRc.IsEmpty()) {
        gp::WindowSetFrameBounds(gw, ToGpuiScreen(win->normalWindowRc));
    }
#else
    gp::WindowSetFullScreen(gw, fullScreen);
#endif
}

#if OS_WASM
bool AppShellNormalWindowRect(MainWindow*, Rect*) {
    return false;
}
#else
// the frame's rectangle while it is neither maximized, minimized nor full
// screen. Kept on the MainWindow: settings are also saved after gpui
// destroyed the frames.
static void RememberNormalFrame(MainWindow* win) {
    gp::Window* gw = win ? win->gpuiWin : nullptr;
    if (!gw || gw->maximized || win->isMaximized || win->IsFullScreenOrPresentation() || gp::AppIsMinimized(gw)) {
        return;
    }
    Rect r = FromGpui(gp::WindowFrameBounds(gw));
    if (!r.IsEmpty()) {
        win->normalWindowRc = r;
    }
}

bool AppShellNormalWindowRect(MainWindow* win, Rect* out) {
    if (!win) {
        return false;
    }
    if (IsMainWindowValidAndNotClosing(win)) {
        RememberNormalFrame(win);
    }
    if (win->normalWindowRc.IsEmpty()) {
        return false;
    }
    *out = win->normalWindowRc;
    return true;
}
#endif

int AppShellWindowDpi(MainWindow*) {
    return 96;
}

#if OS_WASM

Rect AppShellWindowScreenRect(MainWindow* win) {
    return win ? win->frameRc : Rect{};
}

Rect AppShellCanvasScreenRect(MainWindow*) {
    return {};
}

bool AppShellPlaceWindow(MainWindow*, Rect, bool) {
    return false;
}

Rect AppShellWorkArea(MainWindow*) {
    return {};
}

Rect AppShellMonitorRect(MainWindow*) {
    return {};
}

Rect AppShellShiftToWorkArea(Rect rect, MainWindow*, bool) {
    return rect;
}

#else // macOS, Linux

Rect AppShellWindowScreenRect(MainWindow* win) {
    if (!win || !win->gpuiWin) {
        return {};
    }
    Rect r = FromGpui(gp::WindowFrameBounds(win->gpuiWin));
    return r.IsEmpty() ? win->frameRc : r;
}

Rect AppShellCanvasScreenRect(MainWindow* win) {
    if (!win || !win->gpuiWin || win->canvasRc.IsEmpty()) {
        return {};
    }
    Rect content = FromGpui(gp::WindowContentBounds(win->gpuiWin));
    if (content.IsEmpty()) {
        return {};
    }
    Rect c = win->canvasRc;
    return Rect{content.x + c.x, content.y + c.y, c.dx, c.dy};
}

void AppShellExpectFrame(MainWindow* win, Rect r) {
    if (!win || !win->gpuiWin || r.IsEmpty()) {
        return;
    }
    Rect frame = FromGpui(gp::WindowFrameBounds(win->gpuiWin));
    Rect content = FromGpui(gp::WindowContentBounds(win->gpuiWin));
    if (frame.IsEmpty() || content.IsEmpty()) {
        return;
    }
    // the decorations around the client stay the same when the frame moves
    int dx = r.dx - (frame.dx - content.dx);
    int dy = r.dy - (frame.dy - content.dy);
    if (dx > 0 && dy > 0) {
        win->frameRc = Rect{0, 0, dx, dy};
    }
}

bool AppShellPlaceWindow(MainWindow* win, Rect r, bool maximize) {
    gp::Window* gw = win ? win->gpuiWin : nullptr;
    if (!gw) {
        return false;
    }
    if (!r.IsEmpty()) {
        gp::WindowSetFrameBounds(gw, ToGpuiScreen(r));
    }
    if (maximize) {
#if OS_LINUX
        gp::WindowRequestMaximize(gw);
#else
        gp::ScreenBounds work = gp::WindowDisplayVisibleBounds(gw);
        if (!work.IsEmpty()) {
            gp::WindowSetFrameBounds(gw, work);
        }
        win->isMaximized = true;
        gw->maximized = true;
#endif
    }
    return true;
}

Rect AppShellWorkArea(MainWindow* win) {
    return FromGpui(gp::WindowDisplayVisibleBounds(win ? win->gpuiWin : nullptr));
}

Rect AppShellMonitorRect(MainWindow* win) {
    return FromGpui(gp::WindowDisplayBounds(win ? win->gpuiWin : nullptr));
}

// same rules as ShiftRectToWorkArea
Rect AppShellShiftToWorkArea(Rect rect, MainWindow* win, bool fully) {
    gp::ScreenBounds area = gp::WindowDisplayVisibleBounds(win ? win->gpuiWin : nullptr);
    return FromGpui(gp::ScreenBoundsShiftInto(ToGpuiScreen(rect), area, fully));
}

#endif // macOS, Linux

void AppShellShowCursor(MainWindow* win, bool show) {
    if (win && win->gpuiWin) {
        gp::WindowSetCursorVisible(win->gpuiWin, show);
    }
}

void AppShellPreventSleep(bool) {}
#endif

gp::App* AppShellGetApp() {
    return gApp;
}

// where the window's content (client area) starts on screen
Point AppShellContentOrigin(MainWindow* win) {
#if OS_WIN
    POINT o{0, 0};
    if (HWND hwnd = AppShellNativeHwnd(win)) {
        ClientToScreen(hwnd, &o);
    }
    return Point(o.x, o.y);
#else
    Rect content = win && win->gpuiWin ? FromGpui(gp::WindowContentBounds(win->gpuiWin)) : Rect{};
    if (content.IsEmpty()) {
        content = AppShellWindowScreenRect(win);
    }
    return Point(content.x, content.y);
#endif
}

// A rect in window dips as screen pixels, for tests. Off Windows tests use
// gpui's window coordinates, so it comes back as is.
Rect AppShellDipsToScreen(gp::Window* gw, float x, float y, float dx, float dy) {
#if OS_WIN
    HWND hwnd = gw ? (HWND)gp::PlatWindowHandle(gw) : nullptr;
    float scale = hwnd ? (float)DpiGetForHwnd(hwnd) / 96.f : 1.f;
    POINT p{(int)(x * scale), (int)(y * scale)};
    if (hwnd) {
        ClientToScreen(hwnd, &p);
    }
    return Rect{p.x, p.y, (int)(dx * scale), (int)(dy * scale)};
#else
    (void)gw;
    return Rect{(int)x, (int)y, (int)dx, (int)dy};
#endif
}

#if !OS_WIN
static bool SystemUsesDarkMode() {
    return gApp && gp::AppWindowAppearance(gApp) == gp::WindowAppearance::Dark;
}

static void OnWindowAppearanceChanged(gp::App*, gp::WindowAppearance) {
    UpdateThemeAfterSystemColorChange();
}
#endif

void AppShellSettingChanged() {
    MenuCuesRefresh();
}

// The selected UI language can differ from the system locale.
void AppShellSyncDirection() {
    if (gApp) {
        gp::LayoutDirectionSetGlobal(gApp, IsUIRtl() ? gp::LayoutDirection::Rtl : gp::LayoutDirection::Ltr);
    }
}

bool AppShellSidebarOnRight() {
    return IsUIRtl() != (gSettings && gSettings->sidebarOnOppositeSide);
}

void AppShellSetApp(gp::App* app) {
    gApp = app;
    AppShellSyncDirection();
#if !OS_WIN
    // orig's WM_SETTINGCHANGE "ImmersiveColorSet": Theme = System follows the
    // system's light / dark mode. LoadSettings() resolved it before there was
    // an app to ask.
    ThemeSetSystemDarkModeQuery(SystemUsesDarkMode);
    gp::AppOnWindowAppearanceChanged(app, OnWindowAppearanceChanged);
    UpdateThemeAfterSystemColorChange();
#endif
}

void AppShellCloseWindow(MainWindow* win) {
    ToolWindowsCloseFor(win);
    if (win && win->gpuiWin) {
        gp::WindowOnShouldClose(win->gpuiWin, nullptr, nullptr);
        gp::AppQuit(win->gpuiWin);
        win->gpuiWin = nullptr;
    }
}

void AppShellDeleteWindow(MainWindow* win) {
    AppShellForgetNativeHwnd(win);
    if (!win->shell) {
        return;
    }
    delete win->shell;
    win->shell = nullptr;
}

// ng: gpui never tells the application that its window went away (see "gpui
// gaps"), so the tick of a surviving window notices the closed one. With the
// last window gone the message loop stops and GpuiMain's shutdown does it.
void AppShellReapClosedWindows() {
    Vec<MainWindow*> wins = gWindows;
    for (MainWindow* win : wins) {
        if (!IsMainWindowValid(win) || win->isBeingClosed) {
            continue;
        }
        if (win->gpuiWin && win->gpuiWin->running) {
            continue;
        }
        logf("AppShellReapClosedWindows: window 0x%p was closed\n", win);
        win->gpuiWin = nullptr;
        CloseWindow(win, false);
    }
}

void AppShellSetTitle(MainWindow* win, Str title) {
    if (win && win->gpuiWin) {
        gp::AppSetTitle(win->gpuiWin, ToGpui(title));
    }
}

#if OS_LINUX
static bool HasProgramInPath(Str name) {
    const char* pathEnv = getenv("PATH");
    if (!pathEnv) {
        return false;
    }
    StrVec dirs;
    Split(&dirs, Str(pathEnv), StrL(":"), true);
    for (Str dir : dirs) {
        if (file::Exists(path::JoinTemp(dir, name))) {
            return true;
        }
    }
    return false;
}
#endif

// ng: without zenity or kdialog gpui's prompt returns nothing; the port's own
// pickers are there for that
bool AppShellHasOsFilePicker() {
#if OS_LINUX
    static int has = -1;
    if (has < 0) {
        has = (HasProgramInPath(StrL("zenity")) || HasProgramInPath(StrL("kdialog"))) ? 1 : 0;
        logf("AppShellHasOsFilePicker: %d\n", has);
    }
    return has == 1;
#else
    return true;
#endif
}

struct PickFileCtx {
    Func1<Str> onPicked;
};

static void OnOwnPickerDone(PickFileCtx* ctx, SavePathArgs* args) {
    Func1<Str> onPicked = ctx->onPicked;
    delete ctx;
    if (len(args->path) > 0) {
        TempStr path = str::DupTemp(args->path);
        onPicked.Call(path);
    }
}

bool AppShellPickFileAsync(MainWindow* win, Str title, Str filter, const Func1<Str>& onPicked) {
    if (!win || !win->gpuiWin) {
        return false;
    }
#if OS_WASM
    (void)title;
    (void)filter;
    WasmPickFile(onPicked);
    return true;
#else
    if (AppShellHasOsFilePicker()) {
        return false;
    }
    // the port's dialog, in the mode that picks a file that exists
    auto* ctx = new PickFileCtx{onPicked};
    auto* args = new SavePathArgs();
    args->win = win;
    args->title = str::Dup(len(title) > 0 ? title : Tr("Open"));
    WindowTab* tab = win->CurrentTab();
    TempStr dir = tab && len(tab->filePath) > 0 ? path::GetDirTemp(tab->filePath) : TempStr{};
    // only the directory matters; the name field starts empty
    args->initialPath = str::Dup(len(dir) > 0 ? path::JoinTemp(dir, StrL("")) : Str{});
    args->filter = str::Dup(filter);
    args->openExisting = true;
    args->onDone = MkFunc1(OnOwnPickerDone, ctx);
    ShowSavePathDialog(args);
    return true;
#endif
}

// ng: the same open prompt with a caller-chosen title (a certificate, an
// image)
TempStr AppShellPromptForPathTemp(MainWindow* win, Str title, Str filter, Str initialPath) {
    // orig's GetOpenFileNameW on Windows has no title of its own
    Str shown = NativeFileDlgEnabled() ? Str{} : (len(title) > 0 ? title : Tr("Open"));
    StrVec paths;
    if (!NativeOpenFileDlg(win, shown, filter, initialPath, false, &paths)) {
        return {};
    }
    return str::DupTemp(paths[0]);
}

// a folder, with gpui's prompt (it has no initial folder)
TempStr AppShellPromptForFolderTemp(MainWindow* win, Str title) {
    if (!win || !win->gpuiWin) {
        return {};
    }
    gp::PathPrompt prompt;
    prompt.files = false;
    prompt.directories = true;
    prompt.title = ToGpui(title);
    gp::TempStr path = gp::PromptForPathTemp(win->gpuiWin, prompt);
    return str::DupTemp(FromGpui(path));
}

#if OS_WASM
// WasmShell.js calls the sumatra_wasm_* functions below. A browser tab has
// one canvas, so one MainWindow.
static MainWindow* WasmMainWindow() {
    if (len(gWindows) == 0 || !IsMainWindowValidAndNotClosing(gWindows[0])) {
        return nullptr;
    }
    return gWindows[0];
}

// Ctrl+arrows, Ctrl+Backspace and the like move or delete by word in a text
// field, and gpui leaves every Ctrl chord but A/C/X/Y/Z with the browser
static bool IsTextEditKey(int vk) {
    return vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END ||
           vk == VK_BACK || vk == VK_DELETE;
}

// gpui left the key with the browser. 1 if the app should get it instead: a
// command is bound to it, or a focused text field uses it.
extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_wasm_key_wanted(int vk, int ch, int shift, int ctrl, int alt) {
    MainWindow* win = WasmMainWindow();
    if (!win || !win->gpuiWin) {
        return 0;
    }
    KeyShortcut sc;
    sc.vk = (u16)vk;
    sc.shift = shift != 0;
    sc.ctrl = ctrl != 0;
    sc.alt = alt != 0;
    sc.isVirt = true;
    if (IsBrowserReservedShortcut(sc)) {
        return 0;
    }
    gp::Window* gw = win->gpuiWin;
    bool inTextField = gw->input && gp::FocusHandleIsFocused(gw, gw->input->focus);
    if (inTextField && ctrl && !alt && IsTextEditKey(vk)) {
        return 1;
    }
    return WasmAcceleratorCmd((u16)vk, (u32)ch, ctrl != 0, shift != 0, alt != 0, GetMarkupSelection(win)) != 0;
}

// the key the page took from the browser, delivered the way gpui delivers keys
extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_wasm_key(int vk, int shift, int ctrl, int alt, int down, int repeat) {
    MainWindow* win = WasmMainWindow();
    if (!win || !win->gpuiWin) {
        return;
    }
    if (!down) {
        gp::WindowKeyUp(win->gpuiWin, vk, shift != 0, ctrl != 0, alt != 0);
        return;
    }
    gp::KeyDownFlags flags;
    flags.held = repeat != 0;
    gp::WindowKeyDown(win->gpuiWin, vk, shift != 0, ctrl != 0, alt != 0, false, false, flags);
}

// files dropped on the page, stored by WasmShell.js
extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_wasm_open_dropped() {
    Vec<Str> paths;
    WasmTakeDroppedPathsTemp(paths);
    MainWindow* win = WasmMainWindow();
    if (!win || paths.len == 0) {
        return;
    }
    OpenDroppedFiles(win, paths.els, paths.len);
}

// the browser left fullscreen by itself, e.g. on Esc, which the page never
// sees. A no-op when the app left it, as it exits its mode first.
extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_wasm_fullscreen_left() {
    for (MainWindow* win : gWindows) {
        if (win->IsFullScreenOrPresentation()) {
            ExitFullScreen(win);
        }
    }
}

// the version and git commit, for a crash report (WasmShell.js asks at startup)
extern "C" EMSCRIPTEN_KEEPALIVE const char* sumatra_wasm_build_info() {
    static char* info = nullptr;
    if (!info) {
        info = str::Dup(fmt("%s %s", currentVersion, gitCommitId)).s;
    }
    return info;
}

// The log, for a crash report. WasmShell.js reads them right after a trap, when
// the module's state can't be trusted: they only read globals (no lock, no
// allocation, no stack).
extern "C" EMSCRIPTEN_KEEPALIVE const char* sumatra_wasm_log_data() {
    return gLogBuf ? gLogBuf->els : nullptr;
}

extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_wasm_log_len() {
    return gLogBuf ? (int)gLogBuf->len : 0;
}

// a save to OPFS failed: the document or setting is only in this tab
extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_wasm_storage_error() {
    MainWindow* win = WasmMainWindow();
    if (!win) {
        return;
    }
    TempStr msg = fmt("%s: %s", Tr("Couldn't save to the browser's storage, changes are lost when the tab is closed"),
                      WasmStorageErrorTemp());
    ShowPlainWarningNotification(win, msg, kNotifNoTimeout);
}

// the page is being hidden and may be discarded: put the settings and the
// session into MEMFS now, WasmShell.js then copies them to OPFS
extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_wasm_flush() {
    if (!WasmMainWindow()) {
        return;
    }
    SaveSettingsNow();
}

// for the page's "leave site?" prompt
extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_wasm_has_unsaved() {
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            DisplayModel* dm = tab->AsFixed();
            if (dm && EngineHasUnsavedAnnotations(dm->GetEngine())) {
                return 1;
            }
        }
    }
    return 0;
}

// the browser's file input answers on a later event-loop turn, so the document
// is loaded from the callback and the prompt itself has nothing to return
static void OnWasmFilePicked(MainWindow* win, Str path) {
    if (IsMainWindowValidAndNotClosing(win)) {
        LoadDocument(win, path);
    }
}
#endif

TempStr AppShellPromptForFileTemp(MainWindow* win) {
    if (!win || !win->gpuiWin) {
        return {};
    }
#if OS_WASM
    WasmPickFile(MkFunc1(OnWasmFilePicked, win));
    return {};
#else
    gp::PathPrompt prompt;
    prompt.files = true;
    prompt.title = ToGpui(Tr("Open"));
    gp::TempStr path = gp::PromptForPathTemp(win->gpuiWin, prompt);
    // gpui's temp string lives in its own arena, ours has to outlive this call
    return str::DupTemp(FromGpui(path));
#endif
}

// orig's OFN_ALLOWMULTISELECT. ng: the browser's picker answers one path
bool AppShellPromptForFiles(MainWindow* win, Str filter, StrVec* pathsOut) {
    if (!win || !win->gpuiWin) {
        return false;
    }
#if !OS_WASM
    Str title = NativeFileDlgEnabled() ? Str{} : Tr("Open");
    return NativeOpenFileDlg(win, title, filter, {}, true, pathsOut);
#endif
    (void)filter;
    TempStr path = AppShellPromptForFileTemp(win);
    if (len(path) == 0) {
        return false;
    }
    pathsOut->Append(path);
    return true;
}

// --- key bindings -----------------------------------------------------------

static void OnCmdOutsideShell(gp::Window* gw, gp::ActionEvent* ev);

// set once the first window bound the keys; a settings reload before that
// has nothing to rebind
static bool gKeysBound = false;

static void BindKeys() {
    static bool cmdFallbackSet = false;
    if (!cmdFallbackSet) {
        gp::AppOnAction(ActSumatraCmd(), OnCmdOutsideShell);
        cmdFallbackSet = true;
    }
    int n = 0;
    const AccelStroke* strokes = GetAcceleratorStrokes(n);
    auto* bindings = AllocArrayTemp<gp::KeyBinding>(n);
    int nBind = 0;
    // last to first: the native menu bar shows the binding added last, and
    // the table lists a command's preferred shortcut first
    for (int i = n - 1; i >= 0; i--) {
        if (len(strokes[i].stroke) == 0) {
            continue;
        }
        gp::KeyBinding& b = bindings[nBind++];
        b.stroke = strokes[i].stroke.s;
        b.action = strokes[i].markup == MarkupSelection::None ? ActSumatraCmd() : ActMarkupShortcut();
        b.context = kShellKeyContext;
        b.arg = (intptr_t)strokes[i].cmd;
    }
    gp::KeymapBind(bindings, nBind);
    gKeysBound = true;
    logf("BindKeys: %d shortcuts bound\n", nBind);
}

// LoadSettings() rebuilt the accelerators (Shortcuts, custom commands with
// new ids). Clearing the keymap is safe: gpui's own default bindings notice
// the new KeymapGeneration() and bind themselves again.
void AppShellRebindKeys() {
    if (!gKeysBound) {
        return;
    }
    gp::KeymapClear();
    BindKeys();
}

// --- menu bar ---------------------------------------------------------------

// The macOS menu bar belongs to the process, so only the front window
// installs it. A rebuild of a background window waits until that window
// is the front one.
static bool gMenuDirty = true;
static MainWindow* gMenuOwner = nullptr;
static bool gMenuVis = true;

static bool WindowOwnsAppMenu(MainWindow* win) {
    if (!win || !win->gpuiWin) {
        return false;
    }
    if (win->gpuiWin->active) {
        return true;
    }
    for (MainWindow* w : gWindows) {
        if (w && w->gpuiWin && w->gpuiWin->active) {
            return false;
        }
    }
    MainWindow* last = nullptr;
    for (MainWindow* w : gWindows) {
        last = w;
    }
    return win == last;
}

static bool MenuContainsCmd(const MenuModel* menu, int cmdId) {
    if (!menu) {
        return false;
    }
    for (const MenuItemModel& it : menu->items) {
        if (it.cmdId == cmdId) {
            return true;
        }
        if (MenuContainsCmd(it.submenu, cmdId)) {
            return true;
        }
    }
    return false;
}

// One MenuModel level as gpui rows. Labels are temp strings; AppSetMenus
// copies them before it returns.
static int FillMenuRows(gp::MenuRow* dst, const MenuModel* menu) {
    int n = 0;
    for (const MenuItemModel& it : menu->items) {
        gp::MenuRow& row = dst[n++];
        if (it.separator) {
            row.separator = true;
            continue;
        }
        row.label = ToGpui(ParseMenuAccelTextTemp(it.title).display);
        row.disabled = it.disabled;
        if (it.submenu) {
            int subN = it.submenu->items.len;
            gp::MenuRow* sub = subN > 0 ? AllocArrayTemp<gp::MenuRow>(subN) : nullptr;
            row.submenu = sub;
            row.submenuN = sub ? FillMenuRows(sub, it.submenu) : 0;
            continue;
        }
        row.action = ActSumatraCmd();
        row.arg = it.cmdId;
        row.checked = it.checked;
    }
    return n;
}

// AppKit shows the first menu under the process name, whatever it is
// called here, so the application's own menu comes before File. The
// Window menu is the one AppKit keeps Minimize and the window list in.
static void InstallNativeMenu(MainWindow* win) {
    int nTop = 0;
    for (const MenuItemModel& it : win->menu->items) {
        if (it.submenu) {
            nTop++;
        }
    }
    gp::MenuDef* defs = AllocArrayTemp<gp::MenuDef>(nTop + 2);
    int n = 0;

    // the layout every Mac application's menu has; the role rows are AppKit's
    auto cmdRow = [](gp::MenuRow& row, Str title, int cmdId) {
        row.label = ToGpui(ParseMenuAccelTextTemp(title).display);
        row.action = ActSumatraCmd();
        row.arg = cmdId;
    };
    constexpr int kAppRows = 11;
    gp::MenuRow* appRows = AllocArrayTemp<gp::MenuRow>(kAppRows);
    // the application menu names the application: About SumatraPDF, Quit SumatraPDF
    cmdRow(appRows[0], Tr("About SumatraPDF"), CmdHelpAbout);
    appRows[1].separator = true;
    cmdRow(appRows[2], Tr("&Settings..."), CmdOptions);
    appRows[3].separator = true;
    appRows[4].role = gp::MenuRole::Services;
    appRows[5].separator = true;
    appRows[6].role = gp::MenuRole::Hide;
    appRows[7].role = gp::MenuRole::HideOthers;
    appRows[8].role = gp::MenuRole::ShowAll;
    appRows[9].separator = true;
    cmdRow(appRows[10], Tr("Quit SumatraPDF"), CmdExit);
    appRows[10].stroke = "cmd-q";
    defs[n].name = GStrL("SumatraPDF");
    defs[n].items = appRows;
    defs[n].n = kAppRows;
    n++;

    // AppKit lists the open windows after these
    constexpr int kWindowRows = 4;
    gp::MenuRow* windowRows = AllocArrayTemp<gp::MenuRow>(kWindowRows);
    windowRows[0].role = gp::MenuRole::Minimize;
    windowRows[1].role = gp::MenuRole::Zoom;
    windowRows[2].separator = true;
    windowRows[3].role = gp::MenuRole::BringAllToFront;
    gp::MenuDef windowDef = {};
    windowDef.name = GStrL("Window");
    windowDef.items = windowRows;
    windowDef.n = kWindowRows;
    bool windowPlaced = false;
    for (const MenuItemModel& it : win->menu->items) {
        if (!it.submenu) {
            continue;
        }
        if (!windowPlaced && MenuContainsCmd(it.submenu, CmdHelpOpenManual)) {
            defs[n++] = windowDef;
            windowPlaced = true;
        }
        int subN = it.submenu->items.len;
        gp::MenuRow* sub = subN > 0 ? AllocArrayTemp<gp::MenuRow>(subN) : nullptr;
        defs[n].name = ToGpui(ParseMenuAccelTextTemp(it.title).display);
        defs[n].items = sub;
        defs[n].n = sub ? FillMenuRows(sub, it.submenu) : 0;
        defs[n].disabled = it.disabled;
        n++;
    }
    if (!windowPlaced) {
        defs[n++] = windowDef;
    }
    // View has ng's own Fullscreen
    gp::AppSetOsFullScreenMenuItem(false);
    gp::AppSetMenus(gApp, defs, n);
}

bool AppShellNativeMenu() {
    return gp::AppHasMenuBar();
}

void AppShellMenuRebuilt(MainWindow* win) {
    gMenuDirty = true;
    AppShellSyncMenu(win);
}

void AppShellSyncMenu(MainWindow* win) {
    if (!gp::AppHasMenuBar() || !gApp || !WindowOwnsAppMenu(win)) {
        return;
    }
    // ShowMenubar hides a row of a Windows window. Here the menu is the
    // process menu bar; hiding it (the default once tabs are on) leaves none.
    // Fullscreen hides the bar on its own.
    if (!gMenuDirty && gMenuOwner == win && gMenuVis) {
        return;
    }
    gp::AppSetMenuBarVisible(true);
    if (win->menu) {
        InstallNativeMenu(win);
    }
    gMenuDirty = false;
    gMenuOwner = win;
    gMenuVis = true;
}

// the label with orig's '&' letter underlined
static gp::El* MenuCueLabel(gp::Ctx* cx, gp::Str label, const MenuAccelText& at, gp::Rgba fg) {
    auto* span = gp::ArenaNew<gp::TextSpan>(cx->a);
    span->lo = at.underlineOff;
    span->hi = at.underlineOff + at.underlineLen;
    span->color = fg;
    return gp::TextEl(cx->a, label)->Font(14)->Fg(fg)->Underlines(span, 1);
}

// ng: a gpui menu row takes a plain label, but draws `element` in its place
// when the row has one
static void SetMenuRowCue(gp::Ctx* cx, gpc::PopupMenu* menu, gp::Str label, const MenuAccelText& at, bool disabled) {
    if (at.underlineOff < 0 || menu->items.len == 0) {
        return;
    }
    const gp::Theme& th = gp::ThemeNow(cx->app);
    gp::Rgba fg = disabled ? th.mutedFg : th.foreground;
    menu->items[menu->items.len - 1].element = MenuCueLabel(cx, label, at, fg);
}

// one MenuModel level as a popup, for the menu bar and the caption's menu button
gpc::PopupMenu* AppShellMenuPopup(gp::Ctx* cx, MenuModel* model, Str id, bool cues) {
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
        MenuAccelText at = ParseMenuAccelTextTemp(it.title);
        gp::Str label = GpuiDup(cx->a, at.display);
        if (it.submenu) {
            TempStr subId = fmt("%s-%d", id, i);
            menu->Submenu(label, AppShellMenuPopup(cx, it.submenu, subId, cues));
            menu->Disabled(it.disabled);
        } else {
            menu->MenuWithAction(label, ActSumatraCmd(), (intptr_t)it.cmdId);
            // ng: always set, even when empty: a row without a hint asks the
            // keymap, which answers with some other command's shortcut (every
            // command is the one action, told apart by its argument)
            menu->Kbd(len(it.accel) > 0 ? GpuiDup(cx->a, it.accel) : GStrL(""));
            menu->Disabled(it.disabled);
            menu->Checked(it.checked);
        }
        if (cues) {
            SetMenuRowCue(cx, menu, label, at, it.disabled);
        }
    }
    return menu;
}

// A negative index is the caption button, otherwise it's a menu bar title.
static bool ToggleMainMenu(ShellView* self, gp::Ctx* cx, int idx) {
    if (idx >= 0) {
        auto* bar = self->menuBarState.Get(cx);
        bool open = bar && bar->selected != idx;
        gpc::AppMenuBarSelect(bar, cx, open ? idx : -1);
        return open;
    }
    auto* menu = self->captionMenu.Get(cx);
    if (!menu) {
        return false;
    }
    if (menu->open) {
        gp::PopupMenuDismiss(menu, cx);
        return false;
    }
    gp::PopupMenuOpen(menu, cx);
    return true;
}

void ShellView::OnMenuDown(ShellView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev, int64_t idx) {
    if (ev->button != gp::MouseButton::Left) {
        return;
    }
    self->pressedMenu = ToggleMainMenu(self, cx, (int)idx) ? (int)idx : kNoMenuPress;
    gp::WindowStopPropagation(cx);
}

void ShellView::OnMenuClick(ShellView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx) {
    // Mouse clicks already toggled on press.
    if (ev->keyboard) {
        ToggleMainMenu(self, cx, (int)idx);
    }
}

void ShellView::OnMenuUp(ShellView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev) {
    // Releasing on a title leaves its menu up for an ordinary second click.
    if (ev->button == gp::MouseButton::Left && self->pressedMenu != kNoMenuPress) {
        self->pressedMenu = kNoMenuPress;
        gp::Notify(cx);
    }
}

void ShellView::OnMenuUpOut(ShellView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev, int64_t idx) {
    if (self->pressedMenu != idx || ev->button != gp::MouseButton::Left) {
        return;
    }
    self->pressedMenu = kNoMenuPress;
    gp::Notify(cx);
    auto* root = (idx < 0 ? self->captionMenu : self->menuPopupState).Get(cx);
    if (!root || !root->open) {
        return;
    }
    // Hover already opened the submenus. The release can still be over
    // the parent, or outside the entire chain (#6809).
    gp::Point pt{ev->x, ev->y};
    gp::PopupMenuState* menu = nullptr;
    for (auto* m = root; m && m->open;) {
        if (m->bounds.Contains(pt)) {
            menu = m;
        }
        int sub = m->openSubmenu;
        if (sub < 0 || sub >= len(m->rows)) {
            break;
        }
        m = m->rows[sub].submenuState.Get(cx);
    }
    if (ev->canceled || !menu) {
        gp::PopupMenuDismiss(root, cx);
        return;
    }
    if (!menu->scrollBounds.Contains(pt)) {
        return;
    }
    for (int i = 0; i < len(menu->itemBounds) && i < len(menu->rows); i++) {
        auto& row = menu->rows[i];
        if (row.clickable && !row.submenu && menu->itemBounds[i].Contains(pt)) {
            gp::PopupMenuConfirm(menu, cx, i);
            return;
        }
    }
}

static void BindMenuTrigger(ShellView* self, gp::El* trigger, int idx) {
    auto view = ShellViewOf(self->win);
    trigger->OnMouseDown(gp::ListenTo(view, &ShellView::OnMenuDown, idx))
        ->OnClick(gp::ListenTo(view, &ShellView::OnMenuClick, idx))
        ->OnMouseUp(gp::ListenTo(view, &ShellView::OnMenuUp))
        ->OnMouseUpOut(gp::ListenTo(view, &ShellView::OnMenuUpOut, idx));
    // The popup follows its trigger. While tracking, the trigger handles
    // release outside the popup too, including a release on itself.
    if (self->pressedMenu != ShellView::kNoMenuPress && trigger->next) {
        trigger->next->OnMouseUpOut({});
    }
}

void AppShellBindMenuButton(MainWindow* win, gp::Ctx* cx, gp::El* button, gpc::PopupMenu* popup) {
    ShellView* self = ShellViewOf(win).Get(cx);
    self->captionMenu = popup->state;
    BindMenuTrigger(self, button, -1);
}

// orig: with tabs in the title bar the menu bar is a toolbar that darkmodelib
// draws, in its softer text color; the default theme doesn't go through it, nor
// does the native menu bar of a window without tabs
static gp::Rgba MenuBarTextColor(MainWindow* win, gp::Ctx* cx) {
    if (!win->tabsInTitlebar || IsCurrentThemeDefault()) {
        return gp::ThemeNow(cx->app).foreground;
    }
    return ToGpui(ThemeWindowDarkerTextColor());
}

// ng: AppMenuBar takes a plain title and builds its own text element (bar >
// one column per menu > the title box > the text), so the underline is put
// on that element after the fact; a title that is not where it is expected
// stays plain
static void UnderlineMenuBarTitle(gp::Ctx* cx, gp::El* bar, int barIdx, gp::Str label, const MenuAccelText& at,
                                  gp::Rgba col) {
    if (at.underlineOff < 0 || !bar) {
        return;
    }
    gp::El* wrap = bar->first;
    for (int i = 0; wrap && i < barIdx; i++) {
        wrap = wrap->next;
    }
    gp::El* box = wrap ? wrap->first : nullptr;
    gp::El* text = box ? box->first : nullptr;
    if (!text || text->kind != gp::ElKind::Text || text->text.s != label.s) {
        return;
    }
    auto* span = gp::ArenaNew<gp::TextSpan>(cx->a);
    span->lo = at.underlineOff;
    span->hi = at.underlineOff + at.underlineLen;
    span->color = col;
    text->Underlines(span, 1);
}

// ng: AppMenuBar's titles sit in a 1.5rem box; with a bigger UIFontSize the
// box grows with the menu bar (ScaleMenuItemFonts sizes the text)
static void SizeMenuBarTitles(gp::El* bar) {
    if (!bar || AppUiFontPx(kMenuBarFontPx) == kMenuBarFontPx) {
        return;
    }
    float boxDy = (float)(MenuBarDy() - 4);
    for (gp::El* wrap = bar->first; wrap; wrap = wrap->next) {
        if (gp::El* box = wrap->first) {
            box->H(boxDy);
        }
    }
}

static void ColorMenuBarTitles(gp::El* bar, gp::Rgba col) {
    for (gp::El* wrap = bar ? bar->first : nullptr; wrap; wrap = wrap->next) {
        gp::El* box = wrap->first;
        gp::El* text = box ? box->first : nullptr;
        if (text && text->kind == gp::ElKind::Text) {
            text->Fg(col);
        }
    }
}

static void ScaleTextUnder(gp::El* el, float k) {
    for (gp::El* c = el->first; c; c = c->next) {
        if (IsUIRtl() && c->kind == gp::ElKind::Text) {
            c->TextRight();
        }
        if (k != 1 && c->style.fontSize > 0) {
            c->style.fontSize = roundf(c->style.fontSize * k);
        }
        ScaleTextUnder(c, k);
    }
}

// ng: gpui draws the menu bar's titles and every popup menu row (the menus,
// the context menus, the toolbar's drop-downs) in 14-dip text. UIFontSize
// scales that text; a row has only a minimum height, so it grows to fit.
// A submenu hangs under its row and is scaled once, with it. The popup's
// width was measured for the 14-dip text, so it is scaled too; true when
// `el` holds a row.
static bool ScaleMenuItemFonts(gp::El* el, float k) {
    bool hasRow = false;
    for (gp::El* c = el->first; c; c = c->next) {
        if (c->accessibility.role == gp::AccessibilityRole::MenuItem) {
            ScaleTextUnder(c, k);
            hasRow = true;
        } else if (ScaleMenuItemFonts(c, k)) {
            hasRow = true;
            if (k != 1 && c->style.width > 0) {
                c->style.width = roundf(c->style.width * k);
            }
        }
    }
    return hasRow;
}

// ng: gpui's AppMenuBar has no Alt access keys, so the '&' in a label is
// matched here (orig lets win32 open the menu and underline the letter)
static bool MenuBarOnAltKey(ShellView* self, gp::Ctx* cx, u16 vk) {
    MainWindow* win = self->win;
    RebuildMenuIfDirty(win);
    // the macOS menu bar is the system's; it has no Alt access keys
    if (gp::AppHasMenuBar() || !win->menu) {
        return false;
    }
    if (vk < 'A' || vk > 'Z') {
        return false;
    }
    char key = (char)(vk - 'A' + 'a');
    int idx = -1;
    for (const MenuItemModel& it : win->menu->items) {
        if (!it.submenu) {
            continue;
        }
        idx++;
        if (MenuAccessKey(it.title) != key) {
            continue;
        }
        auto* st = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
        if (!st) {
            return false;
        }
        // temporarily show the menu bar if it has been hidden
        if (!win->isMenuBarVisible) {
            self->menuBarTemp = true;
        }
        gpc::AppMenuBarSelect(st, cx, idx);
        self->menuArmedIdx = -1;
        self->menuCues = true;
        return true;
    }
    return false;
}

static int MenuBarTitleCount(MainWindow* win) {
    int n = 0;
    for (const MenuItemModel& it : win->menu->items) {
        if (it.submenu) {
            n++;
        }
    }
    return n;
}

// orig's SC_KEYMENU without a character: the keyboard is in the menu bar, on
// its first title, with no menu open
static void MenuBarArm(ShellView* self, gp::Ctx* cx) {
    MainWindow* win = self->win;
    RebuildMenuIfDirty(win);
    if (gp::AppHasMenuBar() || !win->menu || MenuBarTitleCount(win) == 0) {
        return;
    }
    auto* st = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
    if (!st || st->selected >= 0) {
        return;
    }
    // temporarily show the menu bar if it has been hidden
    if (!win->isMenuBarVisible) {
        self->menuBarTemp = true;
    }
    self->menuArmedIdx = 0;
    self->menuCues = true;
}

// ng: what win32's menu loop does for a key while the bar has the keyboard
// and no popup is open; every key is the bar's until it lets go
static void MenuBarArmedOnKey(ShellView* self, gp::Ctx* cx, int vk) {
    MainWindow* win = self->win;
    auto* st = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
    int n = win->menu ? MenuBarTitleCount(win) : 0;
    if (!st || n == 0) {
        self->menuArmedIdx = -1;
        return;
    }
    switch (vk) {
        case VK_LEFT:
            self->menuArmedIdx = (self->menuArmedIdx + (IsUIRtl() ? 1 : n - 1)) % n;
            return;
        case VK_RIGHT:
            self->menuArmedIdx = (self->menuArmedIdx + (IsUIRtl() ? n - 1 : 1)) % n;
            return;
        case VK_DOWN:
        case VK_UP:
        case VK_RETURN: {
            int idx = self->menuArmedIdx;
            self->menuArmedIdx = -1;
            gpc::AppMenuBarSelect(st, cx, idx);
            return;
        }
        case VK_ESCAPE:
        case VK_MENU:
        case VK_F10:
            self->menuArmedIdx = -1;
            return;
    }
    if (vk >= 'A' && vk <= 'Z') {
        // opens the menu with that access key; win32 beeps when there is none
        MenuBarOnAltKey(self, cx, (u16)vk);
    }
}

// the title the keyboard is on looks like the open one
static void HighlightMenuBarTitle(gp::Ctx* cx, gp::El* bar, int barIdx) {
    gp::El* wrap = bar ? bar->first : nullptr;
    for (int i = 0; wrap && i < barIdx; i++) {
        wrap = wrap->next;
    }
    gp::El* box = wrap ? wrap->first : nullptr;
    if (box) {
        box->Bg(gp::ThemeNow(cx->app).tokens.secondary);
    }
}

struct MenuKeyCmd {
    MainWindow* win = nullptr;
    int cmdId = 0;
};

static void RunMenuKeyCmd(MenuKeyCmd* c) {
    if (IsMainWindowValidAndNotClosing(c->win)) {
        ExecuteCmd(c->win, c->cmdId);
        AppShellInvalidate(c->win);
    }
    delete c;
}

// ng: win32 runs the row whose access key is typed while a menu is open; a
// gpui popup has no access keys, so the open menu's rows are matched here.
// Only the menu hanging off the bar: a row inside an open submenu is not.
static bool MenuOnAccessKey(ShellView* self, gp::Ctx* cx, u16 vk) {
    MainWindow* win = self->win;
    if (gp::AppHasMenuBar()) {
        return false;
    }
    auto* st = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
    if (!win->menu || !st || st->selected < 0 || vk < 'A' || vk > 'Z') {
        return false;
    }
    gp::PopupMenuState* popupState = self->menuPopupIdx == st->selected ? self->menuPopupState.Get(cx) : nullptr;
    if (!popupState || popupState->openSubmenu >= 0) {
        return false;
    }
    char key = (char)(vk - 'A' + 'a');
    if (st->selected == MenuBarTitleCount(win)) {
        return MenuBarOnAltKey(self, cx, vk);
    }
    MenuModel* model = nullptr;
    int barIdx = -1;
    for (const MenuItemModel& it : win->menu->items) {
        if (it.submenu && ++barIdx == st->selected) {
            model = it.submenu;
            break;
        }
    }
    if (!model) {
        return false;
    }
    int row = -1;
    for (const MenuItemModel& it : model->items) {
        row++;
        if (it.separator || it.disabled || MenuAccessKey(it.title) != key) {
            continue;
        }
        if (it.submenu) {
            popupState->selected = row;
            popupState->openSubmenu = row;
            return true;
        }
        // the popup holds the keyboard until it is gone, so the command runs
        // after this frame
        gpc::AppMenuBarSelect(st, cx, -1);
        auto* c = new MenuKeyCmd{win, it.cmdId};
        uitask::Post(MkFunc0<MenuKeyCmd>(RunMenuKeyCmd, c), "MenuKeyCmd");
        return true;
    }
    return false;
}

static gp::El* BuildMenuBar(ShellView* self, gp::Ctx* cx, int maxDx) {
    MainWindow* win = self->win;
    auto* state = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
    if (state && state->selected >= 0) {
        RebuildMenuIfDirty(win);
    }
    struct BarTitle {
        gp::Str label;
        MenuAccelText at;
        const MenuItemModel* item;
        int dx;
    };
    // AppMenuBar uses 8 dips of padding on each side and a 2 dip gap.
    auto width = [&](gp::Str label) {
        return 18 + (int)ceilf(gp::MeasureText(&cx->win->paint, label, AppUiFontPx(kMenuBarFontPx), 0).w);
    };
    auto* titles = AllocArrayTemp<BarTitle>(len(win->menu->items));
    int nTitles = 0;
    int dx = -2;
    for (const MenuItemModel& it : win->menu->items) {
        if (it.submenu) {
            MenuAccelText at = ParseMenuAccelTextTemp(it.title);
            gp::Str label = GpuiDup(cx->a, at.display);
            titles[nTitles++] = {label, at, &it, width(label)};
            dx += titles[nTitles - 1].dx;
        }
    }
    gp::Str more = GStrL("\u2630");
    int visible = nTitles;
    if (dx > maxDx) {
        dx += width(more);
        while (visible && dx > maxDx) {
            dx -= titles[--visible].dx;
        }
    }
    int overflow = visible < nTitles ? visible : -1;
    // Close the old popup if resizing changed which titles fit under it.
    if (state && self->menuPopupIdx >= 0 && overflow != self->menuOverflow) {
        gpc::AppMenuBarSelect(state, cx, -1);
    }
    self->menuOverflow = overflow;
    if (self->menuPopupIdx >= 0) {
        gp::PopupMenuState* popupState = self->menuPopupState.Get(cx);
        bool wasDismissed = state && state->selected == self->menuPopupIdx && popupState && !popupState->open;
        if (!state || state->selected != self->menuPopupIdx || wasDismissed) {
            if (popupState) {
                popupState->open = false;
            }
            self->menuPopupState = {};
            self->menuPopupIdx = -1;
        }
        if (wasDismissed) {
            gpc::AppMenuBarSelect(state, cx, -1);
        }
    }

    // orig's menu is win32's: the access keys show from an Alt press until
    // the menu it opened is gone, or always if the system says so
    bool menuOpen = state && state->selected >= 0;
    if (!self->altDown && !menuOpen && self->menuArmedIdx < 0) {
        self->menuCues = false;
    }
    bool cues = self->menuCues || MenuCuesAlways();
    gpc::AppMenuBar* bar = gpc::AppMenuBar::New(cx, GStrL("sumatra-menubar"), self->menuBarState);
    int selected = state ? state->selected : -1;
    MenuModel remaining;
    for (int i = 0; i < nTitles; i++) {
        if (i >= visible) {
            VecAppend(remaining.items, *titles[i].item);
        }
        bool opening = selected == i || (selected == nTitles && i >= visible);
        MenuModel* sub = titles[i].item->submenu;
        if (opening && MenuContainsCmd(sub, CmdTtsMenuReadCurrentPage) && ReadAloudLoadVoices()) {
            RebuildReadAloudMenu(win, sub);
        }
    }
    // Keep the original menu indices for Alt+letter and arrow navigation.
    // The last entry is the list opened by clicking the overflow button.
    int count = nTitles + (overflow >= 0);
    for (int i = 0; i < count; i++) {
        bool isOpen = selected == i;
        MenuModel* model = i == nTitles ? &remaining : titles[i].item->submenu;
        gp::Str label = i >= visible ? more : titles[i].label;
        TempStr id = fmt("sumatra-menu-%d", i);
        gpc::PopupMenu* popup = AppShellMenuPopup(cx, model, id, cues);
        if (isOpen && self->menuPopupIdx < 0) {
            gp::PopupMenuState* popupState = popup->state.Get(cx);
            if (popupState) {
                // AppMenuBar controls visibility itself. Keep PopupMenu's open
                // state in sync so its normal confirm/outside dismissal works.
                popupState->open = true;
                popupState->selected = -1;
                popupState->openSubmenu = -1;
                self->menuPopupState = popup->state;
                self->menuPopupIdx = selected;
            }
        }
        bar->Menu(label, popup);
    }
    gp::El* el = bar->IntoEl();
    // All overflow menus share one position. Mount just the open title
    // there, or the list trigger when none of those titles is open.
    int trigger = selected >= visible ? selected : nTitles;
    gp::El* wrap = el->first;
    el->first = el->last = nullptr;
    for (int i = 0; wrap; i++) {
        gp::El* next = wrap->next;
        if (i < visible || i == trigger) {
            BindMenuTrigger(self, wrap->first, i);
            el->Child(wrap);
        }
        wrap = next;
    }
    SizeMenuBarTitles(el);
    gp::Rgba titleCol = MenuBarTextColor(win, cx);
    ColorMenuBarTitles(el, titleCol);
    for (int t = 0; cues && t < visible; t++) {
        UnderlineMenuBarTitle(cx, el, t, titles[t].label, titles[t].at, titleCol);
    }
    if (self->menuArmedIdx >= 0 && !menuOpen) {
        HighlightMenuBarTitle(cx, el, std::min(self->menuArmedIdx, visible));
    }
    return el;
}

// --- canvas -----------------------------------------------------------------

// ng: orig hands the browser control the canvas HWND when a CHM / markdown
// tab becomes current and hides it when it stops being current (Tabs.cpp).
// The frame that draws the canvas does it here, so a tab switch, a tab close
// and a window close are all covered. Returns the current tab's browser view.
static BrowserView* UpdateBrowserViews(MainWindow* win, bool overlayUp) {
    WindowTab* currTab = win->CurrentTab();
    BrowserView* curr = nullptr;
    for (WindowTab* tab : win->Tabs()) {
        BrowserDocController* bd = tab->AsBrowser();
        if (!bd) {
            continue;
        }
        // ng: the webview is an OS child window and covers whatever gpui draws
        // under it, so a palette or a dialog (which orig puts in a window of
        // its own, above the browser) hides it while it is up
        // Markdown is elements, which a dialog draws over
        bool hidden = overlayUp && bd->docView && !BrowserViewIsMarkdown(bd->docView);
        if (tab != currTab || hidden) {
            bd->RemoveParentWindow();
            continue;
        }
        bd->SetParentWindow(win, nullptr);
        curr = bd->docView;
    }
    return curr;
}

// the error page is built every frame; check the disk once per failed tab
static bool FailedTabFileExists(WindowTab* tab) {
    static WindowTab* lastTab = nullptr;
    static const char* lastPath = nullptr;
    static bool lastExists = false;
    if (tab != lastTab || tab->filePath.s != lastPath) {
        lastTab = tab;
        lastPath = tab->filePath.s;
        lastExists = file::Exists(tab->filePath);
    }
    return lastExists;
}

// a fixed-page document draws through DocCanvas, the Home tab through
// HomePage, a CHM or markdown document through the browser view
// the popup menus open in the frame (tab, toolbar and context menus, a menu
// bar drop-down), in frame client pixels. A popup not laid out yet asks for
// another frame.
static void PopupMenuRects(ShellView* self, gp::Ctx* cx, Vec<Rect>& out) {
    Vec<gp::Bounds> bounds;
    TrackedPopupBounds(cx, bounds);
    auto* mb = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
    if (mb && mb->selected >= 0 && self->menuPopupIdx >= 0) {
        AppendPopupMenuBounds(cx, self->menuPopupState.Get(cx), bounds);
    }
    float k = gp::WindowScaleFactor(cx->win);
    for (const gp::Bounds& b : bounds) {
        if (b.w <= 0 || b.h <= 0) {
            AppShellInvalidate(self->win);
            continue;
        }
        int x = (int)floorf(b.x * k);
        int y = (int)floorf(b.y * k);
        VecAppend(out, Rect(x, y, (int)ceilf((b.x + b.w) * k) - x, (int)ceilf((b.y + b.h) * k) - y));
    }
}

// orig's LoadErrorTextColor: a red that stays readable on both a light and a
// dark canvas background
static Color LoadErrorTextColor() {
    if (IsLightColor(ThemeMainWindowBackgroundColor())) {
        return MkRgb(0xc6, 0x28, 0x28);
    }
    return MkRgb(0xef, 0x9a, 0x9a);
}

// the load error's lines wrap inside the canvas rather than running off it
static float LoadErrorMaxDx(MainWindow* win) {
    int dx = win->canvasRc.dx - 2 * DpiScale(16);
    return dx > 0 ? (float)dx : (float)(1 << 20);
}

// orig's DrawLoadErrorLine: "Error loading <name>" with the file's name, not
// its path, in bold. The translation decides where the name sits, so split its
// format string around the %s; RTL gets one plain run, as in orig.
static gp::El* BuildLoadErrorLine(gp::Ctx* cx, MainWindow* win, Str path) {
    Str name = path::GetBaseNameTemp(path);
    gp::Rgba col = ToGpui(LoadErrorTextColor());
    float maxDx = LoadErrorMaxDx(win);
    Str tmpl = Tr("Error loading %s");
    int at = str::IndexOf(tmpl, StrL("%s"));
    if (at < 0 || IsUIRtl()) {
        TempStr msg = fmt(tmpl.s, name);
        return gp::TextEl(cx->a, GpuiDup(cx->a, msg))->Font(16)->Fg(col)->Wrap()->TextCenter()->MaxW(maxDx);
    }
    Str prefix = Str(tmpl.s, at);
    Str suffix = Str(tmpl.s + at + 2, tmpl.len - at - 2);
    gp::El* row = gp::Div(cx->a)->FlexRowDir(cx->app)->FlexWrap()->JustifyCenter()->MaxW(maxDx);
    if (len(prefix) > 0) {
        row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, prefix))->Font(16)->Fg(col)->Shrink0());
    }
    row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, name))->Font(16)->Bold()->Fg(col)->Wrap()->TextCenter()->MaxW(maxDx));
    if (len(suffix) > 0) {
        row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, suffix))->Font(16)->Fg(col)->Shrink0());
    }
    return row;
}

static gp::El* BuildCanvas(ShellView* self, gp::Ctx* cx, bool overlayUp) {
    MainWindow* win = self->win;
    const gp::Theme& th = gp::ThemeNow(cx->app);
    BrowserView* browser = UpdateBrowserViews(win, overlayUp);
    if (win->AsFixed()) {
        return DocCanvasBuild(win, cx);
    }
    if (win->IsCurrentTabAbout()) {
        return HomePageBuild(win, cx);
    }
    WindowTab* currTab = win->CurrentTab();
    if (currTab && currTab->IsFavoritesTab()) {
        return SidebarBuildFavTab(win, cx);
    }
    if (currTab && currTab->IsHexTab()) {
        return HexViewBuild(win, cx);
    }
    if (browser && BrowserViewIsMarkdown(browser)) {
        return gp::Div(cx->a)->FlexCol()->Flex1()->W(gp::kFill)->MinH(0)->Child(BrowserViewBuild(browser, cx));
    }
    if (browser && !overlayUp) {
        gp::El* box = gp::Div(cx->a)->Flex1()->W(gp::kFill)->Bg(ThemeGpuiCanvasBg());
        int clipTop = 0;
        if (win->captionOverlayShown && ShowCaption(win) && !gSettings->showCaption) {
            clipTop = std::max(0, CaptionDy(win, win->isMenuBarVisible, TabsAreVisible(win)) - win->canvasRc.y);
        }
        Vec<Rect> holes;
        PopupMenuRects(self, cx, holes);
        BrowserViewSetHoles(browser, holes);
        box->Child(BrowserViewBuild(browser, cx, clipTop));
        return box;
    }
    gp::El* canvas = gp::Div(cx->a)->FlexCol()->Flex1()->W(gp::kFill)->ItemsCenter()->JustifyCenter()->Gap(6)->Bg(
        ThemeGpuiCanvasBg());
    WindowTab* tab = win->CurrentTab();
    DocController* ctrl = tab ? tab->ctrl : nullptr;
    if (!ctrl) {
        if (tab && tab->loadState == WindowTab::LoadState::Error && len(tab->filePath) > 0) {
            canvas->Child(BuildLoadErrorLine(cx, win, tab->filePath));
            TempStr reason = CajErrorReasonTemp(tab->filePath);
            if (len(reason) > 0) {
                canvas->Child(gp::TextEl(cx->a, GpuiDup(cx->a, reason))
                                  ->Font(16)
                                  ->Fg(ToGpui(LoadErrorTextColor()))
                                  ->Wrap()
                                  ->TextCenter()
                                  ->MaxW(LoadErrorMaxDx(win)));
            }
            // looking at the bytes can tell why; not when the file is gone
            if (FailedTabFileExists(tab) && CanAccessDisk()) {
                canvas->Child(gp::TextEl(cx->a, GpuiDup(cx->a, Tr("Open in hex view")))
                                  ->Font(16)
                                  ->Fg(ToGpui(ThemeWindowLinkColor()))
                                  ->Underline()
                                  ->Cursor(gp::CursorKind::Pointer)
                                  ->PathClick(GStrL("load-error-hex"))
                                  ->OnClick(gp::ListenTo(ShellViewOf(win), &ShellView::OnOpenInHexView)));
            }
            return canvas;
        }
        // a lazy tab loading in the background, as orig's canvas says
        if (tab && tab->loadState == WindowTab::LoadState::Loading && len(tab->filePath) > 0) {
            TempStr msg = LoadingMessageTemp(tab);
            canvas->Child(gp::TextEl(cx->a, GpuiDup(cx->a, msg))->Font(16)->Fg(th.foreground));
            return canvas;
        }
        canvas->Child(gp::TextEl(cx->a, GStrL("SumatraPDF is a PDF reader"))->Font(16)->Fg(th.mutedFg));
        return canvas;
    }
    TempStr s = fmt("%s", tab->GetTabTitle());
    canvas->Child(gp::TextEl(cx->a, GpuiDup(cx->a, s))->Font(18)->Fg(th.foreground));
    s = fmt("Page %d of %d", ctrl->CurrentPageNo(), ctrl->PageCount());
    canvas->Child(gp::TextEl(cx->a, GpuiDup(cx->a, s))->Font(14)->Fg(th.mutedFg));
    return canvas;
}

static void BuildNotifications(MainWindow* win, gp::Ctx* cx, gp::El* parent);
static bool HasNotificationsFor(MainWindow* win);

// SidebarAutoHide (#5819): a shown sidebar floats over the canvas instead of
// taking a column. Not in presentation.
bool AppShellSidebarFloats(MainWindow* win) {
    if (!gSettings->sidebarAutoHide || win->InPresentation()) {
        return false;
    }
    return win->uiState.tocVisible || win->uiState.favVisible;
}

// a mouse move on the canvas, which is under the floating sidebar: one at the
// edge on the sidebar's side shows it, one past its column hides it (orig
// polls the cursor instead)
void AppShellSidebarCanvasMove(MainWindow* win, const gp::MouseMoveEvent* ev) {
    constexpr float kRevealDx = 8;
    if (!AppShellSidebarFloats(win)) {
        return;
    }
    bool onRight = AppShellSidebarOnRight();
    float fromEdge = onRight ? ev->el.Right() - ev->x : ev->x - ev->el.x;
    bool inColumn = fromEdge < (float)win->sidebarDx;
    if (!win->sidebarOverlayShown) {
        // a drag on the canvas (selection, pan) passing the edge doesn't show it
        if (ev->pressed || fromEdge >= kRevealDx) {
            return;
        }
        win->sidebarOverlayShown = true;
        win->sidebarOverlayByMouse = true;
    }
    if (inColumn == win->sidebarOverlayHovered) {
        return;
    }
    win->sidebarOverlayHovered = inColumn;
    AppShellInvalidate(win);
}

// orig's UpdateSidebarOverlay: shown while the mouse is over it, a context
// menu of it is up, or the keyboard put the focus in it
static void UpdateSidebarOverlayState(MainWindow* win, gp::Ctx* cx) {
    bool focusIn = SidebarHasFocus(win);
    if (!win->sidebarOverlayShown) {
        if (focusIn) {
            win->sidebarOverlayShown = true;
            win->sidebarOverlayByMouse = false;
        }
        return;
    }
    bool keep = win->sidebarOverlayHovered || SidebarMenuOpen(win, cx) || (focusIn && !win->sidebarOverlayByMouse);
    if (keep) {
        return;
    }
    win->sidebarOverlayShown = false;
    // keys must not go to a hidden tree
    if (focusIn) {
        gp::FocusHandleFocus(cx->win, win->shell->frameFocus);
    }
}

// the floating sidebar over the canvas column
static void AddSidebarOverlay(ShellView* self, gp::Ctx* cx, gp::El* canvasCol, gp::El* sidebar) {
    MainWindow* win = self->win;
    UpdateSidebarOverlayState(win, cx);
    if (!win->sidebarOverlayShown) {
        return;
    }
    const gp::Theme& th = gp::ThemeNow(cx->app);
    bool onRight = AppShellSidebarOnRight();
    gp::El* el = gp::Div(cx->a)->Absolute()->Top(0)->Bottom(0)->FlexCol()->W((float)win->sidebarDx)->Child(sidebar);
    el = onRight ? el->Right(0)->BorderL(1, th.border) : el->Left(0)->BorderR(1, th.border);
    canvasCol->Child(el);
}

constexpr int kPageInfoBarDy = 22;

static gp::El* BuildPageInfoBar(MainWindow* win, gp::Ctx* cx);

static int TabColumnDx(MainWindow* win, int frameDx, bool visible) {
    if (!visible || !UseVerticalTabs()) return 0;
    int room = frameDx - 2 * AppShellFrameBorder(win) - kSplitterDx - kMinDocCanvasDx;
    if ((win->uiState.tocVisible || win->uiState.favVisible) && !AppShellSidebarFloats(win))
        room -= win->sidebarDx + kSplitterDx;
    int maxDx = std::min(frameDx / 2, std::max(kVerticalTabsMinDx, room));
    return std::min(VerticalTabsWidth(), maxDx) + kSplitterDx;
}

// the sidebar, the splitter and the canvas; orig's RelayoutFrame puts the same
// three side by side with a SplitterCtrl between them
static gp::El* BuildBody(ShellView* self, gp::Ctx* cx, bool overlayUp) {
    MainWindow* win = self->win;
    gp::El* canvas =
        BuildCanvas(self, cx, overlayUp)->TrackFocus(win->shell->frameFocus)->FocusOnPress()->TabStop(false);
    // orig makes the notifications children of hwndCanvas, so they sit over the
    // canvas and not over the sidebar or the toolbar
    if (HasNotificationsFor(win)) {
        gp::El* box = gp::Div(cx->a)->FlexCol()->Flex1()->W(gp::kFill)->MinH(0)->Child(canvas);
        BuildNotifications(win, cx, box);
        canvas = box;
    }
    if (PageInfoBarOverlays(win)) {
        gp::El* box = gp::Div(cx->a)->FlexCol()->Flex1()->W(gp::kFill)->MinH(0)->Child(canvas);
        box->Child(gp::Div(cx->a)->Absolute()->Left(0)->Right(0)->Bottom(0)->Child(BuildPageInfoBar(win, cx)));
        canvas = box;
    }
    canvas = DocCanvasSplit(win, cx, canvas);
    gp::El* sidebar = SidebarBuild(win, cx);
    bool floats = sidebar && AppShellSidebarFloats(win);
    if (!floats) {
        win->sidebarOverlayShown = false;
    }
    gp::El* aiChat = BuildForDirection(AIChatPanelBuild, win, cx);
    // orig docks the folder picker's window beside the frame; here it is the
    // frame's last column
    gp::El* navFiles = NavFilesUIBuild(win, cx);
    int columnDx = TabColumnDx(win, win->frameRc.dx, TabsAreVisible(win));
    gp::El* find = FindInSidebar(win) ? FindWindowBuild(win, cx) : nullptr;
    if (!find && !sidebar && !aiChat && !navFiles && !columnDx) {
        return canvas;
    }
    const gp::Theme& th = gp::ThemeNow(cx->app);
    gp::El* row = gp::Div(cx->a)->FlexRow()->Flex1()->W(gp::kFill)->MinH(0);
    auto addColumn = [&] {
        auto* box = gp::Div(cx->a)->FlexRowDir(cx->app)->W((float)columnDx)->H(gp::kFill)->Shrink0();
        int width = columnDx - kSplitterDx;
        auto* tabs = TabsUIBuild(win, cx, TabBarDy() + 4, width);
        box->Child(gp::Div(cx->a)->W((float)width)->H(gp::kFill)->Shrink0()->Child(tabs));
        box->Child(gp::Div(cx->a)
                       ->W((float)kSplitterDx)
                       ->H(gp::kFill)
                       ->Shrink0()
                       ->Bg(th.border)
                       ->Cursor(gp::CursorKind::ColResize)
                       ->PathClick(GStrL("tab-column-splitter"))
                       ->OnDrag(GStrL("sumatra-tab-column"))
                       ->OnDragMove(gp::ListenTo(ShellViewOf(win), &ShellView::OnTabColumnResize))
                       ->OnMouseUp(gp::ListenTo(ShellViewOf(win), &ShellView::OnTabColumnResized))
                       ->OnMouseUpOut(gp::ListenTo(ShellViewOf(win), &ShellView::OnTabColumnResized)));
        row->Child(box);
    };
    if (columnDx && !IsUIRtl()) addColumn();
    // the AI chat is on the trailing side
    if (aiChat && IsUIRtl()) {
        row->Child(aiChat);
        aiChat = nullptr;
    }
    gp::El* sidebarBox = nullptr;
    gp::El* splitter = nullptr;
    if (sidebar && !floats) {
        sidebarBox = gp::Div(cx->a)->FlexCol()->W((float)win->sidebarDx)->H(gp::kFill)->Shrink0()->Child(sidebar);
        splitter = gp::Div(cx->a)
                       ->W((float)kSplitterDx)
                       ->H(gp::kFill)
                       ->Shrink0()
                       ->Bg(th.border)
                       ->Cursor(self->splitterRefused ? gp::CursorKind::NotAllowed : gp::CursorKind::ColResize)
                       ->PathClick(GStrL("sidebar-splitter"))
                       ->OnDrag(GStrL("sumatra-sidebar-splitter"))
                       ->OnDragMove(gp::ListenTo(ShellViewOf(win), &ShellView::OnSidebarResize))
                       ->OnMouseUp(gp::ListenTo(ShellViewOf(win), &ShellView::OnSidebarResized))
                       ->OnMouseUpOut(gp::ListenTo(ShellViewOf(win), &ShellView::OnSidebarResized));
        if (!AppShellSidebarOnRight()) {
            row->Child(sidebarBox);
            row->Child(splitter);
        }
    }
    if (find) {
        int dx = std::min(DpiScale(kFindSidebarDx), std::max(0, win->frameRc.dx - columnDx) / 2);
        row->Child(gp::Div(cx->a)->FlexCol()->W((float)dx)->H(gp::kFill)->Shrink0()->Border(1, th.border)->Child(find));
    }
    gp::El* canvasCol = gp::Div(cx->a)->FlexCol()->Flex1()->MinW(0)->H(gp::kFill)->Child(canvas);
    if (floats) {
        AddSidebarOverlay(self, cx, canvasCol, sidebar);
    }
    row->Child(canvasCol);
    if (sidebarBox && AppShellSidebarOnRight()) {
        row->Child(splitter);
        row->Child(sidebarBox);
    }
    if (aiChat) {
        row->Child(aiChat);
    }
    if (navFiles) {
        row->Child(navFiles);
    }
    if (columnDx && IsUIRtl()) addColumn();
    return row;
}

// --- notifications ----------------------------------------------------------

// ng: step 6 handed each notification to gpui's toast stack, which anchors to
// the window, draws its own card and is not in what PrintWindow() returns.
// Step 14a draws them the way orig does instead: a card in the corner of the
// canvas it belongs to, with orig's five NotifCorner anchors, its close box
// and the tip markup ([text](CmdFoo), **bold**, (Kbd/..)) as real spans.

// orig's NotificationWnd::BuildTree padding and kCloseLeftMargin - padding
constexpr int kNotifPadX = 12;
constexpr int kNotifPadY = 8;
// orig's kTopLeftMargin
constexpr int kNotifTopLeftMargin = 8;
constexpr int kNotifCloseGap = 4;
// orig's kProgressDy
constexpr int kNotifProgressDy = 5;
// orig's kPadding between stacked notifications
constexpr int kNotifStackGap = 6;
// orig's VirtCloseButton x (kColCloseXDef)
constexpr Color kNotifCloseCol = MkRgb(0xa0, 0xa0, 0xa0);
constexpr int kNotifCloseDx = 16;

static bool NotifShownNow(MainWindow* win, NotificationWnd* n);

static bool HasNotificationsFor(MainWindow* win) {
    for (NotificationWnd* n : GetNotifications()) {
        if (NotifShownNow(win, n)) {
            return true;
        }
    }
    return false;
}

static bool NotifShownNow(MainWindow* win, NotificationWnd* n) {
    if (n->win != win) {
        return false;
    }
    return !n->tab || IsCurrentTab(win, n->tab);
}

// orig's NotificationWnd::Layout limits the text to the parent's width, so the
// close box stays reachable even for a very long message (issue #2916)
static float NotifMaxTextDx(MainWindow* win) {
    int dx = win->canvasRc.dx - 2 * DpiScale(kNotifTopLeftMargin);
    // the card's padding and the close box after the text
    dx -= 2 * kNotifPadX + kNotifCloseGap + kNotifCloseDx;
    return dx > 0 ? (float)dx : (float)(1 << 20);
}

static gp::El* BuildNotifSpans(gp::Ctx* cx, NotificationWnd* n, Color colText, Color colLink) {
    const gp::Theme& th = gp::ThemeNow(cx->app);
    float maxDx = NotifMaxTextDx(n->win);
    gp::El* row = gp::Div(cx->a)->FlexRowDir(cx->app)->FlexWrap()->ItemsCenter()->MaxW(maxDx);
    // a line longer than that wraps, as orig's DT_WORDBREAK does, rather than
    // running off the canvas
    if (!n->spans) {
        row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, n->msg))->Font(14)->Fg(ToGpui(colText))->Wrap()->MaxW(maxDx));
        return row;
    }
    const Vec<TipSpan>& spans = *n->spans;
    // punctuation next to a link takes the direction of the message
    bool rtlMsg = false;
    for (const TipSpan& sp : spans) {
        rtlMsg = rtlMsg || (gp::LayoutIsRtl(cx->app) && HasRtlLetter(sp.text));
    }
    for (int i = 0; i < len(spans); i++) {
        const TipSpan& sp = spans[i];
        gp::El* el = gp::TextEl(cx->a, GpuiDup(cx->a, sp.text))->Font(14)->Fg(ToGpui(colText));
        if (rtlMsg && GuessTextDirection(sp.text) != TextDirection::Ltr) {
            el->TextDirection(gp::TextDir::Rtl)->TextRight();
        }
        switch (sp.kind) {
            case TipSpanKind::Text:
                break;
            case TipSpanKind::Bold:
                el->Bold();
                break;
            case TipSpanKind::Link:
                el->Fg(ToGpui(colLink))
                    ->Underline()
                    ->Cursor(gp::CursorKind::Pointer)
                    // orig's VirtRichText::OnGetTooltip: what the link does
                    ->Tip(GpuiDup(cx->a, LinkTooltipTemp(sp.target)))
                    ->PathClick(GpuiDup(cx->a, fmt("notif-%d-link-%d", (int)n->key, i)))
                    ->OnClick(gp::ListenTo(ShellViewOf(n->win), &ShellView::OnNotifLink,
                                           (intptr_t)(((u64)n->key << 16) | (u32)i)));
                break;
            case TipSpanKind::Kbd:
            case TipSpanKind::Code:
                el->Mono()->Font(13)->Bg(th.tokens.muted)->PadX(4)->Radius(3);
                break;
        }
        // a key or code chip stays whole: the row moves it to the next line
        bool isChip = sp.kind == TipSpanKind::Kbd || sp.kind == TipSpanKind::Code;
        if (isChip) {
            el->Shrink0();
        } else {
            el->Wrap()->MaxW(maxDx);
        }
        row->Child(el);
    }
    return row;
}

static gp::El* BuildNotifCard(gp::Ctx* cx, NotificationWnd* n) {
    // orig's NotificationWnd::Colors()
    Color colBg = n->warning ? ThemeNotificationsHighlightColor() : ThemeNotificationsBackgroundColor();
    Color colText = n->warning ? ThemeNotificationsHighlightTextColor() : ThemeNotificationsTextColor();
    Color colLink = n->warning ? ThemeNotificationsHighlightLinkColor() : ThemeWindowLinkColor();
    bool isBar = n->corner == NotifCorner::BottomBar;
    gp::El* card = gp::Div(cx->a)->FlexCol()->PadX((float)kNotifPadX)->PadY((float)kNotifPadY)->Bg(ToGpui(colBg));
    gp::El* row = gp::Div(cx->a)->FlexRowDir(cx->app)->ItemsCenter()->Gap((float)kNotifCloseGap);
    if (isBar) {
        card->W(gp::kFill);
        row->W(gp::kFill)->JustifyCenter();
    }
    row->Child(BuildNotifSpans(cx, n, colText, colLink));
    row->Child(gp::TextEl(cx->a, GStrL("\xc3\x97"))
                   ->Font(18)
                   ->Fg(ToGpui(kNotifCloseCol))
                   ->Cursor(gp::CursorKind::Pointer)
                   ->PathClick(GpuiDup(cx->a, fmt("notif-%d-close", (int)n->key)))
                   ->OnClick(gp::ListenTo(ShellViewOf(n->win), &ShellView::OnNotifClose, (intptr_t)n->key)));
    card->Child(row);
    // flat: a light track with the done part in the progress color over it
    if (n->progressPerc >= 0) {
        float frac = (float)std::clamp(n->progressPerc, 0, 100) / 100.f;
        gp::El* progress = gp::Div(cx->a)->FlexRowDir(cx->app)->W(gp::kFill)->H((float)kNotifProgressDy);
        progress->Bg(ToGpui(ThemeNotificationsProgressTrackColor(colBg)));
        progress->Child(gp::Div(cx->a)->WFrac(frac)->H(gp::kFill)->Bg(ToGpui(ThemeNotificationsProgressColor())));
        card->Gap((float)kNotifPadY)->Child(progress);
    }
    return card;
}

// one absolutely positioned stack per corner, as orig's RelayoutNotifications
// stacks them toward the opposite edge
// ng: the stacks are added to the canvas wrapper directly rather than into one
// full-size overlay, which would win every hit test over the canvas under it
static void BuildNotifications(MainWindow* win, gp::Ctx* cx, gp::El* parent) {
    gp::El* stacks[(int)NotifCorner::Count] = {};
    // the ones at the bottom sit above the page info bar when that is over the canvas
    float insetBottom = PageInfoBarOverlays(win) ? (float)kPageInfoBarDy : 0;
    for (NotificationWnd* n : GetNotifications()) {
        if (!NotifShownNow(win, n)) {
            continue;
        }
        int ci = (int)n->corner;
        if (!stacks[ci]) {
            bool atRight = n->corner == NotifCorner::TopRight || n->corner == NotifCorner::BottomRight;
            bool atBottom = n->corner != NotifCorner::TopLeft && n->corner != NotifCorner::TopRight;
            gp::El* st = gp::Div(cx->a)->FlexCol()->Gap((float)kNotifStackGap)->Absolute();
            if (n->corner == NotifCorner::BottomBar) {
                st->Left(0)->Right(0)->Bottom(insetBottom);
            } else {
                float mx = (float)DpiScale(n->xMargin);
                float my = (float)DpiScale(n->yMargin);
                // each card as wide as its own message, as orig sizes each window
                if (atRight != IsUIRtl()) {
                    st->Right(mx)->ItemsEnd();
                } else {
                    st->Left(mx)->ItemsStart();
                }
                if (atBottom) {
                    st->Bottom(insetBottom + my);
                } else {
                    st->Top(my);
                }
            }
            stacks[ci] = st;
        }
        stacks[ci]->Child(BuildNotifCard(cx, n));
    }
    for (gp::El* st : stacks) {
        if (st) {
            parent->Child(st);
        }
    }
}

void ShellView::OnNotifClose(ShellView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t keyIn) {
    NotificationWnd* n = GetNotificationByKey((u32)keyIn);
    if (n) {
        logf("NotificationClose: '%s'\n", n->msg);
        CloseNotification(n, NotifCloseReason::User);
    }
    gp::Notify(cx);
}

void ShellView::OnOpenInHexView(ShellView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    ExecuteCmd(self->win, CmdViewAsHex);
    gp::Notify(cx);
}

void ShellView::OnNotifLink(ShellView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t packed) {
    u32 key = (u32)((u64)packed >> 16);
    int spanIdx = (int)((u64)packed & 0xffff);
    NotificationWnd* n = GetNotificationByKey(key);
    if (!n || !n->spans || spanIdx < 0 || spanIdx >= len(*n->spans)) {
        return;
    }
    Str target = (*n->spans)[spanIdx].target;
    logf("NotificationLink: '%s'\n", target);
    if (str::StartsWith(target, StrL("http"))) {
        SumatraLaunchBrowser(target);
        return;
    }
    // orig's ExecuteTipLink: Cmd targets may include arguments (e.g.
    // "CmdFixDefaultApp .pdf"); those go through CreateCommandFromDefinition
    int cmdId = GetCommandIdByName(target);
    if (cmdId <= 0 && str::StartsWith(target, StrL("Cmd"))) {
        CustomCommand* cmd = CreateCommandFromDefinition(target);
        cmdId = cmd ? cmd->id : 0;
    }
    if (cmdId > 0) {
        ExecuteCmd(self->win, cmdId);
    }
    gp::Notify(cx);
}

// --- the view ---------------------------------------------------------------

// ng: orig gives a focused edit control its own accelerator table, so only the
// "safe" shortcuts reach the application while the user types. gpui resolves
// the key to our one action instead, and the key handler below (which runs
// first) decides whether the command may run. Leaving the action event
// propagating means gpui does not swallow the character either.
static bool gCmdSuppressed = false;

// After a Ctrl/Alt+key accelerator, ignore auto-repeat of that key until it is
// released. A slow CmdFindFirst (ASan) lets Windows queue a repeat KEYDOWN F
// after Ctrl is up; F is CmdToggleFullscreen and steals find/search focus.
static int gIgnoreRepeatKey = 0;
// the key of the Ctrl / Alt chord being dispatched; OnCmd makes it the above
static int gChordKey = 0;

// ng: a gpui Dialog takes the focus itself when it opens (its focus trap,
// "dialog-<layer>"), and runs only its own OnOk on Enter. That is no control of
// the dialog's: orig's default button answers Enter then
static bool IsDialogTrapFocused(gp::Window* win) {
    constexpr int kMaxDialogLayers = 4;
    for (int i = 0; i < kMaxDialogLayers; i++) {
        if (win->focusId == gp::HashClickId(ToGpui(fmt("dialog-%d", i)))) {
            return true;
        }
    }
    return false;
}

// the focused text field, if gpui drew it on the last frame
static bool FocusedTextFieldDrawn(gp::Window* gw) {
    if (!gw || !gw->input || !gw->input->focused || gw->focusId != gw->input->focus.id) {
        return false;
    }
    for (const gp::FocusRect& fr : gw->focusEls) {
        if (fr.id == gw->focusId) {
            return true;
        }
    }
    return false;
}

// gpui keeps a text field focused when it stops being drawn (for a virtual
// list that scrolls it away). ng has no such list: a field that goes away
// with its panel, tab or toolbar would swallow the document's keys (End, the
// arrows, typed letters). Before a key, a field that was drawn and no longer
// is gives the keyboard back to the document. One focused but not drawn yet
// (Ctrl+F, then typing before the next frame) keeps it.
static void DropFocusFromHiddenTextField(MainWindow* win) {
    gp::Window* gw = win ? win->gpuiWin : nullptr;
    if (!gw || !win->shell || !gw->input || !gw->input->focused) {
        return;
    }
    int id = gw->focusId;
    if (id == 0 || id != gw->input->focus.id || win->shell->textFieldDrawnId != id || FocusedTextFieldDrawn(gw)) {
        return;
    }
    win->shell->textFieldDrawnId = 0;
    AppShellFocusFrame(win);
}

static bool IsTextFieldFocused(gp::Ctx* cx) {
    return cx->win && cx->win->input && cx->win->input->focused;
}

// ng: true while the keyboard focus is inside a gpui key context `name`
// (gpui's own walk in WindowResolveKeyAction, which is not exported per name)
static bool IsFocusInKeyContext(gp::Window* win, gp::Str name) {
    if (!win || !win->focusId) {
        return false;
    }
    int ix = -1;
    for (int i = 0; i < win->focusEls.len; i++) {
        if (win->focusEls[i].id == win->focusId) {
            ix = win->focusEls[i].dispatchIx;
            break;
        }
    }
    uint32_t context = gp::KeyContextOf(name);
    for (int i = ix - 1; i >= 0 && i < win->dispatch.len; i--) {
        if (win->dispatch[i].subtreeEnd > ix && win->dispatch[i].context == context) {
            return true;
        }
    }
    return false;
}

// gpui delivers an OS file drop as one newline-separated path list.
void ShellView::OnExternalDrop(ShellView* self, gp::Ctx*, const gp::DropEvent* ev) {
    if (!self || !self->win || !ev) {
        return;
    }
    // an image dragged out of a canvas is a file too: letting it go over a
    // canvas must not open that file
    for (MainWindow* win : gWindows) {
        if (win->gpuiWin && win->gpuiWin->dragOut) {
            return;
        }
    }
    constexpr int kMaxDropped = 64;
    Str paths[kMaxDropped];
    int n = SplitDroppedPaths(FromGpui(ev->externalPaths), paths, kMaxDropped);
    if (n <= 0) {
        return;
    }
    AppShellAcceptDrop(self->win, ev->x, ev->y, paths, n, FileDropPhase::Drop);
}

// The text edit a command means when a text field has focus, or None.
static gp::InputAction EditActionOf(int cmdId) {
    switch (cmdId) {
        case CmdSelectAll:
            return gp::InputAction::SelectAll;
        case CmdCopySelection:
            return gp::InputAction::Copy;
        case CmdCutAnnotation:
            return gp::InputAction::Cut;
        case CmdPasteClipboardImage:
            return gp::InputAction::Paste;
        case CmdUndo:
            return gp::InputAction::Undo;
        case CmdRedo:
            return gp::InputAction::Redo;
    }
    return gp::InputAction::None;
}

// A menu bar row takes its shortcut before a text field sees it: ⌘A in the
// command palette must select the typed text, not the document.
static bool SendEditToInput(gp::App* app, gp::Window* gw, int cmdId) {
    gp::InputAction action = EditActionOf(cmdId);
    gp::InputState* input = gw ? gw->input : nullptr;
    if (action == gp::InputAction::None || !input || !input->focused) {
        return false;
    }
    gp::InputPerform(input, app, gw, action, false);
    return true;
}

// The main window a palette or tool window belongs to.
static MainWindow* OwnerMainWindow(gp::Window* gw) {
    for (; gw; gw = gw->opts.parent) {
        for (MainWindow* win : gWindows) {
            if (win && win->gpuiWin == gw) {
                return win;
            }
        }
    }
    return nullptr;
}

// A menu bar row chosen while a window without a shell (the command palette,
// a tool window) is in front: its text field takes the edit commands, the
// main window it belongs to the rest.
static void OnCmdOutsideShell(gp::Window* gw, gp::ActionEvent* ev) {
    // A main window's shell had the action first. One it passed on is a key a
    // focused text field types (ShellView::OnCmd): running it here too turned
    // pages while typing "n" into the find box (#6706)
    for (MainWindow* win : gWindows) {
        if (win && win->gpuiWin == gw) {
            ev->propagate = true;
            return;
        }
    }
    int cmdId = (int)ev->arg;
    if (SendEditToInput(gw->app, gw, cmdId)) {
        gp::AppInvalidate(gw);
        return;
    }
    MainWindow* win = OwnerMainWindow(gw);
    if (!win || !IsMainWindowValidAndNotClosing(win)) {
        ev->propagate = true;
        return;
    }
    ExecuteCmd(win, cmdId);
    AppShellInvalidate(win);
}

void ShellView::OnCmd(ShellView* self, gp::Ctx* cx, const gp::ActionEvent* ev) {
    int cmd = (int)ev->arg;
    if (ev->action == ActMarkupShortcut()) {
        cmd = ResolveMarkupShortcut(cmd, GetMarkupSelection(self->win));
    }
    if (gChordKey && !gCmdSuppressed && cmd) {
        gIgnoreRepeatKey = gChordKey;
    }
    gChordKey = 0;
    if (gCmdSuppressed || !cmd) {
        gCmdSuppressed = false;
        const_cast<gp::ActionEvent*>(ev)->propagate = true;
        return;
    }
    if (SendEditToInput(cx->app, cx->win, cmd)) {
        gp::Notify(cx);
        return;
    }
    ExecuteCmd(self->win, cmd);
    gp::Notify(cx);
}

void ShellView::OnTabColumnResize(ShellView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev) {
    auto* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) return;
    if (IsSettingEnforced(&gSettings->verticalTabsWidth)) return;
    self->resizingColumn = true;
    int x = (int)ev->event.x;
    if (IsUIRtl()) x = win->frameRc.dx - x;
    gSettings->verticalTabsWidth =
        limitValue(std::min(x - AppShellFrameBorder(win), win->frameRc.dx / 2), kVerticalTabsMinDx, kVerticalTabsMaxDx);
    gp::Notify(cx);
}

void ShellView::OnTabColumnResized(ShellView* self, gp::Ctx*, const gp::MouseUpEvent*) {
    if (!self->resizingColumn) return;
    self->resizingColumn = false;
    for (auto* win : gWindows) AppShellInvalidate(win);
    ScheduleSaveSettings();
}

// orig's OnSidebarSplitterMove: the sidebar ends where the cursor is, never
// narrower than kSidebarMinDx and never leaving less than kMinDocCanvasDx for
// the document
void ShellView::OnSidebarResize(ShellView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    // orig sets this while something else owns the pointer, so proximity does
    // not pop the overlay scrollbar out mid-drag
    gOverlayScrollbarSuppressThick = true;
    int border = AppShellFrameBorder(win);
    int sidebarDx = (AppShellSidebarOnRight() ? win->frameRc.dx - (int)ev->event.x : (int)ev->event.x) - border;
    int columnDx = TabColumnDx(win, win->frameRc.dx, TabsAreVisible(win));
    if (AppShellSidebarOnRight() == IsUIRtl()) sidebarDx -= columnDx;
    if (AppShellSidebarOnRight() != IsUIRtl()) {
        sidebarDx -= AIChatPanelDx(win); // it is between the sidebar and the edge
    }
    // note: without the min/max(..., curDx), the sidebar will be
    //       stuck at its width if it accidentally got too wide or too narrow
    int curDx = win->sidebarDx;
    int minDx = std::min(kSidebarMinDx, curDx);
    // allow wider than half window (long Favorites names)
    int maxDx = std::max(win->frameRc.dx - columnDx - kMinDocCanvasDx, curDx);
    // orig's splitter refuses the move and shows IDC_NO
    bool refused = sidebarDx < minDx || sidebarDx > maxDx;
    if (refused != self->splitterRefused) {
        self->splitterRefused = refused;
        gp::Notify(cx);
    }
    if (refused || sidebarDx == win->sidebarDx) {
        return;
    }
    win->sidebarDx = sidebarDx;
    gp::Notify(cx);
}

// The app icon in the caption, in window dips. Empty until it has been laid out.
bool AppShellSysMenuRect(MainWindow* win, Rect* out) {
    if (!out) {
        return false;
    }
    *out = {};
    if (!win || !win->shell || !win->gpuiWin) {
        return false;
    }
    auto* view = (ShellView*)gp::EntityGet(win->gpuiWin->app, win->shell->view.id);
    if (!view || view->sysMenuBtn.w < 1.f || view->sysMenuBtn.h < 1.f) {
        return false;
    }
    gp::Bounds b = view->sysMenuBtn;
    *out = Rect{(int)b.x, (int)b.y, (int)b.w, (int)b.h};
    return true;
}

void ShellView::OnSystemMenuDown(ShellView* self, gp::Ctx*, const gp::MouseDownEvent*) {
    self->sysMenuDragged = false;
}

// orig's caption: past the drag threshold the icon moves the window, and the
// release is not a click. OnDrag is what stops gpui turning that release into one.
void ShellView::OnSystemMenuDrag(ShellView* self, gp::Ctx*, const gp::DragMoveEvent* ev) {
    MainWindow* win = self->win;
    if (self->sysMenuDragged || !IsMainWindowValidAndNotClosing(win) || !win->gpuiWin) {
        return;
    }
    int x0 = (int)win->gpuiWin->pressedX;
    int y0 = (int)win->gpuiWin->pressedY;
    if (!IsDragDistance(x0, (int)ev->event.x, y0, (int)ev->event.y)) {
        return;
    }
    self->sysMenuDragged = true;
#if OS_WIN
    HWND hwnd = AppShellNativeHwnd(win);
    if (!hwnd) {
        return;
    }
    ReleaseCapture();
    PostMessageW(hwnd, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
#endif
}

// orig's HandleCaptionClick(CB_SYSTEM_MENU)
void ShellView::OnSystemMenu(ShellView* self, gp::Ctx*, const gp::ClickEvent*) {
    if (self->sysMenuDragged || !IsMainWindowValidAndNotClosing(self->win)) {
        return;
    }
    AppShellOpenSystemMenu(self->win, FromGpui(self->sysMenuBtn));
}

void ShellView::OnSidebarResized(ShellView* self, gp::Ctx* cx, const gp::MouseUpEvent*) {
    gOverlayScrollbarSuppressThick = false;
    self->splitterRefused = false;
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win) || win->sidebarDx == gSettings->sidebarDx) {
        return;
    }
    logf("OnSidebarResized: sidebarDx %d\n", win->sidebarDx);
    gSettings->sidebarDx = win->sidebarDx;
    ScheduleSaveSettings();
    gp::Notify(cx);
}

void ShellView::OnMouseDown(ShellView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev) {
    // a click can move the text under the Alt+T translation tip
    if (IsTranslateTipVisible()) {
        CloseTranslateTip();
    }
    // an Alt released while another window had the keyboard never told us
    self->altDown = ev->modifiers.alt;
    // a click ends the menu bar's keyboard mode, and the Alt that is down is
    // no longer alone
    self->menuKey = 0;
    // (a click on the bar itself opens a menu)
    bool onMenuBar =
        (self->win->isMenuBarVisible || self->menuBarTemp) && !gp::AppHasMenuBar() && ev->y < (float)MenuBarDy();
    if (self->menuArmedIdx >= 0 && !onMenuBar) {
        self->menuArmedIdx = -1;
        gp::Notify(cx);
    }
    // orig's WM_APPCOMMAND: the mouse's back / forward buttons, anywhere in
    // the frame. A Shortcut can rebind them ("Ctrl + XButton1").
    if (ev->button == gp::MouseButton::NavigateBack || ev->button == gp::MouseButton::NavigateForward) {
        if (IsMainWindowValidAndNotClosing(self->win)) {
            bool isBack = ev->button == gp::MouseButton::NavigateBack;
            const gp::Modifiers& m = ev->modifiers;
            int cmd = AcceleratorCmd(isBack ? VK_XBUTTON1 : VK_XBUTTON2, m.control, m.shift, m.alt, m.platform);
            cmd = ResolveMarkupShortcut(cmd, GetMarkupSelection(self->win));
            if (!cmd) {
                cmd = isBack ? CmdNavigateBack : CmdNavigateForward;
            }
            ExecuteCmd(self->win, cmd);
            gp::Notify(cx);
        }
        return;
    }
    NavFilesOnMouseDown(self->win, ev->x, ev->y);
    AnnotFilterOnMouseDown(self->win, ev->x, ev->y);
    if (!CommandPaletteOnMouseDown(self->win, ev->x, ev->y)) {
        return;
    }
    gp::WindowStopPropagation(cx);
    gp::Notify(cx);
}

void AppShellDefaultEsc(MainWindow* win) {
    if (CloseEpubPreview(win)) {
        return;
    }
    if (win->InBlankPresentation()) {
        win->ChangePresentationMode(WindowMode::Presentation);
        return;
    }
    if (IsFormFieldEditActive()) {
        CommitFormFieldEdit(false);
    } else if (ContentEditIsEditing(win)) {
        ContentEditFinishTextEdit(win, false, {});
    } else if (IsEditingFreeTextInPlace(win)) {
        EndFreeTextInPlaceEdit(false);
    } else if (IsEditingAnnotContents(win)) {
        EndAnnotContentsEdit(false);
    } else if (IsAnnotationTextPopupShown(win)) {
        Annotation* annot = AnnotationTextPopupAnnot(win);
        HideAnnotationTextPopup(win);
        CommentHoverDismissed(win, annot);
    } else if (AnnotFilterOnEscape(win)) {
        // the annotation list is closed now
    } else if (ToolbarOnEscape(win)) {
        // the page box gave the focus back
    } else if (DialogsOnEscape(win)) {
        // the topmost dialog is gone now
    } else if (win->IsCurrentTabAbout() && HomePageClearSelection(win)) {
        // Home's selected file group is cleared
    } else if (ReadingAutoScrollIsOn(win)) {
        // orig's PreTranslate: these two take Esc before the frame does
        ReadingAutoScrollStop(win);
    } else if (ReadingBarIsOn(win)) {
        ReadingBarHide(win);
    } else if (win->measurementToolbar) {
        // the first Esc drops the measurement being clicked, the next closes the tool
        if (!MeasurementCancel(win)) {
            CloseMeasurement(win);
        }
    } else if (IsFindEditFocused(win)) {
        // orig's FindBarWnd::OnKeyDown: Esc goes to the focused window
        HideFindBar(win);
    } else {
        // orig's FrameOnKeydown: the drag is cancelled and a selected
        // annotation leaves its edit mode (issue #5933), and the WM_CHAR
        // that follows still runs OnFrameKeyEsc
        CanvasCancelDrag(win);
        WindowTab* tabEsc = win->CurrentTab();
        if (tabEsc && tabEsc->selectedAnnotation) {
            SetSelectedAnnotation(tabEsc, nullptr);
        }
        if (StopKeyboardLinkFollowing(win)) {
            // the mode is off now
        } else if (StopSelectTextWithKeyboard(win)) {
            // so is the caret
        } else if (CancelAnnotationPlacement(win)) {
            // the placement mode is off now
        } else if (CancelPlacingSignature(win)) {
            // so is the signature rectangle
        } else if (IsFindUIVisible(win)) {
            HideFindBar(win);
        } else if (AbortFinding(win, true)) {
            // the search is stopped now
        } else if (DismissNotificationsOnEsc(win)) {
            // one group of tips is gone now
        } else if (win->showSelection) {
            // clear the user's text/rect selection (ClearSearchResult only clears
            // find-match highlights since issue #5737, so it can't do this anymore)
            DeleteOldSelectionInfo(win, true);
            ClearSearchResult(win); // repaints; also drops any find-match highlights
            ToolbarUpdateStateForWindow(win, false);
        } else if (win->IsFullScreenOrPresentation()) {
            // orig's OnFrameKeyEsc: Escape leaves the mode it put us in
            ToggleFullScreen(win, win->InPresentation());
#if OS_DARWIN
        } else if (AppShellExitNativeFullScreen(win)) {
            return;
#endif
        } else if (!win->pdfAnnotationsToolbarEnabled && gSettings->escToExit) {
            // Esc is the cancel key while the Edit PDF toolbar is up, so it
            // must not also quit (issue #6118)
            CloseWindowIfCan(win, true);
            return;
        }
    }
}

void ShellView::OnKeyDown(ShellView* self, gp::Ctx* cx, const gp::KeyEvent* ev) {
    CanvasSetKeyModifiers(ev->shift, ev->ctrl, ev->platform);
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    // gpui runs this listener before it looks the key up in the keymap, and
    // clearing propagate is what stops the command from also firing
    auto* mut = const_cast<gp::KeyEvent*>(ev);
    gChordKey = 0;
    if (ev->vk != 0) {
        AcceleratorsOnKeyDown(ev->vk);
    }
    if (gIgnoreRepeatKey && ev->vk == gIgnoreRepeatKey) {
        if (ev->held && !ev->ctrl && !ev->alt) {
            mut->propagate = false;
            return;
        }
        if (!ev->held) {
            gIgnoreRepeatKey = 0;
        }
    }
    bool isChordKey = (ev->ctrl || ev->alt || ev->platform) && ev->vk != 0 && ev->vk != VK_CONTROL &&
                      ev->vk != VK_MENU && ev->vk != VK_SHIFT;
    if (isChordKey) {
        gChordKey = ev->vk;
    }
    if (self->altDown != ev->alt) {
        // the menus show their access keys from here on
        self->altDown = ev->alt;
        self->menuCues = self->menuCues || ev->alt;
        if (ev->alt) {
            DlgAccelOnAlt();
        }
        gp::Notify(cx);
    }
    // the keyboard is in the menu bar: every key is the bar's
    if (self->menuArmedIdx >= 0) {
        self->menuKey = 0;
        if (ev->vk != 0) {
            MenuBarArmedOnKey(self, cx, ev->vk);
        }
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    bool isMenuKey = !ev->ctrl && !ev->shift && (ev->vk == VK_MENU || (ev->vk == VK_F10 && !ev->alt));
    if (isMenuKey) {
        if (!ev->held) {
            self->menuKey = ev->vk;
        }
    } else if (ev->vk != 0) {
        self->menuKey = 0;
    }
    // a key closes the Alt+T translation tip; Esc does nothing else
    if (ev->vk != 0 && TranslateTipOnKey((int)ev->vk, ev->ctrl || ev->platform)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    DropFocusFromHiddenTextField(win);
    bool editFocused = IsTextFieldFocused(cx);
    gCmdSuppressed = editFocused && SafeAcceleratorCmd((u16)ev->vk, ev->ctrl, ev->shift, ev->alt, ev->platform,
                                                       GetMarkupSelection(win)) == 0;
    // orig's dialogs are windows of their own with no accelerator table, so
    // no shortcut reaches the document while one is up. Properties keeps the
    // edit table only in its own window: Home and End on the frame still
    // navigate while it stays open (issue #5971). A focused field in the
    // frame already suppressed the unsafe keys above.
    DialogAccels dlgAccels = DialogsAccelTable(win);
    if (dlgAccels == DialogAccels::None) {
        gCmdSuppressed = true;
    }
    // a win32 menu runs a modal loop that takes every key while it is open;
    // an open gpui popup has the focus, so its keys (Esc, arrows, Enter) are
    // left to it instead of also closing a dialog or moving a list under it
    if (IsFocusInKeyContext(cx->win, GStrL("PopupMenu"))) {
        // win32: Alt or F10 leaves an open menu
        if (isMenuKey) {
            self->menuKey = 0;
            auto* st = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
            if (st && st->selected >= 0) {
                gpc::AppMenuBarSelect(st, cx, -1);
                mut->propagate = false;
                gp::Notify(cx);
            }
            return;
        }
        if (!ev->alt && !ev->ctrl && MenuOnAccessKey(self, cx, (u16)ev->vk)) {
            mut->propagate = false;
            gp::Notify(cx);
        }
        return;
    }
    // a menu whose focus has not landed yet, or a dialog's open drop-down:
    // Escape closes it, and nothing under it runs
    if (IsTrackedPopupOpen(cx)) {
        if (ev->vk == VK_ESCAPE) {
            DismissTrackedPopup(cx);
            mut->propagate = false;
            gp::Notify(cx);
        }
        return;
    }
    // the palette is a window of its own in orig and owns the keyboard while
    // it is up; here the shell hands it the keys it answers first
    int paletteVk = ev->vk;
#if OS_DARWIN
    // Cmd+Backspace is the palette's Delete: close tab, forget, restore default
    if (paletteVk == VK_BACK && ev->platform) {
        paletteVk = VK_DELETE;
    }
#endif
    if (CommandPaletteOnKeyDown(win, paletteVk, ev->ctrl, ev->shift)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // the hotkey dialog turns every key into the combination it captures
    if (SetScreenshotHotkeyOnKey(win, (int)ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (self->dialogUp && DialogsOnKeyDown(win, (int)ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig's dialogs are modal: a letter that is a dialog's access key goes to
    // the dialog, with Alt or (outside a text field) without
    if (!ev->shift && DlgAccelOnKey(cx, (int)ev->vk, ev->alt, ev->ctrl, editFocused)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // the Merge PDF dialog's page grid: arrows, Delete, Ctrl + A
    if (!editFocused && PdfToolDialogOnKeyDown(win, (int)ev->vk, ev->ctrl || ev->platform, ev->shift)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // the folder picker eats the keys it drives while it has the keyboard
    // (orig gives it its own top-level window, which takes the focus)
    NavKeyResult navRes = NavFilesOnKeyDown(win, ev->vk, ev->ctrl, ev->alt);
    if (navRes == NavKeyResult::Handled) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (navRes == NavKeyResult::Typed) {
        // its filter box has the focus now: the character goes there and the
        // key must not also run a command
        gCmdSuppressed =
            SafeAcceleratorCmd((u16)ev->vk, ev->ctrl, ev->shift, ev->alt, ev->platform, GetMarkupSelection(win)) == 0;
        gp::Notify(cx);
        return;
    }
    // so does the annotation list, another window of its own in orig
    if (AnnotFilterOnKeyDown(win, ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig's WM_APPCOMMAND for the browser keys. ng: win32 makes that message
    // in DefWindowProc from the key-down, which gpui does not pass on, so the
    // keys are answered here (the message itself, as a mouse driver or a
    // remote control sends it, is answered in NativeWindow.cpp)
    if (!self->overlayUp && !ev->ctrl && !ev->alt) {
        int appCmd = 0;
        switch (ev->vk) {
            case 0xA6: // VK_BROWSER_BACK
                appCmd = CmdNavigateBack;
                break;
            case 0xA7: // VK_BROWSER_FORWARD
                appCmd = CmdNavigateForward;
                break;
            case 0xA8: // VK_BROWSER_REFRESH
                appCmd = CmdReloadDocument;
                break;
            case 0xAA: // VK_BROWSER_SEARCH
                appCmd = CmdFindFirst;
                break;
            case 0xAB: // VK_BROWSER_FAVORITES
                appCmd = CmdToggleBookmarks;
                break;
        }
        if (appCmd) {
            ExecuteCmd(win, appCmd);
            mut->propagate = false;
            gp::Notify(cx);
            return;
        }
    }
    // orig's WM_CONTEXTMENU from the keyboard (the Apps key, Shift + F10): the
    // frame forwards it to the canvas, which opens its menu at the cursor
    bool isCtxMenuKey = ev->vk == VK_APPS || (ev->vk == VK_F10 && ev->shift && !ev->ctrl && !ev->alt);
    if (ev->vk == VK_APPS && !editFocused && PdfToolDialogContextMenuFromKey(win, cx)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (isCtxMenuKey && !editFocused && !self->overlayUp) {
        if (SidebarContextMenuFromKey(win, cx)) {
            // the focused tree showed its own
        } else if (win->AsFixed()) {
            DocCanvasContextMenuFromKey(win, cx);
        } else if (win->IsCurrentTabAbout()) {
            HomePageContextMenuFromKey(win, cx);
        }
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig's AdvanceFocus, from FrameOnChar, TocTreeKeyDown2 and
    // OnLocationEditChar: Tab in the frame, a sidebar tree or the page / chapter
    // box cycles between them. Elsewhere (a dialog, the find bar) Tab is gpui's
    // A Tab in Shortcuts wins, as in orig, where accelerators come before
    // FrameOnChar: the key goes on to the keymap.
    if (ev->vk == VK_TAB && !ev->ctrl && !ev->alt && !self->overlayUp &&
        AcceleratorCmd(VK_TAB, false, ev->shift, false) == 0) {
        bool inTabOrder = AppShellIsFrameFocused(win) || IsToolbarPageBoxFocused(win) ||
                          SidebarPanelHasFocus(win, SidebarSlot::Top) ||
                          SidebarPanelHasFocus(win, SidebarSlot::Middle) ||
                          SidebarPanelHasFocus(win, SidebarSlot::Bottom);
        if (inTabOrder) {
            AdvanceFocus(win, ev->shift);
            mut->propagate = false;
            gp::Notify(cx);
            return;
        }
    }
    if (SidebarOnKeyDown(win, ev->vk, ev->ctrl || ev->platform, ev->shift, ev->alt, ev->held)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (ev->alt && !ev->ctrl && !ev->shift && MenuBarOnAltKey(self, cx, (u16)ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (!ev->alt && !ev->ctrl && MenuOnAccessKey(self, cx, (u16)ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // the image editor nudges the crop / resize edge with the arrow keys
    if ((ev->vk == VK_LEFT || ev->vk == VK_RIGHT || ev->vk == VK_UP || ev->vk == VK_DOWN) &&
        ImageEditOnArrowKey(win, (int)ev->vk, ev->shift)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // Arrows, Home/End and PageUp/PageDown normally accelerate to scroll /
    // go-to-page commands. While the keyboard selection caret is up they move
    // the caret instead (issues #4684, #4116); orig returns from its
    // PreTranslate before auto-scroll, the reading bar and the nudge see them
    bool isCaretKey = ev->vk == VK_LEFT || ev->vk == VK_RIGHT || ev->vk == VK_UP || ev->vk == VK_DOWN ||
                      ev->vk == VK_HOME || ev->vk == VK_END || ev->vk == VK_PRIOR || ev->vk == VK_NEXT;
    if (!editFocused && !ev->alt && isCaretKey && SelectTextWithKeyboardActive(win) &&
        SelectTextWithKeyboardOnKeyDown(win, ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // Edit Page Content: Delete, arrows, Enter, F2 and Esc go to the mode, not
    // to the shortcuts (orig's MaybeTranslateAccelerator)
    if (!editFocused && ContentEditWantsKey(win, (int)ev->vk, ev->ctrl, ev->alt) &&
        ContentEditOnKey(win, (int)ev->vk, ev->shift)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (!editFocused && !ev->ctrl && !ev->alt && NudgeSelectedAnnotation(win, (int)ev->vk, ev->shift)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // a placement mode and the contents editor own the keys they answer
    if (!ev->alt && AnnotationPlacementOnKeyDown(win, (int)ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (!ev->ctrl && !ev->alt && !ev->shift && IsFormFieldEditActive() && FormFieldEditOnKeyDown((int)ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (ev->vk == VK_TAB && IsFormFieldEditActive() && FormFieldEditOnTab(ev->shift)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (ExplorerQuickLookOnKeyDown(win, (int)ev->vk, ev->ctrl || ev->shift || ev->alt)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (!editFocused && !self->dialogUp && !self->overlayUp && !ev->ctrl && !ev->alt && !ev->shift && !ev->platform &&
        SlideshowOnKey(win, (int)ev->vk, ev->held)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig's FrameOnKeydown / FrameOnChar: a black or white presentation screen
    // swallows a key that is not an accelerator and goes back to the slide
    if (win->InBlankPresentation()) {
        if (SafeAcceleratorCmd((u16)ev->vk, ev->ctrl, ev->shift, ev->alt, ev->platform, GetMarkupSelection(win)) == 0) {
            if (ev->vk == VK_ESCAPE || (ev->vk == 0 && ev->ch != 0)) {
                win->ChangePresentationMode(WindowMode::Presentation);
            }
            mut->propagate = false;
            gp::Notify(cx);
            return;
        }
    }
    // Dialogs suppress frame commands. Also keep the usual Esc behavior
    // for an unbound modified Escape (e.g. Shift + Esc).
    if (ev->vk == VK_ESCAPE && (gCmdSuppressed || SafeAcceleratorCmd(VK_ESCAPE, ev->ctrl, ev->shift, ev->alt,
                                                                     ev->platform, GetMarkupSelection(win)) == 0)) {
        mut->propagate = false;
        AppShellDefaultEsc(win);
        gp::Notify(cx);
        return;
    }
    // orig's dialogs let Up / Down drive their list even while the search box
    // has the focus, and Enter runs the default button
    if (ev->vk == VK_UP || ev->vk == VK_DOWN) {
        if (DialogsOnArrowKey(win, ev->vk == VK_UP ? -1 : 1, editFocused)) {
            mut->propagate = false;
            gp::Notify(cx);
            return;
        }
    }
    if (editFocused) {
        return;
    }
    if (ev->vk == VK_RETURN && DialogsOnEnter(win)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig's ActivateOnEnter: Enter clicks the focused button (gpui does that
    // for a focused control of its own), or the dialog's default button
    bool noCtrlFocused = cx->win->focusId <= 0 || IsDialogTrapFocused(cx->win);
    if (ev->vk == VK_RETURN && !ev->ctrl && !ev->alt && self->dialogUp && noCtrlFocused &&
        DlgDefaultOnEnter(cx, false)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig runs these two in its PreTranslate, before the accelerators
    if (ReadingAutoScrollOnKey(win, ev->vk, ev->ctrl, ev->shift, ev->alt) ||
        ReadingBarOnKey(win, ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // a CHM / markdown / HTML page scrolls; for a web view, Windows does this
    // in its WndProc
    BrowserDocController* browser = win->AsBrowser();
    bool scrollHere = !OS_WIN || (browser && BrowserViewIsMarkdown(browser->docView));
    bool noMods = !ev->ctrl && !ev->shift && !ev->alt && !ev->platform;
    if (scrollHere && noMods && !editFocused && !self->overlayUp && ScrollBrowserDocKey(win, (int)ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig routes the arrow keys, Enter and Del on the start page to the file
    // list instead of scrolling (issue #1136)
    // only without modifiers: Shift + Up, Alt + Left &c stay accelerators.
    // Ctrl + Enter is no accelerator and reaches orig's canvas as a key
    bool homeKey = !ev->shift && !ev->alt && (!ev->ctrl || ev->vk == VK_RETURN);
    if (homeKey && win->IsCurrentTabAbout() && HomePageOnKeyDown(win, ev->vk, ev->ctrl)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    bool plainKey = !ev->shift && !ev->alt && !ev->ctrl;
    if (plainKey && HexViewOnKeyDown(win, ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (SelectTextWithKeyboardOnKeyDown(win, ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig's FrameOnKeydown: Shift + arrows extend a text selection, numpad
    // * and / rotate, Delete removes the selected annotation. Not while a
    // dialog or the palette is up.
    bool frameKeys = !self->overlayUp && DialogsAccelTable(win) == DialogAccels::All;
#if OS_DARWIN
    // macOS Delete is Backspace. A contents editor returned above.
    if (frameKeys && ev->vk == VK_BACK && !ev->ctrl && !ev->shift && !ev->alt && !ev->platform) {
        if (FrameOnKeydown(win, VK_DELETE, false, false, false)) {
            mut->propagate = false;
            gp::Notify(cx);
            return;
        }
    }
#endif
    if (frameKeys && FrameOnKeydown(win, (int)ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // Leave custom Alt+digit shortcuts to the keymap.
    if (ev->alt && !ev->ctrl && !ev->platform && AcceleratorCmd((u16)ev->vk, false, ev->shift, true) == 0 &&
        TabsOnAltDigit(win, (int)ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (ev->ctrl || ev->alt || ev->platform) {
        return;
    }
#if !OS_WIN
    // Windows takes the character from WM_CHAR instead, so a real key and the
    // WM_CHAR that follows it do not both toggle visual mode.
    if (SelectTextWithKeyboardActive(win) && SelectTextWithKeyboardOnChar(win, ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
#endif
    // only unmodified letters type a hint: Shift + F still toggles the mode off
    if (!ev->shift && KeyboardLinkFollowingCapturesKey(win, ev->vk) && KeyboardLinkFollowingOnChar(win, ev->vk)) {
        mut->propagate = false;
        gp::Notify(cx);
        return;
    }
    // orig's FrameOnChar: + - / b. gpui hands the typed character on in a
    // key event of its own, without a virtual key
    if (ev->vk == 0 && ev->ch != 0) {
        // orig's TranslateAccelerator on WM_CHAR: '.', the palette prefixes
        bool asciiAccels = frameKeys && !IsTextFieldFocused(cx) && !IsKeypadMultiplyChar(ev->ch);
        int cmd = asciiAccels ? AsciiAcceleratorCmd(ev->ch, GetMarkupSelection(win)) : 0;
        if (cmd != 0) {
            ExecuteCmd(win, cmd);
            mut->propagate = false;
            gp::Notify(cx);
            return;
        }
        if (SidebarOnChar(win, ev->ch) || (frameKeys && TypePageNumber(win, ev->ch)) ||
            FrameOnChar(win, ev->ch, ev->shift)) {
            mut->propagate = false;
            gp::Notify(cx);
        }
    }
}

// ng: a gpui text field takes Enter before the shell's key listener runs.
// orig's ActivateOnEnter clicks the default button from an edit too, so the
// dialogs whose fields have no Enter handler of their own get it here
void ShellView::OnCaptureKey(ShellView* self, gp::Ctx* cx, const gp::KeyEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    // orig's FindWindowWnd::OnKeyDown: the floating find window walks its
    // results with F3 and with the keys it borrows from the search edit
    if (!self->dialogUp && FindWindowOnKeyDown(win, ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        const_cast<gp::KeyEvent*>(ev)->propagate = false;
        gp::Notify(cx);
        return;
    }
    if (!self->dialogUp) {
        return;
    }
    if (ev->vk != VK_RETURN || ev->ctrl || ev->alt || ev->shift || !IsTextFieldFocused(cx)) {
        return;
    }
    if (gp::InputIsMultiLine(cx->win->input) || IsTrackedPopupOpen(cx)) {
        return;
    }
    if (DlgDefaultOnEnter(cx, true)) {
        const_cast<gp::KeyEvent*>(ev)->propagate = false;
        gp::Notify(cx);
    }
}

// ng: orig's smart tab switcher is a popup window that watches for the Ctrl
// key going up in its PreTranslate; here the shell's root element does
void ShellView::OnKeyUp(ShellView* self, gp::Ctx* cx, const gp::KeyEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (gIgnoreRepeatKey && ev->vk == gIgnoreRepeatKey) {
        gIgnoreRepeatKey = 0;
    }
    bool altDown = ev->alt && ev->vk != VK_MENU;
    if (self->altDown != altDown) {
        self->altDown = altDown;
        gp::Notify(cx);
    }
    if (self->menuKey && ev->vk == self->menuKey) {
        self->menuKey = 0;
        // a dialog, the palette or a popup has the keyboard: no menu
        if (!self->overlayUp && !IsTrackedPopupOpen(cx)) {
            MenuBarArm(self, cx);
            gp::Notify(cx);
        }
    }
    if (CommandPaletteOnKeyUp(win, ev->vk)) {
        gp::Notify(cx);
    }
    // releasing Shift finishes a keyboard selection; the highlighter turns it
    // into a highlight the way a mouse-up does
    SelectTextWithKeyboardOnKeyUp(win, (int)ev->vk);
    // ng: Windows sends no key-down for PrtSc, only the key-up; orig's hotkey
    // dialog sees it through a low-level keyboard hook
    if (ev->vk == VK_SNAPSHOT && SetScreenshotHotkeyOnKey(win, VK_SNAPSHOT, ev->ctrl, ev->shift, ev->alt)) {
        gp::Notify(cx);
    }
}

// Document geometry is in DIPs. Rasterize tiles at the framebuffer scale.
static void ApplyRenderScale(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    float scale = gp::WindowScaleFactor(win->gpuiWin);
    if (!(scale > 0)) {
        scale = 1;
    }
    dm->renderScale = scale;
}

// A page that is still painting, a drag-scroll and a running reading
// auto-scroll need a frame cadence. Everything else the
// tick drives (notification expiry, hover delays, caption reveal) is fine
// at 100 ms, and that is what an idle window was spending its wakes on.
static constexpr int kShellTickFastMs = 16;
static constexpr int kShellTickIdleMs = 100;

static bool ShellTickIsHot(MainWindow* win) {
    MouseAction ma = win->mouseAction;
    if (ma == MouseAction::Scrolling || ma == MouseAction::Selecting || ma == MouseAction::SelectingText) {
        return true;
    }
    if (win->repaintPending || LaserTrailWantsTick(win)) {
        return true;
    }
    WindowTab* tab = win->CurrentTab();
    return tab && tab->autoScroll.on && !tab->autoScroll.IsStopped();
}

static void ShellApplyTickPace(ShellView* self, gp::Window* gw, int ms) {
    if (!self || !gw || ms <= 0) {
        return;
    }
    if (self->tickTimer && self->tickMs == ms) {
        return;
    }
    if (self->tickTimer) {
        gp::WindowCancelTimer(gw, self->tickTimer);
        self->tickTimer = 0;
    }
    self->tickMs = ms;
    self->tickTimer = gp::WindowSetInterval(gw, ms, gp::ListenTo(ShellViewOf(self->win), &ShellView::OnTick));
}

// how long commands must pause before the menu is rebuilt
constexpr int kMenuRebuildDelayMs = 150;

// (re)starts the countdown: a burst of commands rebuilds once, after it ends
void AppShellScheduleMenuRebuild(MainWindow* win) {
    ShellView* self = nullptr;
    if (win && win->gpuiWin && win->shell) {
        self = (ShellView*)gp::EntityGet(win->gpuiWin->app, win->shell->view.id);
    }
    if (!self) {
        RebuildMenuIfDirty(win);
        return;
    }
    if (self->menuRebuildTimer) {
        gp::WindowCancelTimer(win->gpuiWin, self->menuRebuildTimer);
    }
    gp::Listener l = gp::ListenTo(ShellViewOf(win), &ShellView::OnMenuRebuildDue);
    self->menuRebuildTimer = gp::WindowSetTimeout(win->gpuiWin, kMenuRebuildDelayMs, l);
}

void ShellView::OnMenuRebuildDue(ShellView* self, gp::Ctx*, const gp::TickEvent*) {
    self->menuRebuildTimer = 0;
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win) || !win->menuDirty) {
        return;
    }
    RebuildMenuBar(win);
    AppShellInvalidate(win);
}

void ShellView::OnRevealCheck(ShellView* self, gp::Ctx*, const gp::TickEvent*) {
    if (IsMainWindowValidAndNotClosing(self->win)) {
        MaybeRevealStartupWindow(self->win);
    }
}

// after a paint: the window a minimize waited for is on screen now, or the
// next paint orders it front
void ShellView::OnMinimizeCheck(ShellView* self, gp::Ctx*, const gp::TickEvent*) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win) || !win->shell || !win->shell->minimizeWhenShown) {
        return;
    }
    if (!gp::WindowIsVisible(win->gpuiWin)) {
        AppShellInvalidate(win);
        return;
    }
    win->shell->minimizeWhenShown = false;
    gp::AppMinimize(win->gpuiWin);
}

void ShellView::OnRearmTick(ShellView* self, gp::Ctx* cx, const gp::TickEvent*) {
    self->tickRearmPosted = false;
    // gp::AppFree() runs a re-arm posted before GpuiMain deleted the windows
    if (!IsMainWindowValidAndNotClosing(self->win)) {
        return;
    }
    ShellApplyTickPace(self, cx->win, self->tickWanted);
}

void AppShellRequestFastTick(MainWindow* win) {
    if (!win || !win->shell || !win->gpuiWin) {
        return;
    }
    ShellView* self = (ShellView*)gp::EntityGet(win->gpuiWin->app, win->shell->view.id);
    if (!self || self->tickMs == kShellTickFastMs) {
        return;
    }
    self->tickWanted = kShellTickFastMs;
    ShellApplyTickPace(self, win->gpuiWin, kShellTickFastMs);
}

static void RequestScrollFrame(ShellView* self) {
    if (self->scrollFrameAsked) {
        return;
    }
    self->scrollFrameAsked = true;
    gp::WindowOnNextFrame(self->win->gpuiWin, gp::ListenTo(ShellViewOf(self->win), &ShellView::OnScrollFrame));
}

// a step of the smooth scroll in each frame of the display
void ShellView::OnScrollFrame(ShellView* self, gp::Ctx*, const void*) {
    self->scrollFrameAsked = false;
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    bool autoScroll = win->mouseAction == MouseAction::Scrolling;
    if (!win->scrollAnimActive && !autoScroll) {
        return;
    }
    double now = gp::TimeNow();
    double elapsedMs = (now - self->lastScrollFrame) * 1000.0;
    self->lastScrollFrame = now;
    if (autoScroll) {
        DocCanvasAutoScrollFrame(win, elapsedMs);
    }
    if (win->scrollAnimActive) {
        DocCanvasSmoothScrollFrame(win, elapsedMs);
    }
    if (win->scrollAnimActive || win->mouseAction == MouseAction::Scrolling) {
        RequestScrollFrame(self);
    }
}

void AppShellStartScrollFrames(MainWindow* win) {
    if (!win || !win->shell || !win->gpuiWin) {
        return;
    }
    ShellView* self = (ShellView*)gp::EntityGet(win->gpuiWin->app, win->shell->view.id);
    if (!self) {
        return;
    }
    self->lastScrollFrame = gp::TimeNow();
    RequestScrollFrame(self);
}

// orig's LoadingMessageTimerProc: repaint as the loading message's seconds change
static void LoadingMessageTick(ShellView* self) {
    WindowTab* tab = self->win->CurrentTab();
    if (!tab || tab->loadState != WindowTab::LoadState::Loading || tab->loadStartedAt == 0) {
        self->loadingSecsShown = 0;
        return;
    }
    u64 secs = (GetTickCount64() - tab->loadStartedAt) / 1000;
    if (secs == self->loadingSecsShown) {
        return;
    }
    self->loadingSecsShown = secs;
    AppShellInvalidate(self->win);
}

// orig pauses auto-scroll from WM_SIZE. The tick watches for a minimize where
// gpui reports none; macOS reports it (OnWindowBounds), as a minimized
// window's timers run a second or more late
static void CheckMinimized(MainWindow* win) {
    bool minimized = gp::AppIsMinimized(win->gpuiWin);
    if (minimized != win->wasMinimized) {
        win->wasMinimized = minimized;
        ReadingAutoScrollOnMinimize(win, minimized);
    }
}

// orig's HomePageOnWindowActivate: a stale SumatraPDF Web list is fetched again
void AppShellNoteActivation(MainWindow* win, bool active) {
    if (active && IsMainWindowValidAndNotClosing(win) && win->IsCurrentTabAbout()) {
        ServerFilesEnsureListed();
    }
}

static void OnWindowActivation(void* data, gp::Window* gw, bool active) {
    // orig's WM_ACTIVATEAPP: no pointer-leave comes when another app takes
    // over, so the toolbar / tab tip under the mouse would stay up
    if (!active) {
        HoverTooltipHideIn(gw);
        gp::TooltipHide(gw);
    }
    AppShellNoteActivation((MainWindow*)data, active);
}

static void OnWindowBounds(void* data, gp::Window*, gp::WindowBoundsEvent ev) {
    auto* win = (MainWindow*)data;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (ev == gp::WindowBoundsEvent::MinimizedChanged) {
        CheckMinimized(win);
    }
#if !OS_WIN && !OS_WASM
    if (ev == gp::WindowBoundsEvent::Changed || ev == gp::WindowBoundsEvent::MoveResizeEnded) {
        RememberNormalFrame(win);
    }
#endif
}

// drains the ui task queue, runs middle-button auto-scroll and repaints while
// a page is still rendering
void ShellView::OnTick(ShellView* self, gp::Ctx* cx, const gp::TickEvent* ev) {
    uitask::DrainQueue();
    AppShellReapClosedWindows();
    NavFilesReapClosedWindow();
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    MaybeRevealStartupWindow(win);
    ApplyRenderScale(win);
    // ng: gpui reports the interval asked for, not the time that passed; a
    // WM_TIMER comes about every 27 ms for a 16 ms interval and slower still
    // in a background window, so timeouts are counted in real time
    double now = gp::TimeNow();
    double elapsedMs = self->lastTickTime > 0 ? (now - self->lastTickTime) * 1000.0 + self->tickMsRest : ev->ms;
    self->lastTickTime = now;
    int ms = (int)elapsedMs;
    self->tickMsRest = elapsedMs - ms;

    BrowserViewCreatePending(win, cx);
    AIChatTick(win, ms);
    CommentHoverTick(win, ms);
    ChangeThemePreviewTick(ms);
    PdfToolDialogTick(win, ms);
    // what moved inside the frame (a sidebar, a toolbar row) moves the canvas
    ToolWindowsFollow(win);
    ToolWindowsRestoreLostFocus(win);
    if (ShowCaption(win)) {
        auto* menuState = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
        auto* popup = (gp::PopupMenuState*)gp::EntityGet(cx->app, self->menuPopupState.id);
        constexpr int kCaptionRevealDy = 8;
        int hoverDy =
            win->captionOverlayShown ? CaptionDy(win, win->isMenuBarVisible, TabsAreVisible(win)) : kCaptionRevealDy;
        bool menuOpen = (menuState && menuState->selected >= 0) || (popup && popup->open);
        float mouseX = cx->win->mouseX;
        float mouseY = cx->win->mouseY;
#if OS_WIN
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(AppShellNativeHwnd(win), &cursor);
        float scale = CanvasScale(win);
        mouseX = cursor.x * scale;
        mouseY = cursor.y * scale;
#endif
        bool shown = !gSettings->showCaption &&
                     ((mouseX >= 0 && mouseX < win->frameRc.dx && mouseY >= 0 && mouseY < hoverDy) || menuOpen);
        if (shown != win->captionOverlayShown) {
            win->captionOverlayShown = shown;
            gp::Notify(cx);
        }
    }
    CheckMinimized(win);
    ToolbarTick(win, ms);
    LoadingMessageTick(self);
    AutoReloadTick(win, ms);
    DocCanvasAutoScrollTick(win, ms);
    CanvasTickPresentation(win, ms);
    SlideshowTick(win);
    LaserTrailTick(win, ms);
    ReadingAutoScrollTick(win, ms);
    ReadAloudTick(win, ms);
    OverlayScrollbarsTick(win, ms);
    FindDebounceTick(win, ms);
    AnnotationPlacementInkHoldTick(win, ms);
    SelectTextWithKeyboardBlinkTick(win, ms);
    AnnotFilterTick(win, ms);
    AnnotationNudgeTick(win, ms);
    AnnotationResizeRerenderTick(win, ms);
    RefHoverTick(win, ms);
    ForwardSearchMarkTick(win, ms);
    FindFlashTick(win, ms);
    ExpireNotifications(win, ms);
    // ng: orig's stress test re-arms a WM_TIMER after every step
    OnStressTestTimer(win);
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    bool repaint = DocCanvasWantsRepaint(win);
    if (repaint) {
        gp::Notify(cx);
    }
    int want = (repaint || ShellTickIsHot(win)) ? kShellTickFastMs : kShellTickIdleMs;
    if (want != self->tickMs && !self->tickRearmPosted) {
        self->tickWanted = want;
        self->tickRearmPosted = true;
        gp::WindowPost(cx->win, gp::ListenTo(ShellViewOf(win), &ShellView::OnRearmTick));
    }
}

// At most one drain queued: every uitask::Post wakes, and a second drain in
// the same batch runs what the first one posted. A job that runs in slices
// (see kUiSliceMs) then runs slice after slice without the browser getting a
// turn, and each slice's posts queue more drains.
static AtomicBool gUiDrainQueued = 0;

static void DrainUiTasks() {
    AtomicBoolSet(&gUiDrainQueued, false);
    uitask::DrainQueue();
}

static void WakeForUiTasks() {
    if (!AtomicBoolSwap(&gUiDrainQueued, true)) {
        gp::ExecPost(gp::MkFunc0Void(DrainUiTasks));
    }
}

// the page info bar (#6494): a row under everything, or over the canvas
static gp::El* BuildPageInfoBar(MainWindow* win, gp::Ctx* cx) {
    TempStr left;
    TempStr right;
    PageInfoBarTextTemp(win, &left, &right);
    const gp::Theme& th = gp::ThemeNow(cx->app);
    gp::Rgba fg = ToGpui(ThemeWindowTextColor());
    return gp::Div(cx->a)
        ->FlexRowDir(cx->app)
        ->ItemsCenter()
        ->W(gp::kFill)
        ->H((float)kPageInfoBarDy)
        ->Shrink0()
        ->PadX(8)
        ->Gap(16)
        ->Bg(ToGpui(ThemeControlBackgroundColor()))
        ->BorderT(1, th.border)
        ->Child(gp::TextEl(cx->a, GpuiDup(cx->a, left))->Font(12)->Fg(fg)->Flex1()->MinW(0)->Truncate())
        ->Child(gp::TextEl(cx->a, GpuiDup(cx->a, right))->Font(12)->Fg(fg)->Shrink0());
}

static Rect CanvasRcForFrame(MainWindow* win, int frameDx, int frameDy, bool menuBarShown, bool tabsVisible);

TempStr PageInfoBarGeometryTemp(MainWindow* win) {
    Rect c = win->canvasRc;
    TempStr canvas = fmt("canvas=%d,%d,%d,%d", c.x, c.y, c.dx, c.dy);
    Rect b;
    if (PageInfoBarTakesRow(win)) {
        int border = AppShellFrameBorder(win);
        b = Rect{border, win->frameRc.dy - border - kPageInfoBarDy, win->frameRc.dx - 2 * border, kPageInfoBarDy};
    } else if (PageInfoBarOverlays(win)) {
        b = Rect{c.x, c.y + c.dy - kPageInfoBarDy, c.dx, kPageInfoBarDy};
    } else {
        return fmt("%s bar=none", canvas);
    }
    return fmt("%s bar=%d,%d,%d,%d", canvas, b.x, b.y, b.dx, b.dy);
}

// the reading progress bar (#6572), in viewport px; above the page info bar
// when that is over the canvas
bool ProgressBarCanvasRects(MainWindow* win, Rect* doneOut, Rect* restOut) {
    if (!IsMainWindowValid(win) || !win->AsFixed()) {
        return false;
    }
    Size vp = win->AsFixed()->GetViewPort().Size();
    float k = CanvasScale(win);
    int dpi = (int)lroundf(96.f / k);
    int inset = PageInfoBarOverlays(win) ? (int)lroundf((float)kPageInfoBarDy / k) : 0;
    return ProgressBarRects(win, vp, dpi, inset, doneOut, restOut);
}

static Rect CanvasRcForFrame(MainWindow* win, int frameDx, int frameDy, bool menuBarShown, bool tabsVisible) {
    int chromeDy;
    if (ShowCaption(win)) {
        chromeDy = gSettings->showCaption ? CaptionDy(win, menuBarShown, tabsVisible) : 0;
    } else {
        chromeDy = (menuBarShown ? MenuBarDy() : 0) + (tabsVisible && !UseVerticalTabs() ? TabBarDy() : 0);
    }
    int toolbarDy = ToolbarDy(win);
    int border = AppShellFrameBorder(win);
    bool tbAtBottom = ToolbarAtBottom();
    if (!tbAtBottom) {
        chromeDy += toolbarDy;
    }
    // orig's sigBarSlot: under the top toolbar, over the sidebar and the canvas
    chromeDy += SigBarDy(win);
    int sidebarDx = 0;
    if ((win->uiState.tocVisible || win->uiState.favVisible) && !AppShellSidebarFloats(win)) {
        sidebarDx = win->sidebarDx + kSplitterDx;
    }
    int bodyDy = frameDy - 2 * border - chromeDy - (tbAtBottom ? toolbarDy : 0);
    if (PageInfoBarTakesRow(win)) {
        bodyDy -= kPageInfoBarDy;
    }
    int aiChatDx = AIChatPanelDx(win);
    int navFilesDx = NavFilesPanelDx(win);
    int columnDx = TabColumnDx(win, frameDx, tabsVisible);
    int bodyDx = frameDx - 2 * border - columnDx;
    bool sidebarOnRight = AppShellSidebarOnRight();
    int findDx = FindInSidebar(win) && IsFindWindowVisible(win)
                     ? std::min(DpiScale(kFindSidebarDx), std::max(0, frameDx - columnDx) / 2)
                     : 0;
    int canvasX =
        findDx + border + (IsUIRtl() ? 0 : columnDx) + (sidebarOnRight ? 0 : sidebarDx) + (IsUIRtl() ? aiChatDx : 0);
    return Rect{canvasX, border + chromeDy, bodyDx - sidebarDx - aiChatDx - navFilesDx - findDx, bodyDy};
}

// Chrome that changes the canvas (the Edit PDF row, the sidebar) has to
// relayout before the command returns, or fit-page jumps a frame later.
void AppShellSyncCanvasSize(MainWindow* win) {
    Rect canvas = AppShellPredictCanvasRc(win, CanvasPredict::Current);
    if (canvas.IsEmpty()) {
        return;
    }
    win->canvasRc = canvas;
    if (!win->ctrl) {
        return;
    }
    Size vps = win->GetViewPortSize();
    if (vps == win->lastViewPortSize) {
        return;
    }
    win->lastViewPortSize = vps;
    win->ctrl->SetViewPortSize(vps);
}

// Canvas the next frame will lay out, in dips. The native client is known
// after PlaceMainWindow; canvasRc stays empty until the first paint.
Rect AppShellPredictCanvasRc(MainWindow* win, CanvasPredict predict) {
    if (!win) {
        return {};
    }
    int frameDx = win->frameRc.dx;
    int frameDy = win->frameRc.dy;
    bool maximized = win->isMaximized;
#if OS_WIN
    HWND hwnd = AppShellNativeHwnd(win);
    if (hwnd) {
        RECT rc{};
        if (GetClientRect(hwnd, &rc) && rc.right > 1 && rc.bottom > 1) {
            int dpi = std::max((int)GetDpiForWindow(hwnd), 96);
            frameDx = MulDiv(rc.right, 96, dpi);
            frameDy = MulDiv(rc.bottom, 96, dpi);
        }
        if (IsZoomed(hwnd)) {
            maximized = true;
        }
    }
#endif
    if (frameDx < 1 || frameDy < 1) {
        return {};
    }
    bool tabsVisible = TabsAreVisible(win);
    if (predict == CanvasPredict::DocumentTab && SettingsUseTabs() && !win->isQuickLook && !win->IsFullScreen() &&
        !win->InPresentation()) {
        tabsVisible = true;
    }
    bool wasMaximized = win->isMaximized;
    win->isMaximized = maximized;
    bool menuBarShown = win->isMenuBarVisible && !gp::AppHasMenuBar();
    Rect full = CanvasRcForFrame(win, frameDx, frameDy, menuBarShown, tabsVisible);
    Rect canvas = LayoutSplit(win, full, kSplitGap).active;
    win->isMaximized = wasMaximized;
#if OS_WASM
    // Home has no toolbar, the document about to replace it does
    if (predict == CanvasPredict::DocumentTab && win->IsCurrentTabAbout() && !win->isToolbarVisible) {
        int toolbarDy = ToolbarDocTabDy(win);
        canvas.dy -= toolbarDy;
        if (!ToolbarAtBottom()) {
            canvas.y += toolbarDy;
        }
    }
#endif
    return canvas;
}

gp::El* ShellView::Render(ShellView* self, gp::Ctx* cx) {
    // everything drawn this frame is allocated after this point
    ResetTempArena();
    if (self->win && self->win->shell) {
        self->win->shell->framesBuilt++;
        // focusEls is the last frame's: remember that the focused field was on it
        if (FocusedTextFieldDrawn(cx->win)) {
            self->win->shell->textFieldDrawnId = cx->win->focusId;
        }
        // a window shown at once is on screen with its first frame
        if (gStartupShownMs < 0 && !self->win->shell->hiddenUntilReady) {
            gStartupShownMs = AppElapsedMs();
            gStartupShownWhy = "first-frame";
        }
        // runs after this frame was painted: shown as soon as page 1 is in
        // it, not at the next tick (a test acting on the window by then)
        if (self->win->shell->hiddenUntilReady) {
            gp::WindowPost(cx->win, gp::ListenTo(ShellViewOf(self->win), &ShellView::OnRevealCheck));
        }
        if (self->win->shell->minimizeWhenShown) {
            gp::WindowPost(cx->win, gp::ListenTo(ShellViewOf(self->win), &ShellView::OnMinimizeCheck));
        }
    }
    DlgAccelBeginFrame(cx->win);

    MainWindow* win = self->win;
    const gp::Theme& th = gp::ThemeNow(cx->app);
    // CmdExit deletes the window before the loop stops; a frame in flight must
    // not read it
    if (!IsMainWindowValid(win)) {
        return gp::Div(cx->a)->SizeFull()->Bg(th.tokens.background);
    }
    if (!win->menu) {
        RebuildMenuBar(win);
    }
    AppShellSyncMenu(win);
    gp::WinSize ws = gp::WindowSize(cx->win);
    win->frameRc = Rect{0, 0, (int)ws.dipW, (int)ws.dipH};
    win->isMaximized = cx->win && cx->win->maximized;
    // what is left for the document once the menu bar and the tab strip have
    // taken their rows; step 7's canvas measures itself instead. On macOS
    // the menu bar is the system's and takes no row of the window.
    bool nativeMenu = gp::AppHasMenuBar();
    // orig's WM_EXITMENULOOP: hide the menu bar again if it was shown only
    // temporarily
    // as win32's menu loop: switching away lets go of the keyboard-armed bar,
    // or the keys typed after coming back would go to it
    if (self->menuArmedIdx >= 0 && cx->win && !cx->win->active) {
        self->menuArmedIdx = -1;
    }
    if (self->menuArmedIdx >= 0) {
        // a click on a title opened its menu: the bar is no longer just armed
        auto* mbOpen = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
        if (mbOpen && mbOpen->selected >= 0) {
            self->menuArmedIdx = -1;
        }
    }
    if (self->menuBarTemp && self->menuArmedIdx < 0) {
        auto* mbState = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
        if (win->isMenuBarVisible || !mbState || mbState->selected < 0) {
            self->menuBarTemp = false;
        }
    }
    bool menuBarShown = (win->isMenuBarVisible || self->menuBarTemp) && !nativeMenu;
    // Keep the caption menu button accessible without tabs (#6752).
    bool menuVisible = win->IsFullScreenOrPresentation() ? win->menuBarVisibleBeforeFS : win->isMenuBarVisible;
    bool custom = SettingsUseTabs() || !gSettings->showCaption || !menuVisible;
    SetTabsInTitlebar(win, CanHaveTabsInTitlebar() && custom && !win->isQuickLook);
    bool showCaption = ShowCaption(win);
    if (!showCaption) {
        win->tabsAvailDx = 0;
    }
    int border = AppShellFrameBorder(win);
    bool tbAtBottom = ToolbarAtBottom();
    win->splitFullRc = CanvasRcForFrame(win, win->frameRc.dx, win->frameRc.dy, menuBarShown, TabsAreVisible(win));
    win->canvasRc = LayoutSplit(win, win->splitFullRc, kSplitGap).active;
    ApplyRenderScale(win);
    // only when it really changed: SetViewPortSize relayouts, which repaints,
    // which would come straight back here
    Size vps = win->GetViewPortSize();
    if (win->ctrl && !(vps == win->lastViewPortSize)) {
        win->lastViewPortSize = vps;
        win->ctrl->SetViewPortSize(vps);
    }
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (engine && !dm->pendingRelayout && !win->chapterLayoutStarted && engine->HasChapters() &&
        engine->ChaptersLaidOut() < engine->ChapterCount()) {
        win->chapterLayoutStarted = true;
        engine->StartBackgroundChapterLayout();
    }

    gp::El* root = gp::Div(cx->a)
                       ->FlexCol()
                       ->SizeFull()
                       ->Bg(th.tokens.background)
                       ->KeyContext(GStrL("SumatraWindow"))
                       ->OnMouseDown(gp::Listen(cx, &ShellView::OnMouseDown), gp::DispatchPhase::Capture)
                       ->CaptureKeyDown(gp::Listen(cx, &ShellView::OnCaptureKey))
                       ->OnKeyDown(gp::Listen(cx, &ShellView::OnKeyDown))
                       ->OnKeyUp(gp::Listen(cx, &ShellView::OnKeyUp))
                       ->OnAction(ActSumatraCmd(), gp::Listen(cx, &ShellView::OnCmd))
                       ->OnAction(ActMarkupShortcut(), gp::Listen(cx, &ShellView::OnCmd))
                       ->OnDrop(GStrL("ExternalPaths"), gp::Listen(cx, &ShellView::OnExternalDrop));
    if (border > 0) {
        root->Pad((float)border)->Bg(ToGpui(ThemeControlBackgroundColor()));
    }
    if (showCaption && gSettings->showCaption) {
        BuildCaption(self, cx, root, menuBarShown);
    } else if (!showCaption) {
        if (menuBarShown) {
            root->Child(gp::Div(cx->a)
                            ->W(gp::kFill)
                            ->Shrink0()
                            ->PadX(4)
                            ->Bg(th.tokens.titleBar)
                            ->Child(BuildMenuBar(self, cx, win->frameRc.dx - 2 * border - 8)));
        }
        if (gp::El* tabs = TabsUIBuild(win, cx, TabBarDy())) {
            root->Child(tabs);
        }
    }
    gp::El* toolbar = ToolbarBuild(win, cx);
    gp::El* toolbarBelowCaption = nullptr;
    if (toolbar && !win->isToolbarOverlay && !tbAtBottom) {
        int captionDy = AppShellRevealedCaptionDy(win);
        if (captionDy > 0) {
            // the revealed caption covers the top: float the toolbar below it,
            // over the document, and keep its row so the document stays (#6537)
            root->Child(gp::Div(cx->a)->W(gp::kFill)->H((float)ToolbarDy(win))->Shrink0());
            toolbarBelowCaption = gp::Div(cx->a)
                                      ->Absolute()
                                      ->Top((float)captionDy)
                                      ->Left((float)border)
                                      ->W((float)(win->frameRc.dx - 2 * border))
                                      ->Child(toolbar);
        } else {
            root->Child(toolbar);
        }
    }
    // what sits over the canvas is built first: a browser-hosted document is a
    // native child window, so the canvas has to know it must step aside
    gp::El* dlg = BuildForDirection(DialogsBuild, win, cx);
    gp::El* palette = CommandPaletteBuild(win, cx);
    gp::El* annotList = BuildForDirection(AnnotFilterListBuild, win, cx);
    self->overlayUp = dlg || palette || annotList;
    bool dialogWasUp = self->dialogUp;
    self->dialogUp = dlg != nullptr;
    // a dialog that had the focus itself leaves it on nothing: back to the
    // frame, where a dialog window's goes
    if (dialogWasUp && !self->overlayUp && win->shell && IsDialogTrapFocused(cx->win)) {
        gp::FocusHandleFocus(cx->win, win->shell->frameFocus);
    }
    if (gp::El* sigBar = BuildForDirection(SigBarBuild, win, cx)) {
        root->Child(sigBar);
    }
    root->Child(BuildBody(self, cx, self->overlayUp));
    // ng: orig's frame always has a focused window. A gpui window starts with
    // none, and a menu closed from the keyboard goes back to "the focus before
    // it", which was nothing: the keyboard stayed on the vanished popup
    if (!self->overlayUp && self->menuArmedIdx < 0 && !gp::WindowFocused(cx->win).IsValid()) {
        auto* mbState = (gpc::AppMenuBarState*)gp::EntityGet(cx->app, self->menuBarState.id);
        if (!mbState || mbState->selected < 0) {
            gp::FocusHandleFocus(cx->win, win->shell->frameFocus);
        }
    }
    if (toolbar && !win->isToolbarOverlay && tbAtBottom) {
        root->Child(toolbar);
    }
    if (PageInfoBarTakesRow(win)) {
        root->Child(BuildPageInfoBar(win, cx));
    }

    // in overlay mode the toolbar floats over the canvas, and its drop-down
    // floats over both
    if (toolbar && win->isToolbarOverlay) {
        root->Child(toolbar);
    }
    if (toolbarBelowCaption) {
        root->Child(toolbarBelowCaption);
    }
    if (gp::El* strip = ToolbarOverlayBuild(win, cx)) {
        root->Child(strip);
    }
    if (showCaption && !gSettings->showCaption && win->captionOverlayShown) {
        gp::El* caption = gp::Div(cx->a)->Absolute()->Top(0)->Left(0)->W(gp::kFill)->FlexCol()->Bg(th.tokens.titleBar);
        BuildCaption(self, cx, caption, menuBarShown);
        root->Child(caption);
    }
    // orig floats the find bar over the frame, pinned to its trailing edge
    if (gp::El* findBar = FindBarBuild(win, cx)) {
        root->Child(findBar);
    }
    // the floating variant (SearchUI): orig's owned tool window
    if (gp::El* findWin = FindInSidebar(win) ? nullptr : FindWindowBuild(win, cx)) {
        root->Child(findWin);
    }
    if (dlg) {
        root->Child(dlg);
    }
    // the dropped list of an editable combo box (a dialog's, the find bar's)
    if (gp::El* comboList = DialogComboListBuild(cx)) {
        root->Child(comboList);
    }
    if (palette) {
        root->Child(palette);
    }
    if (annotList) {
        root->Child(annotList);
    }
    float menuFontPx = AppUiFontPx(kMenuBarFontPx);
    if (menuFontPx != kMenuBarFontPx || IsUIRtl()) {
        ScaleMenuItemFonts(root, menuFontPx / kMenuBarFontPx);
    }

    return root;
}

// --- creation ---------------------------------------------------------------

static void RunWindowCloseRequest(MainWindow* win) {
    if (!IsMainWindowValid(win) || win->isBeingClosed) {
        return;
    }
    win->isClosePending = false;
    RequestCloseWindow(win, true);
}

// what the close button does (CmdCloseWindow): asks, then closes the window
// with all its tabs. Posted: the caller may still be using the window
void AppShellRequestCloseWindow(MainWindow* win) {
    if (!IsMainWindowValid(win) || win->isBeingClosed || win->isClosePending) {
        return;
    }
    win->isClosePending = true;
    PostForWindow(win, RunWindowCloseRequest, "WindowCloseRequest");
}

static bool OnWindowShouldClose(void* data, gp::Window*) {
    auto* win = (MainWindow*)data;
    if (!IsMainWindowValid(win) || win->isBeingClosed) {
        return true;
    }
    AppShellRequestCloseWindow(win);
    return false;
}

MainWindow* AppShellCreateWindow(gp::App* app, int dipW, int dipH, bool hiddenUntilReady) {
    bool isFirst = (len(gWindows) == 0);
    gApp = app;
    auto* ui = new ShellUI();
    ui->view = gp::EntityNew<ShellView>(app);
    ui->frameFocus = gp::FocusHandleNew(app);
    auto* view = (ShellView*)gp::EntityGet(app, ui->view.id);

    gp::WinOpts opts;
    opts.clientTitleBar =
        CanHaveTabsInTitlebar() && (SettingsUseTabs() || !gSettings->showCaption || !gSettings->showMenubar);
#if OS_LINUX
    // Match sumatrapdf.desktop and supply an icon for portable builds.
    opts.appId = GStrL("sumatrapdf");
    int iconSize = 0;
    AutoFree<u8> icon(GetEmbeddedFileData(StrL("sumatrapdf-64.png"), &iconSize));
    opts.iconPng = ToGpui(Str((const char*)icon.Get(), iconSize));
#endif
    // drawn while hidden; MaybeRevealStartupWindow shows it
    opts.show = !hiddenUntilReady;
    ui->hiddenUntilReady = hiddenUntilReady;
    ui->hiddenSince = gp::TimeNow();
    gp::Window* gw = gp::WindowOpenView(app, GStrL("SumatraPDF"), dipW, dipH, ui->view.id, opts);
    // wasm has one window: a browser tab has one canvas
    if (!gw) {
        logf("AppShellCreateWindow: gpui didn't open a window\n");
        gp::EntityDrop(app, ui->view.id);
        delete ui;
        return nullptr;
    }
    auto* win = new MainWindow(gw);
    // The first paint replaces this. Ebook layout runs before that paint and
    // needs the size the window was opened at (#3472).
    win->frameRc = Rect{0, 0, dipW, dipH};
    win->shell = ui;
    win->tabsInTitlebar = opts.clientTitleBar;
    // orig's IsMenubarVisible()
    win->isMenuBarVisible = gSettings->showMenubar;
    VecAppend(gWindows, win);
    gp::WindowOnShouldClose(gw, OnWindowShouldClose, win);
    gp::WindowOnBoundsChanged(gw, OnWindowBounds, win);
    gp::WindowOnActivationChanged(gw, OnWindowActivation, win);
    view->win = win;
    view->menuBarState = gp::EntityNewState<gpc::AppMenuBarState>(app);

    if (isFirst) {
        BindKeys();
        // uitask::Post from a worker wakes the main loop; the interval is the
        // fallback that also expires notifications
        uitask::SetWakeupFn(WakeForUiTasks);
    }
    RebuildMenuBar(win);
    CreateToolbar(win);
    UpdateWindowTitle(win);

    DocCanvasHookWindow(win, gw);
    OverlayScrollbarHookWindow(gw);
    // ng: orig runs auto-scroll on a 10 ms timer and repaints a rendering page
    // on a 500 ms one. One interval drives both, fast while something moves
    // and slow while the window is idle (OnTick rearms).
    view->tickWanted = kShellTickFastMs;
    ShellApplyTickPace(view, gw, kShellTickFastMs);
    AppShellEnableFileDrop(win);
    logf("AppShellCreateWindow: window 0x%p, %d windows open\n", win, len(gWindows));
    return win;
}

int AppShellRun(gp::App* app) {
    return gp::AppRun(app);
}
