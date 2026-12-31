/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/Win.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "DocumentProperties.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "CommandAvailability.h"
#include "FindBar.h"
#include "PagePosition.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "SelectionToolbar.h"
#include "Menu.h"
#include "TableOfContents.h"
#include "FileHistory.h"
#include "FileThumbnails.h"
#include "Notifications.h"
#include "Translations.h"
#include "AppTools.h"
#include "Tabs.h"
#include "SumatraDialogs.h"
#include "TabsCommon.h"
#include "StripGroups.h"
#include "FilterUtil.h"
#include "ImageReader.h"
#if defined(SUMATRA_NG)
#include "gui/AppShell.h"
#include "gui/TabsUI.h"
#endif

struct RenameTabData {
    WindowTab* tab;
    u64 lifetimeId;
};

static void ApplyTabName(RenameTabData* data, Str name) {
    AutoDelete cleanup(data);
    WindowTab* tab = data->tab;
    if (!name.s || !IsWindowTabValid(tab) || tab->lifetimeId != data->lifetimeId || len(tab->filePath) == 0) {
        return;
    }
    TempStr normalized = str::NormalizeWSTemp(name);
    if (str::Eq(normalized, tab->tabName) || (len(tab->tabName) == 0 && str::Eq(name, tab->GetTabTitle()))) {
        return;
    }
    str::ReplaceWithCopy(&tab->tabName, normalized);
    RefreshTabTitles(tab->win, tab);
    ScheduleSaveSettings();
}

void RenameTab(WindowTab* tab) {
    if (!tab || len(tab->filePath) == 0) {
        return;
    }
    auto* data = new RenameTabData{tab, tab->lifetimeId};
    ShowDocumentTextDialog(tab->win, Tr("Rename Tab"), Tr("Tab name (leave blank to reset)"), tab->GetTabTitle(),
                           MkFunc1(ApplyTabName, data));
}

TabOverview::TabOverview(MainWindow* win, Str filter) {
    str::TrimPrefix(filter, Str(kPalettePrefixTabOverview));
    StrVec words;
    SplitFilterToWords(filter, words);
    int number = 0;
    for (WindowTab* tab : win->Tabs()) {
        if (tab->IsAboutTab() || tab->IsFavoritesTab()) {
            continue;
        }
        number++;
        Str title = tab->GetTabTitle();
        bool exactNumber = len(words) == 1 && str::Eq(words[0], fmt("%d", number));
        if (len(words) && !exactNumber && !FilterMatches(title, words)) {
            continue;
        }
        TabPreview item;
        item.tabId = tab->lifetimeId;
        item.number = number;
        item.title = str::Dup(title);
        Str tip = len(tab->filePath) > 0 ? PathForDisplayTemp(tab->filePath) : title;
        if (auto* dm = tab->AsFixed()) {
            item.engine = dm->GetEngine();
            item.engine->AddRef();
            item.page = dm->CurrentPageNo();
            item.rotation = dm->GetRotation();
            tip = fmt("%s  %s", tip, fmt(Tr("Page %d of %d").s, item.page, dm->PageCount()));
        } else if (tab->filePath) {
            // A restored tab can still be unloaded. Don't open it just for a preview.
            item.cachedPath = str::Dup(GetThumbnailPathTemp(tab->filePath));
        }
        item.tooltip = str::Dup(tip);
        VecAppend(items, item);
        if (exactNumber || (len(words) == 0 && tab == win->CurrentTab())) {
            selected = len(items);
        }
    }
}

TabOverview::~TabOverview() {
    for (auto& item : items) {
        if (item.engine) {
            item.engine->Release();
        }
        str::Free(item.title);
        str::Free(item.tooltip);
        str::Free(item.cachedPath);
    }
}

Pixmap* TabPreview::Render(int dx, int dy) const {
    if (!engine) {
        if (len(cachedPath) == 0) {
            return nullptr;
        }
        Str data = file::ReadFile(cachedPath);
        Pixmap* bmp = data ? PixmapFromData(data) : nullptr;
        str::Free(data);
        return bmp;
    }
    if (page < 1 || page > engine->PageCount()) {
        return nullptr;
    }
    RectF box = engine->Transform(engine->PageMediabox(page), page, 1.f, rotation);
    if (box.IsEmpty()) {
        return nullptr;
    }
    float zoom = std::min((float)dx / box.dx, (float)dy / box.dy);
    RenderPageArgs args(page, zoom, rotation, nullptr, RenderTarget::View);
    return engine->RenderPage(args);
}

