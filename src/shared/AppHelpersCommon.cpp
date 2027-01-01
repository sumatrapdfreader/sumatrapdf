/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#if defined(SUMATRA_NG)
#include "VirtKeys.h"
#endif

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "Translations.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "Annotation.h"
#include "FormFields.h"
#include "Theme.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Tabs.h"
#include "StripGroups.h"
#include "AppTools.h"
#include "AnnotFilterToolbar.h"
#include "FindBar.h"
#include "SearchAndDDE.h"
#include "FindWindow.h"
#include "AppHelpersCommon.h"
#include "HomePage.h"

// One-off helpers that orig and ng both need and that have no shared file of
// their own module: each is a few lines used by one dialog or panel.

static void FreeTabFileData(TabFile* tf) {
    str::Free(tf->path);
    str::Free(tf->groupName);
    str::Free(tf->groupColor.s);
}

static void ClearTabFiles(Vec<TabFile*>& files) {
    for (auto* tf : files) {
        FreeTabFileData(tf);
        free(tf);
    }
    VecReset(files);
}

void FreeTabGroup(TabGroup* group) {
    if (!group) {
        return;
    }
    for (MainWindow* win : gWindows) {
        if (win->syncedTabGroup == group) {
            win->syncedTabGroup = nullptr;
        }
    }
    str::Free(group->coverImage);
    str::Free(group->name);
    if (group->tabFiles) {
        ClearTabFiles(*group->tabFiles);
        delete group->tabFiles;
    }
    free(group);
}

// Makes group's documents those of win, in tab order.
void SetTabGroupFiles(TabGroup* group, MainWindow* win) {
    if (!group->tabFiles) {
        group->tabFiles = new Vec<TabFile*>();
    }
    ClearTabFiles(*group->tabFiles);
    for (WindowTab* tab : win->Tabs()) {
        if (tab->IsAboutTab() || tab->IsHexTab() || len(tab->filePath) == 0) {
            continue;
        }
        auto* tf = AllocStruct<TabFile>();
        tf->path = str::Dup(tab->filePath);
        StripGroupSaveTab(win, tab, tf);
        VecAppend(*group->tabFiles, tf);
    }
}

static void OpenTabGroupFiles(TabGroup* group, MainWindow* win) {
    // LoadDocument can pump messages. A settings save can rebuild an AutoSync
    // group's files while we're opening them.
    Vec<TabFile> files;
    for (TabFile* tf : *group->tabFiles) {
        if (len(tf->path) == 0) {
            continue;
        }
        TabFile copy = *tf;
        copy.path = str::Dup(tf->path);
        copy.groupName = str::Dup(tf->groupName);
        copy.groupColor.s = str::Dup(tf->groupColor.s);
        VecAppend(files, copy);
    }
    defer {
        for (TabFile& tf : files) {
            FreeTabFileData(&tf);
        }
    };

    StripGroupRestore rs;
    for (TabFile& tf : files) {
        int before = win->TabCount();
        WindowTab* home = HomeTabToReuse(win);
        LoadDocument(win, tf.path);
        if (!IsMainWindowValidAndNotClosing(win)) {
            return;
        }
        // A failed load can create an error tab or leave the previous tab
        // selected. Only assign the group to a tab opened for this file.
        if (win->TabCount() > before || (home && win->CurrentTab() == home)) {
            StripGroupRestoreTab(win, win->CurrentTab(), &tf, rs);
        }
    }
    // Opening selects the last file. If its group was collapsed, prefer
    // the last visible tab so the group can stay collapsed.
    WindowTab* cur = win->CurrentTab();
    if (cur && VecFind(rs.collapsedIds, cur->stripGroupId) >= 0) {
        for (int i = win->TabCount() - 1; i >= 0; i--) {
            WindowTab* tab = win->GetTab(i);
            if (!StripGroupIsHidden(win, tab) && VecFind(rs.collapsedIds, tab->stripGroupId) < 0) {
                TabsSelect(win, i);
                break;
            }
        }
    }
    StripGroupRestoreDone(win, rs);
    if (gSettings->tabGroups && VecFind(*gSettings->tabGroups, group) >= 0) {
        LinkTabGroup(win, group);
    }
}

