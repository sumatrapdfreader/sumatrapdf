/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "gui/GpuiBridge.h"
#include "VirtKeys.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "EngineBase.h"
#include "AppTools.h"
#include "AppSettings.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "MarkdownToc.h"
#include "Translations.h"
#include "Theme.h"
#include "gui/AppShell.h"
#include "gui/BrowserView.h"
#include "gui/DialogWidgets.h"
#include "gui/MarkdownView.h"
#include "gui/ToolWindow.h"
#include "ManualPages.h"
#include "ManualWindow.h"

#include "SumatraLog.h"

struct ManualCb : BrowserViewCallback {
    bool OnBeforeNavigate(Str url, bool newWindow) override;
    void OnDocumentComplete(Str url) override;
    Str GetDataForUrl(Str path) override;
    Str GetMarkdownForUrl(Str url) override;
    void OnLButtonDown() override {}
    void DownloadData(Str, Str) override {}
};

struct ManualColors {
    Color bg = 0;
    Color fg = 0;
    Color muted = 0;
    Color border = 0;
    Color hover = 0;
    Color fieldBg = 0;
    Color fieldBorder = 0;
    Color codeBg = 0;
    Color accent = 0;
    bool isDark = false;
};

struct ManualWindow {
    MainWindow* win = nullptr;
    bool visible = false;
    Str host; // not owned
    Str page; // owned, "Name.html" with its #heading
    ManualCb cb;
    MarkdownView* view = nullptr;
    // null: an overlay
    ToolWindow* tw = nullptr;
    void (*onPosChanged)(Rect outer) = nullptr;

    gp::InputState* search = nullptr;
    Str query; // owned, what `hits` are for
    Vec<ManualHit> hits;
    int hitIdx = 0;
    float hitsScrollY = 0;
    // owned; marked in the page once it is loaded, after a hit was opened
    Str markTerm;
    gp::InputState* filter = nullptr;
    Str filterText; // owned, what the commands page was made with

    bool hideSidebar = false;
    float sidebarScrollY = 0;
    // the background the page was made for
    Color pageBg = 0;
};

static ManualWindow gManual;