void TabOverview::Activate(MainWindow* win, int item) const {
    if (item < 1 || item > len(items) || !IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    // The tab order can change while the palette is open. Paths can repeat.
    u64 id = items[item - 1].tabId;
    for (int i = 0; i < win->TabCount(); i++) {
        if (win->GetTab(i)->lifetimeId == id) {
            TabsSelect(win, i);
            return;
        }
    }
}

// Match the top-row virtual keys, including on layouts where typing a digit
// requires Shift. Leave the numeric keypad for Windows Alt codes.
bool TabsOnAltDigit(MainWindow* win, int vk) {
    if (vk < '1' || vk > '9' || !SettingsUseTabs() || win->TabCount() == 0) {
        return false;
    }
    int idx = vk == '9' ? win->TabCount() - 1 : vk - '1';
    // Consume a missing number too, without activating the menu or tab 1.
    if (idx < win->TabCount()) {
        TabsSelect(win, idx);
    }
    return true;
}

bool UseVerticalTabs() {
    return gSettings && gSettings->verticalTabs && SettingsUseTabs();
}

int VerticalTabsWidth() {
    return limitValue(gSettings->verticalTabsWidth, kVerticalTabsMinDx, kVerticalTabsMaxDx);
}

void ToggleVerticalTabs() {
    if (!SettingsUseTabs()) return;
    gSettings->verticalTabs = !gSettings->verticalTabs;
    for (auto* win : gWindows) {
#if defined(SUMATRA_NG)
        TabsUIOnTabsChanged(win);
        AppShellSyncCanvasSize(win);
#else
        ScheduleUiUpdate(win, kUiForceRelayout | kUiTabsDirty);
#endif
    }
    ScheduleSaveSettings();
}

int gTabTooltipSizeLookups = 0;

// always full path (FullPathInTitle only affects tab/window title text).
// Append size when GetSize succeeds (may fail for offline network paths).
// Used by Tabs and Toolbar (toolbar was overwriting tooltips with path-only).
// full path + size (if available); optional dirty suffix for unsaved annotations
// The size is cached on the tab: a stat per hover blocks on an offline share.
TempStr MakeTabTooltipTemp(WindowTab* tab, bool dirty) {
    Str path = tab ? tab->filePath : Str{};
    if (len(path) == 0) {
        return Str{};
    }
    // saving annotations clears dirty and changes the size
    if (tab->tooltipFileSize == kTabFileSizeUnknown || tab->tooltipFileSizeDirty != dirty) {
        tab->tooltipFileSize = file::GetSize(path);
        tab->tooltipFileSizeDirty = dirty;
        gTabTooltipSizeLookups++;
    }
    i64 size = tab->tooltipFileSize;
    TempStr tip;
    if (size >= 0) {
        tip = fmt("%s  %s", PathForDisplayTemp(path), str::FormatSizeShortTemp(size, nullptr));
    } else {
        tip = PathForDisplayTemp(path);
    }
    if (dirty) {
        tip = str::JoinTemp(tip, StrL(" "), Tr("(unsaved annotations)"));
    }
    return tip;
}

TempStr TabPageSuffixTemp(WindowTab* tab) {
    if (!gSettings || !gSettings->showPageNumberInTabs) {
        return {};
    }
    if (!tab || !tab->IsDocLoaded() || !tab->ctrl) {
        return {};
    }
    int curr = tab->ctrl->CurrentPageNo();
    int count = tab->ctrl->PageCount();
    if (count <= 0 || curr < 1) {
        return {};
    }
    if (ShowChapterUi(tab->ctrl)) {
        Location loc = tab->ctrl->CurrentLocation();
        int chapterPages = tab->ctrl->ChapterPageCount(loc.chapter);
        return fmt(" %d/%d · %d/%d", loc.chapter, tab->ctrl->ChapterCount(), loc.page, chapterPages);
    }
    return fmt(" %d/%d", curr, count);
}

// a tab for a document of the restored session, its file not loaded yet; it
// shows the document's remembered tab color already
WindowTab* NewSessionTab(MainWindow* win, TabState* state) {
    WindowTab* tab = new WindowTab(win);
    tab->SetFilePath(state->filePath);
    tab->tabState = state;
    FileState* fs = FileHistoryFindByPath(state->filePath);
    ParsedColor* tabCol = fs ? GetPrefsColor(fs->tabCol) : nullptr;
    if (tabCol && tabCol->parsedOk) {
        tab->tabColor = tabCol->col;
    }
    return tab;
}

// A file in a temporary folder that is gone: an attachment Outlook extracted
// and deleted when it closed, a download in %TEMP%. It won't come back, unlike
// a file in a renamed folder or on an unplugged drive (#6618). Checking it
// costs little: temporary folders are local.
bool IsMissingTemporaryFile(Str path) {
    return IsTemporaryFile(path) && !DocumentPathExists(path);
}

// the warning about a restored session's missing files: one per window, which
// counts them, not one per file
static Kind kNotifMissingSessionFiles = "notifMissingSessionFiles";
static MainWindow* gMissingFilesWin = nullptr;
static int gMissingFilesCount = 0;

static void NotifyMissingSessionFile(MainWindow* win, Str path) {
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifMissingSessionFiles);
    if (!wnd || win != gMissingFilesWin) {
        gMissingFilesCount = 0;
    }
    gMissingFilesWin = win;
    gMissingFilesCount++;
    TempStr msg = gMissingFilesCount == 1 ? fmt(Tr("File %s not found").s, path)
                                          : fmt(Tr("%d files of the session were not found").s, gMissingFilesCount);
    if (wnd) {
        NotificationUpdateMessage(wnd, msg, kNotifDefaultTimeOut);
        return;
    }
    NotificationCreateArgs args;
    SetNotifWindow(args, win);
    args.msg = msg;
    args.timeoutMs = kNotifDefaultTimeOut;
    args.warning = true;
    args.plainText = true;
    args.groupId = kNotifMissingSessionFiles;
    ShowNotification(args);
}