TabGroup* TabGroupAt(int index) {
    auto* groups = gSettings->tabGroups;
    return groups && index >= 0 && index < len(*groups) ? (*groups)[index] : nullptr;
}

// Home and Restore Tab Group must agree on window reuse, file history,
// collapsed groups and AutoSync. Loading the first file can replace Home.
bool RestoreTabGroup(MainWindow* win, TabGroup* group) {
    if (!group || !group->tabFiles || !len(*group->tabFiles)) {
        return false;
    }
    if (!OS_WASM && HasOpenedDocuments(win)) {
        win = CreateAndShowMainWindow(nullptr);
    }
    if (!win || !gSettings->tabGroups || !VecContains(*gSettings->tabGroups, group)) {
        return false;
    }
    OpenTabGroupFiles(group, win);
    return true;
}

void TabGroupsChanged() {
    HomePageInvalidateLayoutCache();
    RefreshTabGroupDialogs();
    HomePinsChanged();
}

void SetTabGroupCover(TabGroup* group, Str path) {
    // A native picker may finish after a settings reload or group deletion.
    if (!group || !gSettings->tabGroups || !VecContains(*gSettings->tabGroups, group)) {
        return;
    }
    str::ReplaceWithCopy(&group->coverImage, path);
    TabGroupsChanged();
}

void MoveTabGroup(int index, int delta) {
    if (TabGroupAt(index) && TabGroupAt(index + delta)) {
        auto& groups = *gSettings->tabGroups;
        std::swap(groups[index], groups[index + delta]);
        TabGroupsChanged();
    }
}

void RenameTabGroup(TabGroup* group, Str name) {
    if (group && !str::IsEmptyOrWhiteSpace(name)) {
        str::ReplaceWithCopy(&group->name, name);
        TabGroupsChanged();
    }
}

// An AutoSync group follows win's tabs from now on; any other group unlinks it.
void LinkTabGroup(MainWindow* win, TabGroup* group) {
    win->syncedTabGroup = (group && group->autoSync) ? group : nullptr;
}

// Copies the window's tabs into its AutoSync group. The group can be gone
// (deleted, or the settings were reloaded) or no longer AutoSync: then the
// window stops following it.
void SyncTabGroup(MainWindow* win) {
    TabGroup* group = win->syncedTabGroup;
    if (!group) {
        return;
    }
    Vec<TabGroup*>* groups = gSettings->tabGroups;
    if (!groups || VecFind(*groups, group) < 0 || !group->autoSync) {
        win->syncedTabGroup = nullptr;
        return;
    }
    SetTabGroupFiles(group, win);
}

void SyncTabGroups() {
    for (MainWindow* win : gWindows) {
        SyncTabGroup(win);
    }
}

// what the tab group lists show next to a group's name: "4 tabs, synced"
TempStr TabGroupInfoTemp(TabGroup* group, bool home) {
    int n = group->tabFiles ? len(*group->tabFiles) : 0;
    TempStr info = group->autoSync ? fmt(Tr("%d tabs, synced").s, n) : fmt(Tr("%d tabs").s, n);
    if (home) {
        return fmt("%s · %s", Tr("Tab group"), info);
    }
    return group->isPinned ? fmt("%s · %s", Tr("Pinned"), info) : info;
}

Str ScrollbarModeDisplayName(int idx) {
    if (idx == kScrollbarSmart) {
        return Tr("Smart Overlay");
    }
    if (idx == kScrollbarOverlay) {
        return Tr("Overlay");
    }
    if (idx == kScrollbarHidden) {
        return Tr("Hidden");
    }
    return Tr("Windows");
}

// list index of the match starting at (page, glyph), or -1 if there is none
int FindMatchIndex(MainWindow* win, int page, int glyph) {
    int n = len(win->findMatches);
    for (int i = 0; i < n; i++) {
        const FindMatch& fm = win->findMatches[i];
        if (fm.startPage == page && fm.startGlyph == glyph) {
            return i;
        }
    }
    return -1;
}