struct ManualView {
    static void OnBack(ManualView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnForward(ManualView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnClose(ManualView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnHome(ManualView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnToggleSidebar(ManualView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnTheme(ManualView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx);
    static void OnContents(ManualView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx);
    static void OnHit(ManualView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx);
    static void OnAsk(ManualView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t ai);
    static void OnSidebarScroll(ManualView*, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnHitsScroll(ManualView*, gp::Ctx* cx, const gp::ScrollEvent* ev);
};

static gp::Entity<ManualView> gManualView;

// --- colors ------------------------------------------------------------------

static const char* gThemes[] = {"app", "light", "dark"};

static int ThemeChoice() {
    for (int i = 1; i < dimofi(gThemes); i++) {
        if (str::EqI(gSettings->helpTheme, Str(gThemes[i]))) {
            return i;
        }
    }
    return 0;
}

// docs/manual.css; "app" takes the window's colors, as ManualInjectThemeCss does
static ManualColors GetManualColors() {
    int theme = ThemeChoice();
    Color appBg = ThemeWindowBackgroundColor();
    ManualColors c;
    c.isDark = theme == 0 ? !IsLightColor(appBg) : theme == 2;
    if (c.isDark) {
        c.bg = MkRgb(0x12, 0x12, 0x12);
        c.fg = MkRgb(0xe8, 0xe8, 0xe6);
        c.muted = MkRgb(0xa8, 0xa8, 0xa4);
        c.border = MkRgb(0x2c, 0x2c, 0x2c);
        c.hover = MkRgb(0x2a, 0x2a, 0x2a);
        c.fieldBg = MkRgb(0x1e, 0x1e, 0x1e);
        c.fieldBorder = MkRgb(0x44, 0x44, 0x44);
        c.codeBg = MkRgb(0x1e, 0x1e, 0x1e);
        c.accent = MkRgb(0x73, 0xa7, 0xff);
    } else {
        c.bg = MkRgb(0xff, 0xff, 0xff);
        c.fg = MkRgb(35, 35, 35);
        c.muted = MkRgb(0x6b, 0x6b, 0x6b);
        c.border = MkRgb(234, 234, 234);
        c.hover = MkRgb(0xee, 0xee, 0xee);
        c.fieldBg = MkRgb(0xf7, 0xf7, 0xf7);
        c.fieldBorder = MkRgb(0xdd, 0xdd, 0xdd);
        c.codeBg = MkRgb(0xf7, 0xf7, 0xf7);
        c.accent = MkRgb(0x2b, 0x6c, 0xd4);
    }
    if (theme == 0) {
        c.bg = appBg;
        c.fg = ThemeWindowTextColor();
    }
    return c;
}

// .notion-page: 11 pt
constexpr float kPageFontPx = 11 * 96.f / 72.f;

static void SetPageLook(const ManualColors& c, float fontScale) {
    MarkdownLook look;
    look.colors.bg = c.bg;
    look.colors.fg = c.fg;
    look.colors.link = c.accent;
    look.colors.muted = c.muted;
    look.colors.border = c.border;
    look.colors.codeBg = c.codeBg;
    look.fontPx = kPageFontPx * fontScale;
    MarkdownViewSetLook(gManual.view, look);
}

// --- navigation --------------------------------------------------------------

static Str PageWithoutHeading(Str page) {
    int at = str::IndexOfChar(page, '#');
    return at >= 0 ? Str(page.s, at) : page;
}

static bool IsCommandsPage() {
    return str::Eq(PageWithoutHeading(gManual.page), Str(kManualCommandsPage));
}

static void RedrawManual() {
    AppShellInvalidate(gManual.win);
}

bool ManualCb::OnBeforeNavigate(Str url, bool) {
    if (IsExternalUrl(url)) {
        SumatraLaunchBrowser(url);
        return false;
    }
    // not a page of the manual
    if (str::StartsWith(url, StrL("SumatraPDF-all-docs-for-llm-ai."))) {
        SumatraLaunchBrowser(StrL("https://www.sumatrapdfreader.org/docs/SumatraPDF-all-docs-for-llm-ai.md"));
        return false;
    }
    str::ReplaceWithCopy(&gManual.page, url);
    return true;
}

void ManualCb::OnDocumentComplete(Str url) {
    str::ReplaceWithCopy(&gManual.page, url);
    logf("ManualWindow: loaded '%s'\n", url);
    if (len(gManual.markTerm) > 0) {
        MarkdownViewFindStart(gManual.view, gManual.markTerm, false, false, 0, 0);
        str::FreePtr(&gManual.markTerm);
    }
    RedrawManual();
}

Str ManualCb::GetDataForUrl(Str path) {
    Str data = ManualPagePicture(path);
    // the view makes a copy
    TempStr res = str::DupTemp(data);
    str::Free(data);
    return res;
}

Str ManualCb::GetMarkdownForUrl(Str url) {
    ManualColors c = GetManualColors();
    gManual.pageBg = c.bg;
    return ManualPageMarkdown(url, gManual.filterText, c.isDark);
}

static void OpenPage(Str page) {
    MarkdownViewNavigate(gManual.view, page);
    RedrawManual();
}

// --- search ------------------------------------------------------------------

static gp::Window* HostWindow() {
    if (gManual.tw) {
        return ToolWindowGpui(gManual.tw);
    }
    return gManual.win ? gManual.win->gpuiWin : nullptr;
}

static void ClearSearch() {
    if (gManual.search) {
        gp::InputSetValue(gManual.search, gp::Str{});
    }
    str::FreePtr(&gManual.query);
    FreeManualHits(gManual.hits);
}

static bool IsSearching() {
    return len(gManual.query) > 0;
}

static bool IsEditFocused(gp::InputState* edit) {
    gp::Window* host = HostWindow();
    return edit && host && gp::FocusHandleIsFocused(host, edit->focus);
}

static void FocusSearch() {
    gp::Window* host = HostWindow();
    if (host) {
        gp::InputFocus(gManual.search, host->app, host);
        RedrawManual();
    }
}

static void OpenHit(int idx) {
    if (idx < 0 || idx >= len(gManual.hits)) {
        return;
    }
    TempStr page = str::DupTemp(gManual.hits[idx].page);
    str::ReplaceWithCopy(&gManual.markTerm, gManual.query);
    ClearSearch();
    gp::Window* host = HostWindow();
    if (host && host->input) {
        gp::InputBlur(host->input, host->app, host);
    }
    OpenPage(page);
}

// Compared on every frame: the edits outlive the window that would get their
// change events.
static void PollEdits() {
    TempStr query = InputTextTemp(gManual.search);
    str::TrimWsBoth(query);
    if (!str::Eq(query, gManual.query)) {
        str::ReplaceWithCopy(&gManual.query, query);
        FreeManualHits(gManual.hits);
        ManualSearch(query, gManual.hits);
        gManual.hitIdx = 0;
        gManual.hitsScrollY = 0;
    }
    TempStr filter = InputTextTemp(gManual.filter);
    if (!str::Eq(filter, gManual.filterText)) {
        str::ReplaceWithCopy(&gManual.filterText, filter);
        if (IsCommandsPage()) {
            MarkdownViewReload(gManual.view);
        }
    }
}

// --- keys --------------------------------------------------------------------

// the keys that work wherever the focus is
static bool OnWindowKey(int vk, bool ctrl, bool shift, bool alt) {
    bool noMods = !ctrl && !shift && !alt;
    bool onlyCtrl = ctrl && !shift && !alt;
    // orig's closeOnCtrlW and closeOnF1; no closeOnEsc
    if ((vk == 'W' && onlyCtrl) || (vk == VK_F1 && noMods)) {
        ManualWindowClose();
        return true;
    }
    if (onlyCtrl && (vk == 'F' || vk == 'K')) {
        FocusSearch();
        return true;
    }
    if (onlyCtrl && vk == 'B') {
        gManual.hideSidebar = !gManual.hideSidebar;
        RedrawManual();
        return true;
    }
    if (!IsSearching() || !noMods) {
        return false;
    }
    int n = len(gManual.hits);
    if (vk == VK_ESCAPE) {
        ClearSearch();
        RedrawManual();
        return true;
    }
    if (vk == VK_RETURN) {
        OpenHit(gManual.hitIdx);
        return true;
    }
    if ((vk == VK_DOWN || vk == VK_UP) && n > 0) {
        gManual.hitIdx = limitValue(gManual.hitIdx + (vk == VK_DOWN ? 1 : -1), 0, n - 1);
        RedrawManual();
        return true;
    }
    return false;
}

// the keys of the page, when no edit has the focus
static bool OnPageKey(int vk, bool ctrl, bool shift, bool alt) {
    MarkdownView* view = gManual.view;
    if (alt && !ctrl && !shift && (vk == VK_LEFT || vk == VK_RIGHT)) {
        MarkdownViewGo(view, vk == VK_LEFT ? -1 : 1);
        return true;
    }
    if (ctrl && !alt) {
        switch (vk) {
            case 'C':
                MarkdownViewCopySelection(view);
                return true;
            case 'A':
                MarkdownViewSelectAll(view);
                return true;
            case VK_ADD:
            case VK_OEM_PLUS:
                MarkdownViewZoomStep(view, 1);
                return true;
            case VK_SUBTRACT:
            case VK_OEM_MINUS:
                MarkdownViewZoomStep(view, -1);
                return true;
            case '0':
                MarkdownViewZoomStep(view, 0);
                return true;
        }
    }
    if (vk == VK_F3) {
        MarkdownViewFindStep(view, shift ? -1 : 1);
        return true;
    }
    if (vk == VK_ESCAPE) {
        MarkdownViewFindClear(view);
        return true;
    }
    if (alt || (ctrl && vk != VK_HOME && vk != VK_END)) {
        return false;
    }
    if (vk == VK_SPACE) {
        vk = shift ? VK_PRIOR : VK_NEXT;
    }
    switch (vk) {
        case VK_UP:
        case VK_DOWN:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_HOME:
        case VK_END:
            MarkdownViewScrollKey(view, vk);
            return true;
    }
    return false;
}

static bool OnManualKey(int vk, bool ctrl, bool shift, bool alt) {
    if (OnWindowKey(vk, ctrl, shift, alt)) {
        return true;
    }
    if (IsSearching() || IsEditFocused(gManual.search) || IsEditFocused(gManual.filter)) {
        return false;
    }
    return OnPageKey(vk, ctrl, shift, alt);
}

bool ManualOverlayOnKey(int vk, bool ctrl, bool shift, bool alt) {
    return IsManualOverlayVisible() && OnManualKey(vk, ctrl, shift, alt);
}

// --- clicks ------------------------------------------------------------------

void ManualView::OnBack(ManualView*, gp::Ctx* cx, const gp::ClickEvent*) {
    MarkdownViewGo(gManual.view, -1);
    gp::Notify(cx);
}

void ManualView::OnForward(ManualView*, gp::Ctx* cx, const gp::ClickEvent*) {
    MarkdownViewGo(gManual.view, 1);
    gp::Notify(cx);
}

void ManualView::OnClose(ManualView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ManualWindowClose();
    gp::Notify(cx);
}

void ManualView::OnHome(ManualView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ClearSearch();
    OpenPage(Str(kManualMainPage));
    gp::Notify(cx);
}

void ManualView::OnToggleSidebar(ManualView*, gp::Ctx* cx, const gp::ClickEvent*) {
    gManual.hideSidebar = !gManual.hideSidebar;
    gp::Notify(cx);
}

void ManualView::OnTheme(ManualView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx) {
    Str theme = Str(gThemes[idx]);
    if (!str::Eq(gSettings->helpTheme, theme)) {
        str::ReplaceWithCopy(&gSettings->helpTheme, theme);
        ScheduleSaveSettings();
    }
    gp::Notify(cx);
}

void ManualView::OnContents(ManualView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx) {
    ClearSearch();
    OpenPage(ManualContents()[(int)idx].page);
    gp::Notify(cx);
}

void ManualView::OnHit(ManualView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx) {
    OpenHit((int)idx);
    gp::Notify(cx);
}

void ManualView::OnAsk(ManualView*, gp::Ctx*, const gp::ClickEvent*, int64_t ai) {
    SumatraLaunchBrowser(ManualAskUrlTemp((int)ai, gManual.query));
}

void ManualView::OnSidebarScroll(ManualView*, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    gManual.sidebarScrollY = ev->offsetY;
    gp::Notify(cx);
}

void ManualView::OnHitsScroll(ManualView*, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    gManual.hitsScrollY = ev->offsetY;
    gp::Notify(cx);
}

// --- drawing -----------------------------------------------------------------

// orig's nav row: Back | Forward | url, inset by kNavRowPadding
constexpr float kNavRowPadding = 6;
constexpr float kNavBtnGap = 4;
// orig's themed buttons: the text in the 12 px font plus 2 x 12 by 2 x 5
constexpr float kNavFontPx = 12;
constexpr float kNavBtnDy = 25;
constexpr float kNavBtnMinDx = 70;
constexpr float kNavBtnPadDx = 12;
// docs/manual.shell.html
constexpr float kSidebarDx = 240;
constexpr float kSidebarMinWindowDx = 950;
constexpr float kBarDy = 44;
constexpr float kBarFontPx = 13;
constexpr float kContentsFontPx = 13;
constexpr float kSectionFontPx = 12;

struct ManualBuild {
    gp::Ctx* cx = nullptr;
    ManualColors col;
    float fontScale = 1;

    gp::El* Text(Str s, float px, Color c) const;
    gp::El* WordButton(gp::Str id, Str label, gp::Listener onClick, bool selected = false) const;
    gp::El* Field(gp::Str id, gp::InputState* edit, Str hint, float dx) const;
    gp::El* NavRow() const;
    gp::El* Bar(bool hasSidebar) const;
    gp::El* Sidebar() const;
    gp::El* Hits() const;
    gp::El* Content() const;
};

gp::El* ManualBuild::Text(Str s, float px, Color c) const {
    return gp::TextEl(cx->a, GpuiDup(cx->a, s))->Font(px * fontScale)->Fg(ToGpui(c));
}

// a word that fills on hover, in the manual's own colors
gp::El* ManualBuild::WordButton(gp::Str id, Str label, gp::Listener onClick, bool selected) const {
    gp::El* el = gp::Div(cx->a)
                     ->Id(id)
                     ->FlexRow()
                     ->ItemsCenter()
                     ->Shrink0()
                     ->H(24)
                     ->PadX(8)
                     ->Radius(4)
                     ->HoverBg(ToGpui(col.hover))
                     ->OnClick(onClick)
                     ->Child(Text(label, kBarFontPx, selected ? col.fg : col.muted));
    return selected ? el->Bg(ToGpui(col.hover)) : el;
}

gp::El* ManualBuild::Field(gp::Str id, gp::InputState* edit, Str hint, float dx) const {
    gp::El* input = gpc::Input::New(cx, id, edit)
                        ->Appearance(false)
                        ->Cleanable()
                        ->TextColor(ToGpui(col.fg))
                        ->W(gp::kFill)
                        ->IntoEl();
    gp::El* box = gp::Div(cx->a);
    if (len(InputTextTemp(edit)) == 0) {
        // the input would draw its hint in a color of the app's theme
        box->Child(gp::Div(cx->a)->FlexRow()->ItemsCenter()->Absolute()->Left(16)->Top(0)->H(26)->Child(
            Text(hint, kBarFontPx, col.muted)));
    }
    return box->FlexRow()
        ->ItemsCenter()
        ->Shrink0()
        ->W(dx)
        ->H(28)
        ->PadX(4)
        ->Radius(14)
        ->Bg(ToGpui(col.fieldBg))
        ->Border(1, ToGpui(col.fieldBorder))
        ->Child(input);
}

gp::El* ManualBuild::NavRow() const {
    const gp::Theme& th = gp::ThemeNow(cx->app);
    auto button = [&](gp::Str id, Str label, gp::Listener onClick, bool enabled) {
        return gpc::Button::New(cx, id)
            ->Label(ToGpui(label))
            ->Disabled(!enabled)
            ->OnClick(onClick)
            ->IntoEl()
            ->H(kNavBtnDy)
            ->MinW(kNavBtnMinDx)
            ->PadX(kNavBtnPadDx)
            ->Shrink0();
    };
    gp::El* row =
        gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Shrink0()->ItemsCenter()->Gap(kNavBtnGap)->Pad(kNavRowPadding);
    row->Child(button(GStrL("manual-back"), Tr("Back"), gp::ListenTo(gManualView, &ManualView::OnBack),
                      MarkdownViewCanGo(gManual.view, -1)));
    row->Child(button(GStrL("manual-forward"), Tr("Forward"), gp::ListenTo(gManualView, &ManualView::OnForward),
                      MarkdownViewCanGo(gManual.view, 1)));
    TempStr url = str::JoinTemp(gManual.host, gManual.page);
    row->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(
        gp::TextEl(cx->a, GpuiDup(cx->a, url))->Font(kNavFontPx * fontScale)->Fg(th.foreground)->Truncate()));
    if (!gManual.tw) {
        row->Child(gpc::Button::New(cx, GStrL("manual-close"))
                       ->Label(GStrL("\xc3\x97"))
                       ->Ghost()
                       ->Compact()
                       ->WithSize(gp::UiSize::Small)
                       ->OnClick(gp::ListenTo(gManualView, &ManualView::OnClose))
                       ->IntoEl());
    }
    return row;
}

// the sidebar button, "SumatraPDF documentation / Title", the search and the
// theme switch
gp::El* ManualBuild::Bar(bool hasSidebar) const {
    gp::El* row =
        gp::Div(cx->a)->FlexRow()->W(gp::kFill)->H(kBarDy)->Shrink0()->ItemsCenter()->Gap(4)->PadX(8)->BorderB(
            1, ToGpui(col.border));
    if (hasSidebar) {
        gp::El* toggle = WordButton(GStrL("manual-sidebar"), StrL("\xE2\x98\xB0"),
                                    gp::ListenTo(gManualView, &ManualView::OnToggleSidebar));
        row->Child(
            toggle->Tip(gManual.hideSidebar ? GStrL("Show sidebar (Ctrl + B)") : GStrL("Hide sidebar (Ctrl + B)")));
    }
    row->Child(WordButton(GStrL("manual-home"), StrL("SumatraPDF documentation"),
                          gp::ListenTo(gManualView, &ManualView::OnHome)));
    Str page = PageWithoutHeading(gManual.page);
    gp::El* title = gp::Div(cx->a)->Flex1()->MinW(0);
    if (len(page) > 0 && !str::Eq(page, Str(kManualMainPage))) {
        title->Child(Text(fmt("/  %s", ManualPageTitleTemp(page)), kBarFontPx, col.fg)->Truncate());
    }
    row->Child(title);
    if (IsCommandsPage() && !IsSearching()) {
        row->Child(Field(GStrL("manual-filter"), gManual.filter, StrL("Find command"), 170));
    }
    row->Child(Field(GStrL("manual-search"), gManual.search, StrL("Search documentation"), 210));
    Str names[] = {StrL("App"), StrL("Light"), StrL("Dark")};
    int theme = ThemeChoice();
    for (int i = 0; i < dimofi(names); i++) {
        row->Child(WordButton(GpuiDup(cx->a, fmt("manual-theme-%d", i)), names[i],
                              gp::ListenTo(gManualView, &ManualView::OnTheme, (int64_t)i), i == theme));
    }
    return row;
}

gp::El* ManualBuild::Sidebar() const {
    gp::El* list = gp::Div(cx->a)
                       ->Id(GStrL("manual-contents"))
                       ->FlexCol()
                       ->W(kSidebarDx)
                       ->H(gp::kFill)
                       ->Shrink0()
                       ->PadX(8)
                       ->PadY(8)
                       ->BorderR(1, ToGpui(col.border))
                       ->ScrollY(gManual.sidebarScrollY)
                       ->OnScroll(gp::ListenTo(gManualView, &ManualView::OnSidebarScroll));
    Str current = PageWithoutHeading(gManual.page);
    const Vec<ManualLink>& links = ManualContents();
    for (int i = 0; i < len(links); i++) {
        const ManualLink& link = links[i];
        if (link.isSection) {
            TempStr title = str::DupTemp(link.title);
            str::ToUpperInPlace(title);
            list->Child(gp::Div(cx->a)
                            ->Shrink0()
                            ->W(gp::kFill)
                            ->PadX(4)
                            ->PadT(i > 0 ? 14.f : 0.f)
                            ->PadB(3)
                            ->Child(Text(title, kSectionFontPx, col.muted)->Bold()));
            continue;
        }
        gp::El* text = Text(link.title, kContentsFontPx, col.fg)->Wrap()->W(gp::kFill);
        if (str::Eq(link.page, current)) {
            text->Bold();
        }
        list->Child(gp::Div(cx->a)
                        ->Id(GpuiDup(cx->a, fmt("manual-contents-%d", i)))
                        ->Shrink0()
                        ->W(gp::kFill)
                        ->PadX(4)
                        ->PadY(2)
                        ->Radius(3)
                        ->HoverBg(ToGpui(col.hover))
                        ->OnClick(gp::ListenTo(gManualView, &ManualView::OnContents, (int64_t)i))
                        ->Child(text));
    }
    return list;
}

// in place of the page while there is something to search for
gp::El* ManualBuild::Hits() const {
    gp::El* ask = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Shrink0()->ItemsCenter()->Gap(2)->PadX(24)->PadY(8);
    ask->Child(Text(StrL("Ask an AI:"), kBarFontPx, col.muted));
    for (int i = 0; i < kManualAICount; i++) {
        ask->Child(WordButton(GpuiDup(cx->a, fmt("manual-ask-%d", i)), ManualAIName(i),
                              gp::ListenTo(gManualView, &ManualView::OnAsk, (int64_t)i)));
    }
    gp::El* list = gp::Div(cx->a)
                       ->Id(GStrL("manual-hits"))
                       ->FlexCol()
                       ->Flex1()
                       ->W(gp::kFill)
                       ->MinH(0)
                       ->PadX(12)
                       ->ScrollY(gManual.hitsScrollY)
                       ->OnScroll(gp::ListenTo(gManualView, &ManualView::OnHitsScroll));
    for (int i = 0; i < len(gManual.hits); i++) {
        const ManualHit& hit = gManual.hits[i];
        gp::El* row = gp::Div(cx->a)
                          ->Id(GpuiDup(cx->a, fmt("manual-hit-%d", i)))
                          ->FlexCol()
                          ->W(gp::kFill)
                          ->Shrink0()
                          ->Gap(4)
                          ->PadX(12)
                          ->PadY(9)
                          ->Radius(4)
                          ->HoverBg(ToGpui(col.hover))
                          ->OnClick(gp::ListenTo(gManualView, &ManualView::OnHit, (int64_t)i));
        if (i == gManual.hitIdx) {
            row->Bg(ToGpui(col.hover));
        }
        row->Child(Text(hit.title, 15, col.fg)->Bold()->Wrap()->W(gp::kFill));
        gp::El* context = Text(hit.context, 13, col.muted)->Wrap()->W(gp::kFill);
        row->Child(gp::Div(cx->a)->W(gp::kFill)->MaxH(60)->ClipY()->Child(context));
        list->Child(row);
    }
    if (len(gManual.hits) == 0) {
        list->Child(gp::Div(cx->a)->PadX(12)->PadY(9)->Child(Text(Tr("No matches were found"), 15, col.muted)));
    }
    return gp::Div(cx->a)->FlexCol()->Flex1()->MinW(0)->H(gp::kFill)->Child(ask)->Child(list);
}

gp::El* ManualBuild::Content() const {
    bool wide = gp::WindowSize(cx->win).dipW >= kSidebarMinWindowDx;
    gp::El* body = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Flex1()->MinH(0);
    if (wide && !gManual.hideSidebar) {
        body->Child(Sidebar());
    }
    if (IsSearching()) {
        body->Child(Hits());
    } else {
        body->Child(gp::Div(cx->a)->Flex1()->MinW(0)->H(gp::kFill)->Child(MarkdownViewBuild(gManual.view, cx)));
    }
    gp::El* below = gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Flex1()->MinH(0)->Bg(ToGpui(col.bg));
    below->TextDirection(gp::TextDir::Ltr); // the manual is in English
    below->Child(Bar(wide))->Child(body);
    return gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Flex1()->MinH(0)->Child(NavRow())->Child(below);
}

static gp::El* BuildManual(gp::Ctx* cx, float fontScale) {
    if (!gManualView.IsValid()) {
        gManualView = gp::EntityNewState<ManualView>(cx->app);
    }
    PollEdits();
    ManualBuild b;
    b.cx = cx;
    b.col = GetManualColors();
    b.fontScale = fontScale;
    SetPageLook(b.col, fontScale);
    // diagrams are drawn in the colors of the theme
    if (gManual.pageBg != b.col.bg && MarkdownViewIsLoaded(gManual.view)) {
        MarkdownViewReload(gManual.view);
    }
    return b.Content();
}

// --- the window --------------------------------------------------------------

bool IsManualOverlayVisible() {
    return gManual.visible && !gManual.tw;
}

static void FreeManual() {
    gManual.visible = false;
    MarkdownViewDelete(gManual.view);
    gManual.view = nullptr;
    ClearSearch();
    str::FreePtr(&gManual.page);
    str::FreePtr(&gManual.markTerm);
    gManual.onPosChanged = nullptr;
}

// WM_CLOSE destroys the HWND before the posted onClosed runs. Drop that
// record so the next open does not reuse it or toggle it shut.
static void DropManualIfWindowGone() {
    if (!gManual.visible || !gManual.tw || ToolWindowIsLive(gManual.tw)) {
        return;
    }
    gManual.tw = nullptr;
    FreeManual();
}

bool IsManualWindowOpen() {
    DropManualIfWindowGone();
    return gManual.visible;
}

// orig's manual window belongs to no main window: it stays when the one it
// was opened from closes, as long as another is left
static void ManualToolOnOwnerClosed(MainWindow* newOwner) {
    gManual.win = newOwner;
    MarkdownViewSetWindow(gManual.view, newOwner);
}

void ManualWindowCloseFor(MainWindow* win) {
    if (gManual.win != win) {
        return;
    }
    if (gManual.visible && gManual.tw) {
        for (MainWindow* w : gWindows) {
            if (w != win && IsMainWindowValidAndNotClosing(w)) {
                ToolWindowSetOwner(gManual.tw, w);
                ManualToolOnOwnerClosed(w);
                return;
            }
        }
    }
    ManualWindowClose();
}

void ManualWindowClose() {
    if (!gManual.visible) {
        return;
    }
    if (gManual.tw) {
        ToolWindowClose(gManual.tw);
        gManual.tw = nullptr;
    }
    FreeManual();
    RedrawManual();
}

static Str ManualToolTitle() {
    return StrL("SumatraPDF Documentation");
}

static gp::El* ManualToolBuild(MainWindow*, gp::Ctx* cx) {
    if (!gManual.visible || !gManual.tw) {
        return nullptr;
    }
    return BuildManual(cx, ToolWindowSetUiFontPx(cx, kNavFontPx));
}

static bool ManualToolOnCaptureKey(MainWindow*, gp::Ctx*, const gp::KeyEvent* ev) {
    return gManual.visible && OnWindowKey(ev->vk, ev->ctrl, ev->shift, ev->alt);
}

static bool ManualToolOnKey(MainWindow*, gp::Ctx*, const gp::KeyEvent* ev) {
    return gManual.visible && OnManualKey(ev->vk, ev->ctrl, ev->shift, ev->alt);
}

static void ManualToolOnClosed(MainWindow*) {
    // A reopen may already own gManual.tw. This close is the previous window.
    if (ToolWindowIsLive(gManual.tw)) {
        return;
    }
    gManual.tw = nullptr;
    ManualWindowClose();
}

static void ManualToolOnMoved(MainWindow*, Rect outer) {
    if (gManual.visible && gManual.tw && gManual.onPosChanged) {
        gManual.onPosChanged(outer);
    }
}

static void OpenToolWindow(Rect pos) {
    if (gManual.tw || pos.IsEmpty() || !ToolWindowsAvailable()) {
        return;
    }
    // orig: WS_OVERLAPPEDWINDOW without an owner
    ToolWindowDesc desc;
    desc.name = "manual";
    desc.title = ManualToolTitle;
    desc.frame = ToolWinFrame::Overlapped;
    desc.resize = ToolWinResize::Resizable;
    desc.owner = ToolWinOwner::TopLevel;
    desc.minClient = Size(320, 240);
    desc.build = ManualToolBuild;
    desc.onKey = ManualToolOnKey;
    desc.onCaptureKey = ManualToolOnCaptureKey;
    desc.onClosed = ManualToolOnClosed;
    desc.onOwnerClosed = ManualToolOnOwnerClosed;
    desc.onMoved = ManualToolOnMoved;
    gManual.tw = ToolWindowOpen(desc, gManual.win, pos);
}

bool ManualWindowShow(MainWindow* win, Str host, Str page, Rect pos, void (*onPosChanged)(Rect outer)) {
    DropManualIfWindowGone();
    if (!win || len(ManualContents()) == 0) {
        return false;
    }
    // orig: an open window navigates and comes to the front
    if (gManual.visible && (gManual.tw || gManual.win == win)) {
        ClearSearch();
        OpenPage(page);
        ToolWindowActivate(gManual.tw);
        return true;
    }
    ManualWindowClose();
    gManual.win = win;
    gManual.host = host;
    if (!gManual.search) {
        gManual.search = new gp::InputState();
        gManual.filter = new gp::InputState();
    }
    gManual.view = MarkdownViewNew(&gManual.cb, gManual.host);
    MarkdownViewSetWindow(gManual.view, win);
    MarkdownViewNavigate(gManual.view, page);
    gManual.visible = true;
    gManual.onPosChanged = onPosChanged;
    OpenToolWindow(pos);
    logf("ManualWindowShow: '%s'\n", page);
    AppShellInvalidate(win);
    return true;
}

gp::El* ManualOverlayBuild(MainWindow* win, gp::Ctx* cx) {
    if (!IsManualOverlayVisible() || gManual.win != win) {
        return nullptr;
    }
    const gp::Theme& th = gp::ThemeNow(cx->app);
    gp::WinSize ws = gp::WindowSize(cx->win);
    float pad = (float)DpiScale(6);
    return gp::Div(cx->a)
        ->FlexCol()
        ->Absolute()
        ->Left(pad)
        ->Top(pad)
        ->W(std::max(ws.dipW - 2 * pad, 100.f))
        ->H(std::max(ws.dipH - 2 * pad, 100.f))
        ->Pad(1)
        ->Radius(6)
        ->Bg(th.tokens.background)
        ->Border(1, th.border)
        ->Child(BuildManual(cx, 1));
}