// a missing temporary file has nothing worth keeping in the file history: its
// entry and thumbnail go, unless it has favorites
static void ForgetMissingTemporaryFile(Str path) {
    FileState* fs = FileHistoryFindByPath(path);
    if (fs && len(*fs->favorites) == 0) {
        FileHistoryRemove(fs);
        DeleteFileState(fs);
    } else if (fs) {
        FileHistoryDemote(path, true);
    }
    DeleteThumbnailForFile(path);
}

// A restored session's document that no longer exists keeps a tab that says so
// (#5585), unless KeepMissingSessionTabs = false (#6506): then a warning says
// it's gone. A temporary file's tab goes silently, whatever the setting
// (#6618). nullptr: no tab.
WindowTab* NewMissingSessionTab(MainWindow* win, TabState* state) {
    // a copy: forgetting the file can free the history entry state points into
    TempStr path = str::DupTemp(state->filePath);
    bool isTemp = IsTemporaryFile(path);
    logf("NewMissingSessionTab: file not found '%s', keep tab: %d, temporary: %d\n", path,
         (int)gSettings->keepMissingSessionTabs, (int)isTemp);
    if (isTemp) {
        ForgetMissingTemporaryFile(path);
        return nullptr;
    }
    FileHistoryDemote(path, true);
    if (!gSettings->keepMissingSessionTabs) {
        NotifyMissingSessionFile(win, path);
        return nullptr;
    }
    return NewSessionTab(win, state);
}

// closes win's tabs whose file no longer exists, e.g. deleted by another app (#6506)
void CloseMissingFileTabs(MainWindow* win) {
    Vec<WindowTab*> toClose;
    for (WindowTab* tab : win->Tabs()) {
        if (tab->IsAboutTab() || len(tab->filePath) == 0) {
            continue;
        }
        if (!DocumentPathExists(tab->filePath)) {
            VecAppend(toClose, tab);
        }
    }
    logf("CloseMissingFileTabs: closing %d tab(s)\n", len(toClose));
    CloseCollectedTabs(win, toClose);
}

void TabsClearSelection(MainWindow* win) {
    bool changed = false;
    for (WindowTab* t : win->Tabs()) {
        if (t->multiSelected) {
            t->multiSelected = false;
            changed = true;
        }
    }
    if (changed) {
        TabsSelectionChanged(win);
    }
}