// list index of the match the document is currently on (so the selection can
// track the current match), or -1 if it isn't in the list
int FindCurrentMatchIndex(MainWindow* win) {
    if (win->ctrl && win->ctrl->CanFindInPage()) {
        // tracked by the browser (chm / markdown) webview find
        return win->browserFindCurrent;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->textSearch || dm->textSearch->result.len == 0) {
        return -1;
    }
    return FindMatchIndex(win, dm->textSearch->startPage, dm->textSearch->startGlyph);
}

// first match at/after the current page, wrapping to the start of the document
// if there is none: the match with the smallest forward page distance from the
// current page (the list itself is in document order)
int FindFirstMatchFromPage(MainWindow* win) {
    int n = len(win->findMatches);
    if (n == 0) {
        return -1;
    }
    int curPage = win->ctrl ? win->ctrl->CurrentPageNo() : 1;
    int nPages = win->ctrl ? win->ctrl->PageCount() : 1;
    int best = 0;
    int bestDist = INT_MAX;
    for (int i = 0; i < n; i++) {
        int dist = win->findMatches[i].startPage - curPage;
        if (dist < 0) {
            dist += nPages;
        }
        if (dist < bestDist) {
            bestDist = dist;
            best = i;
            if (dist == 0) {
                break; // first match on the current page
            }
        }
    }
    return best;
}

// the field's on-screen font height in pixels: the /DA font size (PDF points)
// scaled to the page's current zoom, or a height-derived fallback for
// auto-sized (/DA size 0) fields.
int FieldFontPx(Annotation* widget, Rect rc) {
    float daSize = GetWidgetFontSize(widget);
    float pageDy = widget->bounds.dy; // field height in page (PDF) units
    if (daSize > 0 && pageDy > 0) {
        float scale = (float)rc.dy / pageDy; // screen px per PDF unit
        return std::max(8, (int)(daSize * scale));
    }
    return std::max(8, (int)((float)rc.dy * 0.7f));
}

int DecimalDigits(int n) {
    int digits = 1;
    while (n >= 10) {
        n /= 10;
        digits++;
    }
    return digits;
}

// find existing Shortcut entry for CmdScreenshot, or nullptr
Shortcut* FindScreenshotShortcutEntry() {
    for (Shortcut* sc : *gSettings->shortcuts) {
        if (str::EqI(sc->cmd, StrL("CmdScreenshot"))) {
            return sc;
        }
    }
    return nullptr;
}

// removes and frees the CmdScreenshot entry; settings structs are malloc'ed (AllocStruct)
void RemoveScreenshotShortcutEntry() {
    Shortcut* sc = FindScreenshotShortcutEntry();
    if (!sc) {
        return;
    }
    VecRemove(*gSettings->shortcuts, sc);
    str::Free(sc->cmd);
    str::Free(sc->key);
    str::Free(sc->name);
    str::Free(sc->toolbarText);
    str::Free(sc->toolbarSvgIcon);
    free(sc);
}

TempStr FavoritePromptTemp(Str pageLabel) {
    int chapter = 0, page = 0;
    if (str::Parse(pageLabel, "%d/%d%$", &chapter, &page)) {
        return fmt(Tr("Name for chapter %d page %d (optional):").s, chapter, page);
    }
    return fmt(Tr("Name for page %s (optional):").s, pageLabel);
}

bool AnnotationHasText(Annotation* annot) {
    if (!AnnotationIsLive(annot)) {
        return false;
    }
    return len(Contents(annot)) > 0;
}

// cameFrom when it is a direct child of dir (so Back / Forward select it), else empty
Str SelectIfChildOf(Str cameFrom, Str dir) {
    if (len(cameFrom) == 0 || len(dir) == 0) {
        return {};
    }
    if (!path::IsSame(path::GetDirTemp(cameFrom), dir)) {
        return {};
    }
    return cameFrom;
}

bool IsListNavKey(int vkey) {
    return vkey == VK_UP || vkey == VK_DOWN || vkey == VK_PRIOR || vkey == VK_NEXT || vkey == VK_HOME || vkey == VK_END;
}

void PostedRefreshAnnots(MainWindow* win) {
    if (IsMainWindowValidAndNotClosing(win)) {
        RefreshAnnotFilterAnnotations(win);
    }
}