// The active document anchors Shift-click. A plain press on a member can
// start a drag, so collapse that selection only on a click (button up).
bool TabsHandlePress(MainWindow* win, int idx, bool ctrl, bool shift) {
    WindowTab* tab = win->GetTab(idx);
    WindowTab* active = win->CurrentTab();
    if (!tab || !active || tab->IsNonDocumentTab() || active->IsNonDocumentTab() || (!ctrl && !shift)) {
        if (!tab || !tab->multiSelected) {
            TabsClearSelection(win);
        }
        return false;
    }
    auto tabs = win->Tabs();
    int anchor = win->GetTabIdx(active);
    if (shift) {
        for (int i = 0; i < len(tabs); i++) {
            WindowTab* t = tabs[i];
            bool inRange = i >= std::min(anchor, idx) && i <= std::max(anchor, idx);
            t->multiSelected =
                (inRange || (ctrl && t->multiSelected)) && !t->IsNonDocumentTab() && !StripGroupIsHidden(win, t);
        }
    } else {
        active->multiSelected = true;
        tab->multiSelected = !tab->multiSelected;
    }
    int first = -1;
    int count = 0;
    for (int i = 0; i < len(tabs); i++) {
        if (tabs[i]->multiSelected) {
            if (first < 0) {
                first = i;
            }
            count++;
        }
    }
    bool activateFirst = !active->multiSelected && first >= 0;
    if (count == 1) {
        tabs[first]->multiSelected = false;
    }
    TabsSelectionChanged(win);
    if (activateFirst) {
        TabsSelect(win, first);
    }
    return true;
}

static Vec<WindowTab*> SelectedTabs(WindowTab* tab) {
    Vec<WindowTab*> result;
    for (WindowTab* t : tab->win->Tabs()) {
        if (t == tab || (tab->multiSelected && t->multiSelected)) {
            VecAppend(result, t);
        }
    }
    return result;
}

void CloseTabSelection(WindowTab* tab) {
    if (tab) {
        CloseCollectedTabs(tab->win, SelectedTabs(tab));
    }
}

MigratingTabFind::MigratingTabFind(WindowTab* tab, EngineBase* retainedEngine) {
    if (IsCurrentTab(tab->win, tab)) {
        SaveTabFind(tab->win);
    }
    // Hiding the active Find window above also saves its latest bounds.
    mode = tab->findMode;
    pos = tab->findWindowPos;
    history = tab->findHistory;
    saved.o = std::exchange(tab->savedFind, nullptr);
    if (saved && !retainedEngine) {
        // A reopened document must rebuild its hits, even if the allocator
        // happens to reuse the old engine's address.
        saved->engine = nullptr;
    }
}

void MigratingTabFind::AttachTo(WindowTab* tab) {
    tab->findMode = mode;
    tab->findWindowPos = pos;
    tab->findHistory = history;
    tab->savedFind = std::exchange(saved.o, nullptr);
}

void MaybeMigrateTab(WindowTab* tab, MainWindow* newWin, Point releasePt) {
    if (!tab || tab->win == newWin || tab->IsNonDocumentTab()) {
        return;
    }
    MainWindow* win = tab->win;
    auto moving = SelectedTabs(tab);
    // Migration reopens each file by path. Keep the selection together
    // when an embedded attachment has no path to reopen.
    for (WindowTab* t : moving) {
        if (len(t->filePath) == 0) {
            return;
        }
    }
    // Moving the entire window into a new one would leave no documents.
    if (!newWin) {
        int docs = 0;
        for (WindowTab* t : win->Tabs()) {
            if (!t->IsNonDocumentTab()) {
                docs++;
            }
        }
        if (len(moving) >= docs) {
            return;
        }
    }
    for (WindowTab* t : moving) {
        if (!IsMainWindowValid(win) || win->isBeingClosed || (newWin && !IsMainWindowValid(newWin))) {
            return;
        }
        if (win->GetTabIdx(t) < 0) {
            continue;
        }
        newWin = MigrateOneTab(t, newWin, releasePt);
        if (!newWin || newWin == win) {
            return;
        }
    }
}

void CloseCollectedTabs(MainWindow* win, const Vec<WindowTab*>& toClose) {
    // CloseTab can pump (DDE, SaveSettings, dialogs). A nested close may have
    // already freed some of these pointers; GetTabIdx is pointer identity and
    // does not dereference a freed WindowTab.
    if (!win) {
        return;
    }
    for (WindowTab* t : toClose) {
        if (!IsMainWindowValid(win) || win->isBeingClosed) {
            return;
        }
        if (win->GetTabIdx(t) < 0) {
            continue;
        }
        CloseTab(t, false);
    }
}

// orig's CloseWindowIfNoDocuments: a window whose last document tab was
// dragged out goes away
void CloseWindowIfNoDocuments(MainWindow* win) {
    if (HasOpenedDocuments(win)) {
        return;
    }
    CloseWindow(win, true);
}

WindowTab* NewHomeTab(MainWindow* win, HomeTabKind kind) {
    auto* tab = new WindowTab(win);
    tab->type = WindowTab::Type::About;
    tab->isExtraHome = kind == HomeTabKind::Extra;
    tab->canvasRc = win->canvasRc;
    return tab;
}

WindowTab* FindHomeTab(MainWindow* win) {
    for (WindowTab* tab : win->Tabs()) {
        if (tab->IsAboutTab()) {
            return tab;
        }
    }
    return nullptr;
}

// the current tab if a file should open in it instead of in a new tab: an extra
// Home tab is replaced, like a browser's new tab. The pinned Home tab stays
WindowTab* HomeTabToReuse(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    return (tab && tab->IsAboutTab() && tab->isExtraHome) ? tab : nullptr;
}

// every tab "close all" takes: all but the pinned Home tab
void CollectClosableTabs(MainWindow* win, Vec<WindowTab*>& out) {
    for (WindowTab* tab : win->Tabs()) {
        if (!tab->IsPinnedHomeTab()) {
            VecAppend(out, tab);
        }
    }
}

// what the close commands can act on, relative to ctx.tab
void SetTabCloseFlags(AppCommandCtx& ctx) {
    bool hasOther = false;
    bool hasRight = false;
    bool hasLeft = false;
    bool seenCurrent = false;
    int nTabs = ctx.win->TabCount();
    for (int i = 0; i < nTabs; i++) {
        WindowTab* tab = ctx.win->GetTab(i);
        if (ctx.tab == tab) {
            seenCurrent = true;
            continue;
        }
        if (tab->IsPinnedHomeTab()) {
            continue;
        }
        hasOther = true;
        if (seenCurrent) {
            hasRight = true;
        } else {
            hasLeft = true;
        }
    }
    ctx.canCloseOtherTabs = hasOther;
    ctx.canCloseTabsToRight = hasRight;
    ctx.canCloseTabsToLeft = ctx.tab && hasLeft;
    ctx.hasDocTabs = HasOpenedDocuments(ctx.win);
    StripGroupSetFlags(ctx);
}

void CollectTabsToClose(MainWindow* win, WindowTab* currTab, Vec<WindowTab*>& toCloseOther,
                        Vec<WindowTab*>& toCloseRight, Vec<WindowTab*>& toCloseLeft) {
    int nTabs = win->TabCount();
    bool seenCurrent = false;
    for (int i = 0; i < nTabs; i++) {
        WindowTab* tab = win->GetTab(i);
        if (currTab == tab) {
            seenCurrent = true;
            continue;
        }
        if (tab->IsPinnedHomeTab()) {
            continue;
        }
        VecAppend(toCloseOther, tab);
        if (seenCurrent) {
            VecAppend(toCloseRight, tab);
        } else {
            VecAppend(toCloseLeft, tab);
        }
    }
}

// Selects the next (or previous) tab.
void TabsOnCtrlTab(MainWindow* win, bool reverse) {
    if (!win) {
        return;
    }
    int count = win->TabCount();
    if (count < 2) {
        return;
    }
    // the next tab not hidden in a collapsed strip group
    int cur = win->GetTabIdx(win->CurrentTab());
    int step = reverse ? -1 : 1;
    int idx = cur;
    for (int i = 0; i < count; i++) {
        idx = (idx + step + count) % count;
        if (!StripGroupIsHidden(win, win->GetTab(idx))) {
            break;
        }
    }
    TabsSelect(win, idx);
}