Color PopupBg() {
    return ThemeNotificationsBackgroundColor();
}

Color PopupText() {
    return ThemeNotificationsTextColor();
}

// the date is secondary information: same hue, less contrast
Color PopupMutedText() {
    float units = IsLightColor(PopupBg()) ? 55.0f : -55.0f;
    return AdjustLightness2(PopupText(), units);
}

// the rule under the header: a mid-tone that reads on both a light and a dark
// card (the window edge color is nearly invisible on white)
Color PopupRuleColor() {
    float units = IsLightColor(PopupBg()) ? 190.0f : -190.0f;
    return AdjustLightness2(PopupText(), units);
}

// "ShowFindBar" is the entry point used by FindFirst/Ctrl+F; it shows whichever
// find UI the user has chosen (compact overlay or floating window)
void ShowFindBar(MainWindow* win, bool focus) {
    using Mode = WindowTab::FindMode;
    Mode mode = str::EqI(gSettings->searchUI, StrL("sidebar"))    ? Mode::Sidebar
                : str::EqI(gSettings->searchUI, StrL("floating")) ? Mode::Floating
                                                                  : Mode::Compact;
    if (WindowTab* tab = win->CurrentTab()) {
        if (tab->findMode == Mode::Default) {
            tab->findMode = mode;
        }
        mode = tab->findMode;
    }
    if (mode == Mode::Floating || mode == Mode::Sidebar) {
        ShowFindWindow(win, focus);
        return;
    }
    ShowCompactBar(win, focus);
}

bool FindInSidebar(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    return tab && tab->findMode == WindowTab::FindMode::Sidebar;
}

void SetFindWindowDocked(MainWindow* win, bool docked) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !win->ctrl) {
        return;
    }
    TempStr term = FindEditTextTemp(win);
    if (IsFindUIVisible(win)) {
        HideFindBar(win);
    }
    tab->findMode = docked ? WindowTab::FindMode::Sidebar : WindowTab::FindMode::Floating;
    str::ReplaceWithCopy(&gSettings->searchUI, docked ? StrL("sidebar") : StrL("floating"));
    ScheduleSaveSettings();
    ShowFindBar(win);
    FindEditSetText(win, term);
    if (len(term) > 0) {
        OnFindBarTextChanged(win);
    }
}

void SwitchFindUI(MainWindow* win) {
    bool floating = !IsFindWindowVisible(win);
    HideFindBar(win);
    if (WindowTab* tab = win->CurrentTab()) {
        tab->findMode = floating ? WindowTab::FindMode::Floating : WindowTab::FindMode::Compact;
    }
    str::ReplaceWithCopy(&gSettings->searchUI, floating ? StrL("floating") : StrL("compact"));
    ScheduleSaveSettings();
    ShowFindBar(win);
}

Rect SavedFindWindowPos(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    return tab && !tab->findWindowPos.IsEmpty() ? tab->findWindowPos : gSettings->searchUIWindowPos;
}

void SaveFindWindowPos(MainWindow* win, Rect pos) {
    if (WindowTab* tab = win->CurrentTab()) {
        tab->findWindowPos = pos;
    }
    gSettings->searchUIWindowPos = pos;
}

// true if either the compact bar or the floating find window is visible
bool IsFindUIVisible(MainWindow* win) {
    return IsFindBarVisible(win) || IsFindWindowVisible(win);
}

Str TranslateStr(Str s) {
    return Tr(s);
}

TempStr GetScreenshotSaveDirTemp() {
    TempStr dataDir = GetAppDataDirTemp();
    return path::JoinTemp(dataDir, StrL("Screenshots"));
}

void ShowChangeThemeDialog(MainWindow* win) {
    ShowThemeDialog(win, false);
}

void ShowSetDocumentColorsFollowThemeDialog(MainWindow* win) {
    ShowThemeDialog(win, true);
}

void ShowSaveTabGroupDialog(MainWindow* win) {
    ShowTabGroupsDialog(win, TabGroupDialogMode::Save);
}

void ShowOpenTabGroupDialog(MainWindow* win) {
    ShowTabGroupsDialog(win, TabGroupDialogMode::Open);
}
