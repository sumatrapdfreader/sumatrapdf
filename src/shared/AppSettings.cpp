/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/Pixmap.h"
#include "base/SettingsUtil.h"
#include "base/FileWatcher.h"
#include "base/SquareTreeParser.h"
#include "base/UITask.h"
#if OS_WIN
#include "base/Win.h"
#endif
#include "gui/Dpi.h"
#if !defined(SUMATRA_NG)
#include "base/ScopedWin.h"
#include "gui/PlatformFont.h"
#endif
#include "base/Timer.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "Commands.h"
#include "MenuDefs.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "PdfCad.h"
#include "SumatraConfig.h"
#include "FileHistory.h"
#include "SumatraPDF.h"
#if !defined(SUMATRA_NG)
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "DisplayModel.h"
#endif
#include "AppTools.h"
#if !defined(SUMATRA_NG)
#include "Favorites.h"
#include "Menu.h"
#include "HomePage.h"
#include "Toolbar.h"
#endif
#include "FileThumbnails.h"
#include "Translations.h"
#if defined(SUMATRA_NG)
#include "ShortcutParse.h"
#endif
#include "Accelerators.h"
#include "Theme.h"
#include "PdfDarkMode.h"
#if defined(SUMATRA_NG)
#include "CachedObjects.h"
#include "PagePosition.h"
#include "GlobalHotkeys.h"
#include "ExplorerQuickLook.h"
#endif
#include "ReadAloud.h"
#if defined(SUMATRA_NG)
#include "gui/WasmBridge.h"
#else
#include "Notifications.h"
#include "ExplorerQuickLook.h"
#include "Tabs.h"
#include "GlobalHotkeys.h"
#include "PagePosition.h"
#include "CachedObjects.h"
#include "SessionStateCommon.h"
#endif
#include "AppSettings.h"
#include "ToolbarCommon.h"
#include "MouseMode.h"
void ReloadSettingsUpdateWindows();
#if defined(SUMATRA_NG)
void HomePageInvalidateLayoutCache();
int CmdIdFromVirtualZoom(float virtualZoom); // Menu.h
void ApplySettingsToWindowsUi();
#endif

// workaround for OnMenuExit
// if this flag is set, CloseWindow will not save prefs before closing the window.
bool gDontSaveSettings = false;
// set once the app has started to exit: its windows are closing for good
bool gAppQuitting = false;

// coalesces ScheduleSaveSettings() onto one uitask; a sync SaveSettings()
// clears it so a pending post becomes a no-op
static bool gSaveSettingsPending = false;

// last bytes we wrote (or loaded). Watcher reloads and SaveSettings() writes
// are skipped when the file / serialized prefs still match this.
static Str gLastSavedPrefs;

// Settings that couldn't be written, for the next LoadSettings() to parse
// instead of the file (see ForceReloadSettings).
static Str gInMemoryPrefs;

static bool IsLastSavedPrefs(Str s) {
    return len(gLastSavedPrefs) == len(s) && str::Eq(gLastSavedPrefs, s);
}

static void RememberLastSavedPrefs(Str s) {
    str::ReplaceWithCopy(&gLastSavedPrefs, s);
}

#if !defined(SUMATRA_NG)
// SumatraPDF.cpp
extern void RememberDefaultWindowPosition(MainWindow* win);
#endif

static WatchedFile* gWatchedSettingsFile = nullptr;

static DocumentColorsFollowTheme MapLegacyDocumentColorMode(Str v) {
    if (str::EqI(v, StrL("auto"))) {
        return DocumentColorsFollowTheme::Smart;
    }
    if (str::EqI(v, StrL("black"))) {
        return DocumentColorsFollowTheme::Legacy;
    }
    return DocumentColorsFollowTheme::Off;
}

// the black-on-white a document renders as when FixedPageUI says nothing
constexpr Color kColBlackDefault = 0x000000;
constexpr Color kColWhiteDefault = 0xFFFFFF;

// Migrate FixedPageUI.InvertColors and DocumentColorMode to DocumentColorsFollowTheme
static bool MigrateDocumentColorsFollowThemeSetting(Str prefsData) {
    if (len(prefsData) == 0) {
        return false;
    }
    SquareTreeNode* root = ParseSquareTree(prefsData);
    if (!root) {
        return false;
    }

    Str newSetting = root->GetValue(StrL("DocumentColorsFollowTheme"));
    if (!str::IsNull(newSetting)) {
        delete root;
        DocumentColorsFollowTheme mode = GetDocumentColorsFollowTheme();
        SetDocumentColorsFollowTheme(mode);
        return false;
    }

    Str oldSetting = root->GetValue(StrL("DocumentColorMode"));
    bool hadOldSetting = !str::IsNull(oldSetting);

    bool hadInvertColors = false;
    SquareTreeNode* fixedPageUI = root->GetChild(StrL("FixedPageUI"));
    if (fixedPageUI) {
        Str invertColors = fixedPageUI->GetValue(StrL("InvertColors"));
        hadInvertColors = str::EqI(invertColors, StrL("true"));
    }

    delete root;

    if (hadOldSetting) {
        SetDocumentColorsFollowTheme(MapLegacyDocumentColorMode(oldSetting));
        return true;
    }
    if (hadInvertColors) {
        // InvertColors meant "swap FixedPageUI TextColor and BackgroundColor",
        // so swap them: that's still what those two settings do, it doesn't
        // depend on the theme, and it's what the user was looking at in 3.6.
        //
        // This used to map to DocumentColorsFollowTheme::Smart, which inverted
        // back when the mapping was written. 37f920ff0 then redefined smart as
        // "match the UI theme, don't swap black/white", which quietly turned
        // this migration into "light pages" for anyone on a light theme.
        Color text = ParseColor(gSettings->fixedPageUI.textColor.s, kColBlackDefault);
        Color bg = ParseColor(gSettings->fixedPageUI.backgroundColor.s, kColWhiteDefault);
        SetColorText(gSettings->fixedPageUI.textColor, SerializeColorTemp(bg));
        SetColorText(gSettings->fixedPageUI.backgroundColor, SerializeColorTemp(text));
        SetDocumentColorsFollowTheme(DocumentColorsFollowTheme::Off);
        return true;
    }
    return false;
}

static constexpr SeqStrings kObsoleteSettings =
    "ShowMenubarWithTabs\0SidebarOnRight\0CustomAI.IncludeCurrentPage\0ToolbarShowReadAloud\0"
    "HomePageSortByFrequentlyRead\0SearchUISidebar\0SearchUIFloating\0ShowFavorites\0SortFavoritesByName\0"
    "FavoritesManualOrder\0ShowAnnotationNotification\0FixedPageUI.HideScrollbars\0";

// Read the source keys before the next save removes obsolete settings.
static bool MigrateUiSettings(Str prefsData, bool hasSettingsFile) {
    SquareTreeNode* root = len(prefsData) > 0 ? ParseSquareTree(prefsData) : nullptr;
    // A missing file means a fresh install or a reset. An existing file (even
    // an empty one) without ThumbnailsType predates the full-page default.
    bool migrated = hasSettingsFile && (!root || str::IsNull(root->GetValue(StrL("ThumbnailsType"))));
    if (migrated) {
        str::ReplaceWithCopy(&gSettings->thumbnailsType, StrL("legacy"));
    }
    if (!root) {
        return migrated;
    }
    auto has = [root](Str key) { return !str::IsNull(root->GetValue(key)); };
    auto enabled = [root](Str key) { return ParseSettingBool(root->GetValue(key)); };

    // Old builds wrote both home-page settings. Frequency took precedence
    // even when HomePageSortBy was explicitly set to opened or closed.
    if (enabled(StrL("HomePageSortByFrequentlyRead"))) {
        str::ReplaceWithCopy(&gSettings->homePageSortBy, StrL("frequency"));
        migrated = true;
    }
    if (!has(StrL("FavoritesOrder"))) {
        if (enabled(StrL("FavoritesManualOrder"))) {
            str::ReplaceWithCopy(&gSettings->favoritesOrder, StrL("manual"));
            migrated = true;
        } else if (enabled(StrL("SortFavoritesByName"))) {
            str::ReplaceWithCopy(&gSettings->favoritesOrder, StrL("name"));
            migrated = true;
        }
    }
    if (!has(StrL("SearchUI"))) {
        if (enabled(StrL("SearchUISidebar"))) {
            str::ReplaceWithCopy(&gSettings->searchUI, StrL("sidebar"));
            migrated = true;
        } else if (enabled(StrL("SearchUIFloating"))) {
            str::ReplaceWithCopy(&gSettings->searchUI, StrL("floating"));
            migrated = true;
        }
    }
    if (!has(StrL("ShowSidebarBottom")) && enabled(StrL("ShowFavorites"))) {
        gSettings->showSidebarBottom = true;
        migrated = true;
    }
    auto* fixed = root->GetChild(StrL("FixedPageUI"));
    if (!has(StrL("Scrollbars")) && fixed && ParseSettingBool(fixed->GetValue(StrL("HideScrollbars")))) {
        str::ReplaceWithCopy(&gSettings->scrollbars, StrL("hidden"));
        migrated = true;
    }
    Str showReadAloud = root->GetValue(StrL("ToolbarShowReadAloud"));
    if (!str::IsNull(showReadAloud)) {
        MigrateReadAloudToolbar(ParseSettingBool(showReadAloud));
        migrated = true;
    }
    Str oldSide = root->GetValue(StrL("SidebarOnRight"));
    if (!str::IsNull(oldSide)) {
        if (str::IsNull(root->GetValue(StrL("SidebarOnOppositeSide")))) {
            gSettings->sidebarOnOppositeSide = ParseSettingBool(oldSide);
        }
        migrated = true;
    }
    // Keep the 3.7 pre-release preference for the active layout (#6763).
    Str withTabs = root->GetValue(StrL("ShowMenubarWithTabs"));
    if (!str::IsNull(withTabs)) {
        if (gSettings->useTabs) {
            gSettings->showMenubar = ParseSettingBool(withTabs);
        }
        migrated = true;
    }
    if (str::IsNull(root->GetValue(StrL("Toolbar"))) && !gSettings->showToolbar) {
        SetToolbarMode(kToolbarHide);
        migrated = true;
    }
    SquareTreeNode* fullscreen = root->GetChild(StrL("Fullscreen"));
    if (fullscreen && str::IsNull(fullscreen->GetValue(StrL("Toolbar"))) && gSettings->fullscreen.showToolbar) {
        SetFullscreenToolbarMode(kToolbarShow);
        migrated = true;
    }
    delete root;
    return migrated;
}

// Older ng builds stored Unix nanoseconds here. Convert realistic post-2001
// values once so Windows can read them too.
static bool MigrateLegacyFileTime(FILETIME* ft) {
    constexpr u64 kLegacyMin = 1000000000000000000ULL;
    u64 value = FileTimeToU64(*ft);
    if (value < kLegacyMin) {
        return false;
    }
    *ft = FileTimeFromU64(kFileTimeUnixEpoch + value / 100);
    return true;
}

#if !defined(SUMATRA_NG)
// UI fonts are cached per DPI so windows on monitors with different scale
// factors get correctly sized fonts. User-set sizes (UIFontSize, TreeFontSize)
// are pixel sizes and used as-is at every DPI.
struct UiFontsAtDpi {
    int dpi = 0;
    PlatformFont* appFont = nullptr;
    PlatformFont* biggerAppFont = nullptr;
    PlatformFont* appMenuFont = nullptr;
    PlatformFont* sidebarLabelFont = nullptr;
    PlatformFont* treeFontEx[4] = {nullptr, nullptr, nullptr, nullptr};
};

static Vec<UiFontsAtDpi> gUiFontsAtDpi;

// the returned pointer is only valid until the next call (Vec can reallocate)
static UiFontsAtDpi* GetUiFontsAtDpi(int dpi) {
    int n = len(gUiFontsAtDpi);
    for (int i = 0; i < n; i++) {
        if (gUiFontsAtDpi[i].dpi == dpi) {
            return &gUiFontsAtDpi[i];
        }
    }
    UiFontsAtDpi e;
    e.dpi = dpi;
    VecAppend(gUiFontsAtDpi, e);
    return &gUiFontsAtDpi[n];
}

static void ResetCachedFonts() {
    // Fonts are interned PlatformFonts, so just drop these per-DPI references;
    // old fonts stay valid for windows that still hold them.
    VecReset(gUiFontsAtDpi);
}
#endif

// number of weeks past since 2011-01-01
static int GetWeekCount() {
#if OS_WIN
    SYSTEMTIME date20110101{};
    date20110101.wYear = 2011;
    date20110101.wMonth = 1;
    date20110101.wDay = 1;
    FILETIME origTime, currTime;
    BOOL ok = SystemTimeToFileTime(&date20110101, &origTime);
    ReportIf(!ok);
    GetSystemTimeAsFileTime(&currTime);
    return (int)(currTime.dwHighDateTime - origTime.dwHighDateTime) / 1408;
    // 1408 == (10 * 1000 * 1000 * 60 * 60 * 24 * 7) / (1 << 32)
#else
    constexpr i64 kSecs20110101 = 1293840000;
    constexpr i64 kSecsPerWeek = 60 * 60 * 24 * 7;
    i64 now = (i64)time(nullptr);
    return (int)((now - kSecs20110101) / kSecsPerWeek);
#endif
}

static int cmpFloat(const float* a, const float* b) {
    if (*a < *b) {
        return -1;
    }
    if (*a > *b) {
        return 1;
    }
    return 0;
}

TempStr GetSettingsFileNameTemp() {
    return str::DupTemp(StrL("SumatraPDF-settings.txt"));
}

// this could be virtual path when running in app store
TempStr GetSettingsPathTemp() {
    return GetPathInAppDataDirTemp(GetSettingsFileNameTemp());
}

static TempStr GetSettingsBackupPathTemp(Str settingsPath) {
    return str::JoinTemp(settingsPath, StrL(".bak"));
}

// Overwrite the settings file in place, after writing the same bytes to
// SumatraPDF-settings.txt.bak. If writing the settings file fails (e.g. disk
// full) and leaves it empty or cut short, LoadSettings() falls back to the backup.
// Not file::WriteFileAtomic: replacing a file by rename waits until every other
// program that has it open (search indexer, sync / backup tool, antivirus) lets
// go of it. That froze the UI for 11 s on some saves (#6651). Overwriting in
// place doesn't wait. The backup is kept, not deleted, for the same reason.
static bool WriteSettingsFile(Str path, Str prefs) {
    auto t0 = TimeGet();
    TempStr backupPath = GetSettingsBackupPathTemp(path);
    if (!file::WriteFile(backupPath, prefs)) {
        // don't touch the settings file: without a backup, a failed write
        // could lose it
        logf("WriteSettingsFile: failed to write '%s'\n", backupPath);
        return false;
    }
    double backupMs = TimeSinceInMs(t0);
    bool ok = file::WriteFile(path, prefs);
    double totalMs = TimeSinceInMs(t0);
    if (totalMs > 500) {
        logf("WriteSettingsFile: %.0f ms for %d bytes: backup %.0f, settings %.0f ms\n", totalMs, len(prefs), backupMs,
             totalMs - backupMs);
    }
    return ok;
}

static bool HasUnclosedBlock(Str data) {
    bool res = false;
    delete ParseSquareTree(data, &res);
    return res;
}

// data is what a failed save left of backup: the start of it, cut inside a [
// block. Both are checked because users edit the file: one with a missing ]
// isn't the start of the backup, one with the end deleted has its blocks closed.
static bool IsCutShort(Str data, Str backup) {
    return len(data) < len(backup) && str::StartsWith(backup, data) && HasUnclosedBlock(data) &&
           !HasUnclosedBlock(backup);
}

// the settings file is empty or cut short after a failed save: use the backup
// WriteSettingsFile() wrote just before it. Not when it's missing: deleting
// the settings file is how users reset settings.
static Str ReadSettingsFileOrBackup(Str path, bool* usedBackup) {
    *usedBackup = false;
    Str data = file::ReadFile(path);
    TempStr backupPath = GetSettingsBackupPathTemp(path);
    // after a save that worked both have the same size
    if (!file::Exists(path) || file::GetSize(backupPath) <= len(data)) {
        return data;
    }
    Str backup = file::ReadFile(backupPath);
    if (len(backup) == 0 || (len(data) > 0 && !IsCutShort(data, backup))) {
        str::Free(backup);
        return data;
    }
    logf("ReadSettingsFileOrBackup: '%s' has %d of %d bytes, using '%s'\n", path, len(data), len(backup), backupPath);
    str::Free(data);
    *usedBackup = true;
    return backup;
}

static void setMin(int& i, int minVal) {
    i = std::max(i, minVal);
}

static void ClampNonNegative(WindowMargin& m) {
    setMin(m.bottom, 0);
    setMin(m.top, 0);
    setMin(m.left, 0);
    setMin(m.right, 0);
}

static void ClampNonNegative(Size& size) {
    setMin(size.dx, 0);
    setMin(size.dy, 0);
}

static void AddStringArgIfSet(CommandArg** args, Str name, Str value) {
    if (str::IsEmptyOrWhiteSpace(value)) {
        return;
    }
    InsertArg(args, NewStringArg(name, value));
}

/* for every selection handler defined by user in advanced settings, create
    a command that will be inserted into a menu item */
static void CreateSelectionHandlerCommands() {
    // every handler reads the selection; only the ones that talk to a web
    // service need network access, so an Exe handler still works without it
    if (!HasPermission(Perm::CopySelection)) {
        return;
    }
    bool canUseInternet = HasPermission(Perm::InternetAccess);

    for (auto& sh : *gSettings->selectionHandlers) {
        if (!sh || str::IsEmptyOrWhiteSpace(sh->name)) {
            // can happen for bad selection handler definition
            continue;
        }
        bool hasExe = !str::IsEmptyOrWhiteSpace(sh->exe);
        bool hasUrl = !str::IsEmptyOrWhiteSpace(sh->url);
        if (!hasExe && !hasUrl) {
            continue;
        }
        if (!hasExe && !canUseInternet) {
            continue;
        }

        // args are a linked list; only attach the optional ones that are set so
        // a handler with just URL/Name/Key behaves exactly as it did before
        Str definition = hasExe ? sh->exe : sh->url;
        CommandArg* args = hasExe ? NewStringArg(kCmdArgExe, sh->exe) : NewStringArg(kCmdArgURL, sh->url);
        if (!hasExe) {
            AddStringArgIfSet(&args, kCmdArgMethod, sh->method);
            AddStringArgIfSet(&args, kCmdArgBody, sh->body);
            AddStringArgIfSet(&args, kCmdArgContentType, sh->contentType);
            AddStringArgIfSet(&args, kCmdArgHeaders, sh->headers);
        }
        AddStringArgIfSet(&args, kCmdArgSelectToolbar, sh->selectToolbarNameOrSvg);
        AddStringArgIfSet(&args, kCmdArgToolbarText, sh->toolbarText);
        AddStringArgIfSet(&args, kCmdArgToolbarSvgIcon, sh->toolbarSvgIcon);
        CreateCustomCommand(definition, CmdSelectionHandler, args, sh->name, sh->key);
    }
}

// Create one command per configured text snippet.
static void CreateTextSnippetCommands() {
    for (TextSnippet* ts : *gSettings->textSnippets) {
        if (!ts || str::IsEmptyOrWhiteSpace(ts->name) || str::IsEmptyOrWhiteSpace(ts->text)) {
            continue;
        }
        // Settings values are single-line: \n in Text is a line break.
        TempStr text = str::ReplaceTemp(ts->text, StrL("\\n"), StrL("\n"));
        CommandArg* args = NewStringArg(kCmdArgText, text);
        CreateCustomCommand(StrL(""), CmdInsertTextSnippet, args, ts->name, ts->key);
    }
}

// Create one command per custom text stamp.
static void CreateStampCommands() {
    for (Stamp* st : *gSettings->stamps) {
        if (!st || str::IsEmptyOrWhiteSpace(st->text)) {
            continue;
        }
        // Settings values are single-line: \n in Text is a line break.
        TempStr text = str::ReplaceTemp(st->text, StrL("\\n"), StrL("\n"));
        CommandArg* args = NewStringArg(kCmdArgText, text);
        AddStringArgIfSet(&args, kCmdArgColor, st->color.s);
        // the name is what menus and the palette show: one line
        TempStr name = str::ReplaceTemp(st->text, StrL("\\n"), StrL(" "));
        CreateCustomCommand(StrL(""), CmdInsertTextStamp, args, name, st->key);
    }
}

static void CreateExternalViewersCommands() {
    for (ExternalViewer* ev : *gSettings->externalViewers) {
        if (!ev || str::IsEmptyOrWhiteSpace(ev->commandLine)) {
            continue;
        }
        CommandArg* args = NewStringArg(kCmdArgCommandLine, ev->commandLine);
        AddStringArgIfSet(&args, kCmdArgFilter, ev->filter);
        AddStringArgIfSet(&args, kCmdArgToolbarText, ev->toolbarText);
        AddStringArgIfSet(&args, kCmdArgToolbarSvgIcon, ev->toolbarSvgIcon);
        CreateCustomCommand(StrL(""), CmdViewWithExternalViewer, args, ev->name, ev->key);
    }
}

// A command per zoom level the zoom buttons step through, in the same order, so
// the toolbar's zoom drop-down can offer every step. Most of the built-in levels
// have no command of their own; those get a CmdZoomCustom with the level as its
// argument, the same as the ZoomLevels ones.
static Vec<int> gZoomStepCmdIds;

Vec<int>* GetZoomStepCmdIds() {
    return &gZoomStepCmdIds;
}

static void CreateZoomCommands() {
    auto* prefs = gSettings;
    delete prefs->zoomLevelsCmdIds;
    prefs->zoomLevelsCmdIds = nullptr;
    VecReset(gZoomStepCmdIds);

    int n = len(*prefs->zoomLevels);
    if (n > 0) {
        // ZoomLevels replaces the built-in levels, for the buttons too
        Vec<int>* cmdIds = new Vec<int>();
        VecReserve(*cmdIds, n);
        prefs->zoomLevelsCmdIds = cmdIds;
        for (int i = 0; i < n; i++) {
            float zoomLevel = (*prefs->zoomLevels)[i];
            CommandArg* arg = NewFloatArg(kCmdArgLevel, zoomLevel);
            auto* cmd = CreateCustomCommand(StrL("CmdZoomCustom"), CmdZoomCustom, arg);
            VecInsertAt(*cmdIds, i, cmd->id);
            VecAppend(gZoomStepCmdIds, cmd->id);
        }
        return;
    }
    float* levels = GetDefaultZoomLevels(&n);
    for (int i = 0; i < n; i++) {
        // the ones the Zoom menu already has a command for keep it, so they
        // keep their shortcut and don't turn into a second, identical command
        int cmdId = CmdIdFromVirtualZoom(levels[i]);
        if (cmdId == CmdZoomCustom) {
            CommandArg* arg = NewFloatArg(kCmdArgLevel, levels[i]);
            cmdId = CreateCustomCommand(StrL("CmdZoomCustom"), CmdZoomCustom, arg)->id;
        }
        VecAppend(gZoomStepCmdIds, cmdId);
    }
}

// Every entry in the Shortcuts section is its own thing: it has its own Name,
// its own Key and possibly its own toolbar button. Two entries must therefore
// never share a CustomCommand or command id: the toolbar identifies a button
// (and its tooltip) by command id, so with duplicate ids all but one of the
// buttons ends up without a working tooltip (#5869).
//
// CreateCommandFromDefinition caches by definition string and may return a
// command that keeps its original id (no args). Always CloneCustomCommand so
// each shortcut gets a unique id with its name/key packed into the allocation.
static void CreateCustomShortcuts() {
    for (Shortcut* shortcut : *gSettings->shortcuts) {
        auto* base = CreateCommandFromDefinition(shortcut->cmd);
        if (!base) {
            continue;
        }
        auto* cmd = CloneCustomCommand(base, shortcut->name, shortcut->key);
        shortcut->cmdId = cmd->id;
    }
}

/* Caller needs to CleanUpSettings() */
void ApplySettingsToOpenWindows() {
    if (gSettings) {
        setMinMax(gSettings->saveMemory, 0, 100);
        AtomicIntSet(&gSaveMemory, gSettings->saveMemory);
        ApplyLineWeightSettings();
    }
#if !defined(SUMATRA_NG)
    for (MainWindow* win : gWindows) {
        // WindowMargin / PageSpacing are copied into DisplayModel at SetUiDpi;
        // pick up the reloaded prefs before the relayout below (issue #6018)
        if (DisplayModel* dm = win->AsFixed()) {
            int dpi = win->frameDpi > 0 ? win->frameDpi : DpiGetForHwnd(win->hwndFrame);
            dm->SetUiDpi(dpi);
        }
        ApplyMenuBarVisibility(win);
        // LoadSettings re-creates custom commands (themes, external viewers,
        // selection handlers, shortcuts) with fresh command ids. Menus still
        // hold the old ids unless rebuilt - without this, e.g. "Set Theme ..."
        // does nothing until restart (issue #5822).
        RebuildMenuBarForWindow(win);
        ReCreateToolbar(win);
        ToolbarUpdateStateForWindow(win, true);
        UpdateFindbox(win);
        // force the relayout: toolbar size/font are not part of the layout
        // state snapshot (see issue #5136), and repaint the toolbar after it
        ScheduleUiUpdate(win, kUiForceRelayout | kUiToolbarDirty | kUiTabsDirty);
        for (WindowTab* tab : win->Tabs()) {
            UpdateTabPageText(tab);
        }
        win->RedrawAll(true);
    }
#else
    ApplySettingsToWindowsUi();
#endif
    ReRegisterGlobalHotkeys();
}

TabState* CloneTabState(const TabState* src) {
    TabState* dst = (TabState*)AllocStruct<TabState>();
    str::ReplaceWithCopy(&dst->filePath, src->filePath);
    str::ReplaceWithCopy(&dst->tabName, src->tabName);
    str::ReplaceWithCopy(&dst->displayMode, src->displayMode);
    str::ReplaceWithCopy(&dst->pageNo, src->pageNo);
    str::ReplaceWithCopy(&dst->zoom, src->zoom);
    dst->rotation = src->rotation;
    dst->scrollPos = src->scrollPos;
    str::ReplaceWithCopy(&dst->splitView, src->splitView);
    dst->showToc = src->showToc;
    str::ReplaceWithCopy(&dst->sidebarView, src->sidebarView);
    dst->tocState = new Vec<int>(*src->tocState);
    dst->group = src->group;
    str::ReplaceWithCopy(&dst->groupName, src->groupName);
    str::ReplaceWithCopy(&dst->groupColor.s, src->groupColor.s);
    dst->groupCollapsed = src->groupCollapsed;
    dst->columns = src->columns;
    dst->automaticColumns = src->automaticColumns;
    return dst;
}

// session snapshot loaded at startup. Also the source of state for re-saving
// not-yet-loaded (lazy) tabs, kept mirroring the live session by
// SyncInitialSessionData() so it never carries closed-window entries.
Vec<SessionData*>* gInitialSessionData = nullptr;
// bumped when gInitialSessionData is rebuilt, freeing its SessionData
int gInitialSessionDataGen = 0;

#if defined(SUMATRA_NG)
// The ng shell installs the window session save hook. Console tools also link
// this settings module and have no windows.
void (*gRememberSessionStateFn)() = nullptr;
#endif

// Session state and string forms of parsed values, ready to serialize.
static void SyncSettingsForSerialize() {
    RestoreEnforcedSettings();
    // Advanced Settings and the command palette change only the modes
    SyncLegacyToolbarSettings();
#if defined(SUMATRA_NG)
    // update display states for all tabs, then snapshot the session
    if (gRememberSessionStateFn) {
        gRememberSessionStateFn();
    }
#else
    SaveWindowSessionState();
#endif

    // remove entries which should (no longer) be remembered
    FileHistoryPurge(!gSettings->rememberStatePerDocument);
    // update display mode and zoom fields from internal values.
    // "page aspect" is not a DisplayMode enum value — keep the string.
    if (!IsPageAspectDisplayMode(gSettings->defaultDisplayMode)) {
        str::ReplaceWithCopy(&gSettings->defaultDisplayMode, DisplayModeToString(gSettings->defaultDisplayModeEnum));
    }
    ZoomToString(&gSettings->defaultZoom, gSettings->defaultZoomFloat, nullptr);
    if (gSettings->imageUI.defaultZoomFloat != 0) {
        ZoomToString(&gSettings->imageUI.defaultZoom, gSettings->imageUI.defaultZoomFloat, nullptr);
    }
    if (gSettings->comicBookUI.defaultZoomFloat != 0) {
        ZoomToString(&gSettings->comicBookUI.defaultZoom, gSettings->comicBookUI.defaultZoomFloat, nullptr);
    }
}

// called whenever global preferences change or a file is
// added or removed from the file history (in order to keep
// the list of recently opened documents in sync)
// force: Open Settings File. -for-testing and exit skip every other save.
static bool SaveSettings(bool force) {
    gSaveSettingsPending = false;
    if (!force && gForTesting) {
        // started with -for-testing for ad-hoc testing: don't modify
        // the settings of the tester
        return true;
    }
    if (!force && gDontSaveSettings) {
        // if we are exiting the application by File->Exit,
        // OnMenuExit will have called SaveSettings() already
        // and we skip the call here to avoid saving incomplete session info
        // (because some windows might have been closed already)
        return true;
    }

    // don't save preferences without the proper permission
    if (!HasPermission(Perm::SavePreferences)) {
        return false;
    }
    logf("SaveSettings\n");
    SyncSettingsForSerialize();

    TempStr path = GetSettingsPathTemp();
    ReportIf(len(path) == 0);
    if (len(path) == 0) {
        return false;
    }
    LOG_UI_BLOCKING_OP("SaveSettings '%s'", path);
    // startup save is skipped under -for-testing, so the file can be missing
    // while these bytes still match the last in-memory snapshot
    bool missing = !file::Exists(path);
    TempStr prevPrefs = file::ReadFileWithArena(path, GetTempArena());
    Str prefs = SerializeSettings(gSettings, prevPrefs, SerializeOpt::All);
    AutoCall freePrefs((void (*)(Str))str::Free, prefs);
    ReportIf(len(prefs) == 0);
    if (len(prefs) == 0) {
        return false;
    }
    CrashHandlerSetSettings(gSettings);

    if (!missing && (IsLastSavedPrefs(prefs) || (prevPrefs.len == prefs.len && str::Eq(prefs, prevPrefs)))) {
        RememberLastSavedPrefs(prefs);
#if defined(SUMATRA_NG) && OS_WASM
        WasmPersistSettings(WasmSaveRequest::Retry);
#endif
        return true;
    }

    WatchedFileSetIgnore(gWatchedSettingsFile, true);
    bool ok = WriteSettingsFile(path, prefs);
    if (ok) {
        RememberLastSavedPrefs(prefs);
        gSettings->lastPrefUpdate = file::GetModificationTime(path);
#if defined(SUMATRA_NG)
#if OS_WASM
        // the settings directory is MEMFS; a write only outlives the tab once
        // it is copied back to OPFS
        WasmPersistSettings();
#endif
#endif
    }
    WatchedFileSetIgnore(gWatchedSettingsFile, false);
    return ok;
}

static bool SaveSettings() {
    return SaveSettings(false);
}

static void SaveSettingsPosted() {
    if (!gSaveSettingsPending) {
        return;
    }
    gSaveSettingsPending = false;
    SaveSettings();
}

void ScheduleSaveSettings() {
    RestoreEnforcedSettings();
    if (gSaveSettingsPending || gForTesting || gDontSaveSettings) {
        return;
    }
    if (!HasPermission(Perm::SavePreferences)) {
        return;
    }
    gSaveSettingsPending = true;
    auto fn = MkFunc0Void(SaveSettingsPosted);
    uitask::Post(fn, "SaveSettings");
}

// Last-window close and process exit cannot wait for the uitask:
// ShowWindow(SW_HIDE) can tear the window down first, and a fast
// ExitProcess never drains the queue.
void FlushScheduledSaveSettings() {
    if (!gSaveSettingsPending) {
        return;
    }
    SaveSettings();
}

// Settings aren't written on every change; this gets the current state, including
// the session, into the file. Still honors -for-testing and restricted use.
void SaveSettingsNow() {
    SaveSettings();
}

// An installation policy is independent of the writable settings directory.
// Keep only offsets across reloads: the collected names are temporary strings.
struct EnforcedField {
    int offset;
    SettingType type;
};

static Vec<EnforcedField> gEnforcedFields;
static Settings* gPersonalValues = nullptr;
static Settings* gPolicyValues = nullptr;

TempStr EnforcedSettingsPathTemp() {
    return GetPathInExeDirTemp(StrL("SumatraPDF-settings-enforced.txt"));
}

bool IsSettingEnforced(int offset) {
    for (const auto& field : gEnforcedFields) {
        if (field.offset == offset) {
            return true;
        }
    }
    return false;
}

bool IsSettingEnforced(const void* ptr) {
    return gSettings && ptr && IsSettingEnforced((int)((const u8*)ptr - (const u8*)gSettings));
}

// Only a serialization snapshot borrows strings. The two persistent copies
// own their strings independently of the live settings and of one another.
static void CopyPolicyFields(Settings* dst, const Settings* src, bool borrow = false) {
    for (const auto& field : gEnforcedFields) {
        u8* d = (u8*)dst + field.offset;
        const u8* s = (const u8*)src + field.offset;
        switch (field.type) {
            case SettingType::Bool:
                *(bool*)d = *(const bool*)s;
                break;
            case SettingType::Float:
                *(float*)d = *(const float*)s;
                break;
            case SettingType::Int:
                *(int*)d = *(const int*)s;
                break;
            case SettingType::String:
            case SettingType::Color: {
                Str* value = field.type == SettingType::Color ? &((ParsedColor*)d)->s : (Str*)d;
                Str from = field.type == SettingType::Color ? ((const ParsedColor*)s)->s : *(const Str*)s;
                if (borrow) {
                    *value = from;
                } else if (!str::Eq(*value, from)) {
                    str::ReplaceWithCopy(value, from);
                    if (field.type == SettingType::Color) {
                        ((ParsedColor*)d)->wasParsed = false;
                    }
                }
                break;
            }
            default:
                ReportIf(true);
        }
    }
}

void RestoreEnforcedSettings() {
    if (gPolicyValues && gSettings) {
        CopyPolicyFields(gSettings, gPolicyValues);
    }
}

static void ClearEnforcedSettings() {
    VecReset(gEnforcedFields);
    DeleteSettings(gPersonalValues);
    DeleteSettings(gPolicyValues);
    gPersonalValues = gPolicyValues = nullptr;
}

static void LoadEnforcedSettings() {
#if OS_WIN && !defined(SUMATRA_NG)
    TempStr data = file::ReadFileWithArena(EnforcedSettingsPathTemp(), GetTempArena());
    if (!len(data)) {
        return;
    }
    SquareTreeNode* root = ParseSquareTree(data);
    if (!root) {
        return;
    }
    Vec<SettingField> fields;
    CollectSettingFields(fields, true);
    for (const auto& sf : fields) {
        if (sf.field->type == SettingType::Compact) {
            continue;
        }
        Str value = root->GetValue(sf.path);
        if (str::IsNull(value)) {
            continue;
        }
        if (!gPolicyValues) {
            gPolicyValues = NewSettings({});
            gPersonalValues = NewSettings({});
        }
        VecAppend(gEnforcedFields, EnforcedField{sf.offset, sf.field->type});
        DeserializeSettingField(*sf.field, (u8*)gPolicyValues + sf.offset - sf.field->offset, value);
    }
    delete root;
    if (gPolicyValues) {
        CopyPolicyFields(gPersonalValues, gSettings);
        RestoreEnforcedSettings();
    }
#endif
}

bool LoadSettings() {
    ReportIf(gSettings);

    auto timeStart = TimeGet();

    Settings* gprefs = nullptr;
    TempStr settingsPath = GetSettingsPathTemp();
    bool settingsMigrated = false;
    {
        bool usedBackup = false;
        Str prefsData = len(gInMemoryPrefs) > 0 ? gInMemoryPrefs : ReadSettingsFileOrBackup(settingsPath, &usedBackup);
        gInMemoryPrefs = {};

        gSettings = NewSettings(prefsData);
        ReportIf(!gSettings);
        gprefs = gSettings;
        settingsMigrated = MigrateDocumentColorsFollowThemeSetting(prefsData);
        settingsMigrated |= MigrateUiSettings(prefsData, file::Exists(settingsPath));
        settingsMigrated |= MigrateLegacyFileTime(&gSettings->timeOfLastUpdateCheck);
        // the settings file is still empty or cut short: write the restored settings to it
        settingsMigrated |= usedBackup;
        if (!usedBackup) {
            RememberLastSavedPrefs(prefsData);
        }
        str::Free(prefsData);
    }
    LoadEnforcedSettings();
    if (MigrateRenamedThemeNames()) {
        // the file still named a theme we dropped; save so it stops doing that
        settingsMigrated = true;
    }

    // takes effect for PDFs loaded after this (startup, and on settings reload)
    EngineMupdfSetDisableJavaScript(gSettings->disableJavaScript);
    EngineMupdfSetAllowExternalImages(gSettings->allowExternalImages);
    EngineMupdfSetAutoHeadingToc(gSettings->autoGenerateTOC);
    auto authorVisibility =
        gSettings->showAnnotationAuthorInTooltip ? AnnotAuthorVisibility::Show : AnnotAuthorVisibility::Hide;
    EngineMupdfSetAnnotAuthorInTooltip(authorVisibility);
    SetEngineeringDrawingEnhanceMode(gSettings->engineeringDrawingEnhance);
    ExplorerQuickLookApplyFromSettings();

    if (trans::ValidateLangCode(gprefs->uiLanguage)) {
        SetCurrentLang(gprefs->uiLanguage);
    } else {
        // guess the ui language on first start. Tests check English text, so
        // they don't follow the Windows language unless they set UiLanguage
        str::ReplaceWithCopy(&gprefs->uiLanguage, gForTesting ? StrL("en") : trans::DetectUserLang());
    }

    gprefs->lastPrefUpdate = file::GetModificationTime(settingsPath);
    // make sure that zoom levels are in the order expected by DisplayModel
    VecSort(*gprefs->zoomLevels, cmpFloat);
    while (len(*gprefs->zoomLevels) > 0 && (*gprefs->zoomLevels)[0] < kZoomMin) {
        VecRemoveAt(*gprefs->zoomLevels, 0);
    }
    while (len(*gprefs->zoomLevels) > 0 && VecLast(*gprefs->zoomLevels) > kZoomMaxAllowed) {
        VecPop(*gprefs->zoomLevels);
    }
    // the largest level the user listed is the largest zoom we allow (issue
    // #1195). Must come before any zoom is parsed, as it decides which are valid
    kZoomMax = kZoomMaxDefault;
    if (len(*gprefs->zoomLevels) > 0) {
        kZoomMax = std::max(kZoomMax, VecLast(*gprefs->zoomLevels));
    }

    gprefs->defaultDisplayModeEnum = DisplayModeFromString(gprefs->defaultDisplayMode, DisplayMode::Automatic);
    gprefs->defaultZoomFloat = ZoomFromString(gprefs->defaultZoom, kZoomActualSize);
    ReportIf(!IsValidZoom(gprefs->defaultZoomFloat));
    if (gprefs->imageUI.defaultZoom) {
        gprefs->imageUI.defaultZoomFloat = ZoomFromString(gprefs->imageUI.defaultZoom, 0);
    }
    if (gprefs->comicBookUI.defaultZoom) {
        gprefs->comicBookUI.defaultZoomFloat = ZoomFromString(gprefs->comicBookUI.defaultZoom, 0);
    }

    int week = GetWeekCount();
    i64 weekDiff = (i64)week - gprefs->openCountWeek;
    gprefs->openCountWeek = week;
    // Age the count by cutting it in half for each elapsed week.
    for (FileState* fs : *gprefs->fileStates) {
        setMin(fs->openCount, 0);
        if (weekDiff >= 31) {
            fs->openCount = 0;
        } else if (weekDiff > 0) {
            fs->openCount >>= (int)weekDiff;
        }
    }

    // sanitize WindowMargin and PageSpacing values
    // https://github.com/sumatrapdfreader/sumatrapdf/issues/1899
    ClampNonNegative(gprefs->fixedPageUI.windowMargin);
    ClampNonNegative(gprefs->comicBookUI.windowMargin);
    ClampNonNegative(gprefs->fixedPageUI.pageSpacing);
    ClampNonNegative(gprefs->comicBookUI.pageSpacing);
    // 0 means "not set, use system DPI"; users have been seen setting -1,
    // which would propagate as a negative DPI and break zoom calculations
    setMin(gprefs->customScreenDPI, 0);
    setMin(gprefs->tabWidth, 60);
    setMin(gprefs->sidebarDx, 0);
    setMin(gprefs->tocDy, 0);
    setMin(gprefs->treeFontSize, 0);
    if (gprefs->toolbarSize == 0) {
        gprefs->toolbarSize = 18; // same as the ToolbarSize default in gen-settings.ts
    }
    setMinMax(gprefs->toolbarSize, 8, 64);
    setMinMax(gprefs->annotations.freeTextOpacity, 0, 100);
    setMinMax(gprefs->saveMemory, 0, 100);

    if (SeqStrIndexIS(gScrollbarModeNames, gprefs->scrollbars) < 0) {
        str::ReplaceWithCopy(&gprefs->scrollbars, StrL("windows"));
    }

    SyncLegacyToolbarSettings();

    if (SeqStrIndexIS(gToolbarPositionNames, gprefs->toolbarPosition) < 0) {
        str::ReplaceWithCopy(&gprefs->toolbarPosition, StrL("top"));
    }

    if (len(gprefs->treeFontName) == 0) {
        str::ReplaceWithCopy(&gprefs->treeFontName, StrL("automatic"));
    }

    // drop file states without a path: they can't be opened, found by path
    // or shown as a thumbnail, so they're useless and would render as blank
    // thumbnails on the home page
    {
        Vec<FileState*>* fileStates = gprefs->fileStates;
        for (int i = len(*fileStates) - 1; i >= 0; i--) {
            FileState* fs = (*fileStates)[i];
            if (len(fs->filePath) == 0) {
                VecRemoveAt(*fileStates, i);
                DeleteFileState(fs);
            }
        }
    }
    FileHistorySetStates(gprefs->fileStates);
    {
        Str fontName = EbookFontNameFromSetting(gprefs->eBookUI.fontName);
        if (len(fontName) == 0) {
            fontName = StrL("Georgia");
        }
        float fontSize = gprefs->eBookUI.fontSize;
        if (fontSize <= 0) {
            fontSize = 8.f;
        }
        SetDefaultEbookFont(fontName, fontSize);
        SetDefaultChmFont(EbookFontNameFromSetting(gprefs->chmUI.fontName));
        auto& md = gprefs->markdownUI;
        auto& html = gprefs->htmlUI;
        SetWebDocStyles({md.fontName, md.fontSize, md.lineSpacing, md.maxContentWidth, md.preserveLineBreaks},
                        {html.fontName, html.fontSize, html.lineSpacing});
    }

#if !defined(SUMATRA_NG)
    ResetCachedFonts();
#endif

    // re-create commands
    FreeCustomCommands();
    // Note: some are also created in ReCreateSumatraAcceleratorTable()
    CreateZoomCommands();
    CreateThemeCommands();
    CreateMouseModeCommands();
    CreateToolbarModeCommands();
    CreateColumnMenuCommands();
    CreateExternalViewersCommands();
    CreateSelectionHandlerCommands();
    CreateTextSnippetCommands();
    CreateStampCommands();
    CreateCustomShortcuts();

    // re-create accelerators
    FreeAcceleratorTables();
    CreateSumatraAcceleratorTable();

    SetCurrentThemeFromSettings();
    ApplySettingsToOpenWindows();
    bool readAloudVoiceCleared = ApplyReadAloudVoiceFromSettings();

    if (gPolicyValues) {
        // Keep validated values, including normalized zoom and language.
        CopyPolicyFields(gPolicyValues, gSettings);
    }

    bool needsSave = !file::Exists(settingsPath) || readAloudVoiceCleared || settingsMigrated;
    if (needsSave) {
        SaveSettings();
    }

    CrashHandlerSetSettings(gSettings);

    logf("LoadSettings('%s') took %.2f ms\n", settingsPath, TimeSinceInMs(timeStart));
    return true;
}

// refresh the preferences when a different SumatraPDF process saves them
// or if they are edited by the user using a text editor
#if !defined(SUMATRA_NG)
// a reload that waits for document load threads to finish
static bool gReloadDeferred = false;
static bool gReloadDeferredForce = false;

#endif
static void ReloadSettings(bool force = false) {
#if !defined(SUMATRA_NG)
    // load threads read gSettings and file history; freeing them under a
    // running load crashed LoadDocumentAsync
    if (AreLoadThreadsActive()) {
        gReloadDeferred = true;
        gReloadDeferredForce |= force;
        return;
    }

#endif
    TempStr settingsPath = GetSettingsPathTemp();
    if (len(gInMemoryPrefs) == 0 && !file::Exists(settingsPath)) {
        return;
    }

    // make sure that the settings file is readable - else wait
    // a short while to prevent accidental data loss
    // this is triggered when e.g. saving the file with VS Code
    bool ok = len(gInMemoryPrefs) > 0;
    Str prefsData{};
    for (int i = 0; !ok && i < 5; i++) {
        str::Free(prefsData);
        prefsData = file::ReadFile(settingsPath);
        if (prefsData.len > 0) {
            ok = true;
            break;
        }
        logf("ReloadSettings: failed to load '%s', i=%d\n", settingsPath, i);
        SleepInMs(200);
    }
    if (!ok) {
        str::Free(prefsData);
        return;
    }

    if (!force && IsLastSavedPrefs(prefsData)) {
        if (gSettings) {
            gSettings->lastPrefUpdate = file::GetModificationTime(settingsPath);
        }
        str::Free(prefsData);
        return;
    }

    FILETIME time = file::GetModificationTime(settingsPath);
    if (!force && gSettings && FileTimeEq(time, gSettings->lastPrefUpdate)) {
        str::Free(prefsData);
        return;
    }
    str::Free(prefsData);

    TempStr uiLanguage = str::DupTemp(gSettings->uiLanguage);
    TempStr thumbnailsType = str::DupTemp(gSettings->thumbnailsType);

    // FileState* in the cache and chrome die with CleanUpSettings()
    // (crash 8c34d7eda). LoadSettings() rebuilds both; do not destroy after.
    HomePageInvalidateLayoutCache();
#if !defined(SUMATRA_NG)
    for (MainWindow* win : gWindows) {
        if (win->IsCurrentTabAbout()) {
            win->DeleteToolTip();
            HomePageDestroyChrome(win);
        }
    }
#endif

    FileHistorySetStates(nullptr);
    // no cache trim until LoadSettings() restores it: reading the file
    // allocates and the trim's canFree callbacks read gSettings
    AtomicIntSet(&gSaveMemory, 0);
    CleanUpSettings();

    ok = LoadSettings();
    ReportIf(!ok || !gSettings);

    if (!str::Eq(uiLanguage, gSettings->uiLanguage)) {
        // LoadSettings() already made it the current language
        RefreshUIForLanguage();
    }

    ReloadSettingsUpdateWindows();

    UpdateDocumentColors();
    UpdateFixedPageScrollbarsVisibility();
#if defined(SUMATRA_NG)
    ReRegisterGlobalHotkeys();
#endif
    if (!str::EqI(thumbnailsType, gSettings->thumbnailsType)) {
        OnThumbnailsTypeChanged();
    }
}

void CleanUpSettings() {
    ClearEnforcedSettings();
    DeleteSettings(gSettings);
    gSettings = nullptr;
}

void ForceReloadSettings() {
    bool canSave = !gForTesting && !gDontSaveSettings && HasPermission(Perm::SavePreferences);
    if (canSave) {
        // a pending scheduled save must reach the file before we re-read it
        FlushScheduledSaveSettings();
        ReloadSettings(true);
        return;
    }

    // the file won't get the change (-for-testing, restricted): reload it from memory
    SyncSettingsForSerialize();
    TempStr prevPrefs = file::ReadFileWithArena(GetSettingsPathTemp(), GetTempArena());
    str::Free(gInMemoryPrefs);
    gInMemoryPrefs = SerializeSettings(gSettings, prevPrefs, SerializeOpt::All);
    ReloadSettings(true);
}

#if !defined(SUMATRA_NG)
void ReloadDeferredSettings() {
    if (!gReloadDeferred || AreLoadThreadsActive()) {
        return;
    }
    bool force = gReloadDeferredForce;
    gReloadDeferred = false;
    gReloadDeferredForce = false;
    ReloadSettings(force);
}
#endif

static void ReloadSettingsFromWatcher() {
    ReloadSettings(false);
}

static void SchedulePrefsReload() {
    auto fn = MkFunc0Void(ReloadSettingsFromWatcher);
    uitask::Post(fn, "TaskReloadSettings");
}

// Write the file when it does not exist yet, then open it in the default
// .txt app (ShellExecute on Windows, open / xdg-open on macOS and Linux).
void OpenSettingsFile() {
    if (!CanAccessDisk()) {
        return;
    }
    TempStr path = GetSettingsPathTemp();
    if (len(path) == 0) {
        return;
    }
    if (!file::Exists(path)) {
        if (!SaveSettings(true) || !file::Exists(path)) {
            logf("OpenSettingsFile: could not create '%s'\n", path);
            return;
        }
        // subscribe failed at startup because the file was not there yet
        if (!gWatchedSettingsFile) {
            RegisterSettingsForFileChanges();
        }
    }
    LaunchFileIfExists(path);
}

void RegisterSettingsForFileChanges() {
    if (!HasPermission(Perm::SavePreferences)) {
        return;
    }

    ReportIf(gWatchedSettingsFile); // only call me once
    TempStr path = GetSettingsPathTemp();
    auto fn = MkFunc0Void(SchedulePrefsReload);
    gWatchedSettingsFile = FileWatcherSubscribe(path, fn, true);
}

void UnregisterSettingsForFileChanges() {
    FileWatcherUnsubscribe(gWatchedSettingsFile);
    gWatchedSettingsFile = nullptr;
}

constexpr int kMinFontSize = 9;

// Annotations.PopupFontSize, used as-is at every dpi; 0 when not set
int GetAnnotPopupFontSize() {
    int fntSize = gSettings->annotations.popupFontSize;
    return fntSize >= kMinFontSize ? fntSize : 0;
}

// UIFontSize; 0 when not set and the platform's default applies
int GetUserUiFontSize() {
    int fntSize = gSettings->uIFontSize;
    return fntSize >= kMinFontSize ? fntSize : 0;
}

// TreeFontSize, else UIFontSize; 0 when neither is set
int GetUserTreeFontSize() {
    int fntSize = gSettings->treeFontSize;
    return fntSize >= kMinFontSize ? fntSize : GetUserUiFontSize();
}

#if !defined(SUMATRA_NG)
// metrics for an explicit DPI (system dpi when GetNonClientMetricsForDpi fails)
static void GetNonClientMetricsForDpiValue(int dpi, NONCLIENTMETRICS* ncm) {
    if (dpi <= 0) {
        dpi = 96;
    }
    if (!GetNonClientMetricsForDpi(dpi, ncm)) {
        ncm->cbSize = sizeof(*ncm);
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(*ncm), ncm, 0);
    }
}

// Font size follows the current layout DPI (dpiX/dpiY), so UI text scales
// when a window is moved to a monitor with a different scale factor.
// A user-set UIFontSize is used as-is at every dpi.
int GetAppMenuFontSizeForDpi(int dpi) {
    if (gSettings->uIFontSize >= kMinFontSize) {
        return gSettings->uIFontSize;
    }
    NONCLIENTMETRICS ncm{};
    GetNonClientMetricsForDpiValue(dpi, &ncm);
    return std::abs(ncm.lfMenuFont.lfHeight);
}

int GetAppFontSizeForDpi(int dpi) {
    auto fntSize = gSettings->uIFontSize;
    if (fntSize < kMinFontSize) {
        // match the menu font so tabs/toolbar text scale like native menus
        fntSize = GetAppMenuFontSizeForDpi(dpi);
    }
    return fntSize;
}

int GetAppFontSize() {
    return GetAppFontSizeForDpi(DpiGet());
}

PlatformFont* GetAppFontForDpi(int dpi) {
    UiFontsAtDpi* fonts = GetUiFontsAtDpi(dpi);
    if (fonts->appFont) {
        return fonts->appFont;
    }
    fonts->appFont = GetUserGuiFont(StrL("auto"), GetAppFontSizeForDpi(dpi));
    return fonts->appFont;
}

PlatformFont* GetAppFont() {
    return GetAppFontForDpi(DpiGet());
}

constexpr int kMinBiggerFontSize = 14;

// if user provided font size, we use that
// otherwise we return 1.2x of default font size but no smaller than 14
static int GetAppBiggerFontSizeForDpi(int dpi) {
    int fntSize = gSettings->uIFontSize;
    if (fntSize < kMinFontSize) {
        fntSize = GetAppMenuFontSizeForDpi(dpi);
        fntSize = (fntSize * 12) / 10;
        fntSize = std::max(fntSize, kMinBiggerFontSize);
    }
    return fntSize;
}

PlatformFont* GetAppBiggerFontForDpi(int dpi) {
    UiFontsAtDpi* fonts = GetUiFontsAtDpi(dpi);
    if (fonts->biggerAppFont) {
        return fonts->biggerAppFont;
    }
    fonts->biggerAppFont = GetUserGuiFont({}, GetAppBiggerFontSizeForDpi(dpi));
    return fonts->biggerAppFont;
}

PlatformFont* GetAppBiggerFont() {
    return GetAppBiggerFontForDpi(DpiGet());
}

PlatformFont* GetAnnotPopupFontForDpi(int dpi) {
    int fntSize = GetAnnotPopupFontSize();
    if (fntSize == 0) {
        return GetAppFontForDpi(dpi);
    }
    return GetUserGuiFont(StrL("auto"), fntSize);
}

PlatformFont* GetAppTreeFontExForDpi(int dpi, bool bold, bool italic) {
    int idx = (bold ? 1 : 0) | (italic ? 2 : 0);
    UiFontsAtDpi* fonts = GetUiFontsAtDpi(dpi);
    if (fonts->treeFontEx[idx]) {
        return fonts->treeFontEx[idx];
    }
    int fntSize = gSettings->treeFontSize;
    if (fntSize < kMinFontSize) {
        fntSize = gSettings->uIFontSize;
    }
    if (fntSize < kMinFontSize) {
        fntSize = GetAppMenuFontSizeForDpi(dpi);
    }
    Str fntNameUser = gSettings->treeFontName;
    fonts->treeFontEx[idx] = GetUserGuiFontEx(fntNameUser, fntSize, bold, italic);
    return fonts->treeFontEx[idx];
}

PlatformFont* GetAppTreeFontForDpi(int dpi) {
    return GetAppTreeFontExForDpi(dpi, false, false);
}

PlatformFont* GetAppTreeFont() {
    return GetAppTreeFontEx(false, false);
}

PlatformFont* GetAppTreeFontEx(bool bold, bool italic) {
    return GetAppTreeFontExForDpi(DpiGet(), bold, italic);
}

PlatformFont* GetAppSidebarLabelFontForDpi(int dpi) {
    UiFontsAtDpi* fonts = GetUiFontsAtDpi(dpi);
    if (fonts->sidebarLabelFont) {
        return fonts->sidebarLabelFont;
    }
    fonts->sidebarLabelFont = GetUserGuiFontEx({}, GetAppBiggerFontSizeForDpi(dpi), true, false);
    return fonts->sidebarLabelFont;
}

PlatformFont* GetAppSidebarLabelFont() {
    return GetAppSidebarLabelFontForDpi(DpiGet());
}

// Use a single face for the translated label and its Latin access key. Some
// system menu fonts fall back to much smaller glyphs for these scripts (#6735).
static Str PreferredMenuFont(Str lang) {
    if (str::Eq(lang, StrL("am")) || str::Eq(lang, StrL("he")) || str::Eq(lang, StrL("ka"))) {
        return StrL("Segoe UI");
    }
    if (str::Eq(lang, StrL("mm"))) {
        return StrL("Myanmar Text");
    }
    if (str::Eq(lang, StrL("th"))) {
        return StrL("Leelawadee UI");
    }
    if (str::Eq(lang, StrL("bn")) || str::Eq(lang, StrL("hi")) || str::Eq(lang, StrL("ml")) ||
        str::Eq(lang, StrL("ne")) || str::Eq(lang, StrL("pa")) || str::Eq(lang, StrL("sat")) ||
        str::Eq(lang, StrL("si")) || str::Eq(lang, StrL("ta"))) {
        return StrL("Nirmala UI");
    }
    return {};
}

PlatformFont* GetAppMenuFontForDpi(int dpi) {
    Str face = PreferredMenuFont(trans::GetCurrentLangCode());
    if (len(face) > 0) {
        // GDI silently substitutes another face when the requested font is missing.
        auto* font = GetUserGuiFont(face, GetAppMenuFontSizeForDpi(dpi));
        AutoReleaseDC dc(nullptr);
        if (font && dc) {
            ScopedSelectFont selected(dc, font->GetHFont());
            WCHAR actual[LF_FACESIZE]{};
            if (GetTextFaceW(dc, dimof(actual), actual) && str::EqI(ToUtf8Temp(WStr(actual)), face)) {
                return font;
            }
        }
    }
    UiFontsAtDpi* fonts = GetUiFontsAtDpi(dpi);
    if (fonts->appMenuFont) {
        return fonts->appMenuFont;
    }
    NONCLIENTMETRICS ncm{};
    GetNonClientMetricsForDpiValue(dpi, &ncm);
    int fntSize = GetAppMenuFontSizeForDpi(dpi);
    ncm.lfMenuFont.lfHeight = -fntSize;
    fonts->appMenuFont = GetPlatformFont(CreateFontIndirectW(&ncm.lfMenuFont));
    return fonts->appMenuFont;
}

PlatformFont* GetAppMenuFont() {
    return GetAppMenuFontForDpi(DpiGet());
}

bool IsMenuFontSizeDefault() {
    auto fntSize = gSettings->uIFontSize;
    return fntSize < kMinFontSize;
}
#endif

TempStr ZoomLevelStr(float zoom) {
    if (zoom == kZoomFitPage) {
        return Tr("Fit Page");
    }
    if (zoom == kZoomFitWidth) {
        return Tr("Fit Width");
    }
    if (zoom == kZoomFitHeight) {
        return Tr("Fit Height");
    }
    if (zoom == kZoomFitContent) {
        return Tr("Fit Content");
    }
    if (zoom == kZoomFitVisible) {
        return Tr("Fit Visible");
    }
    if (zoom == kZoomShrinkToFit) {
        return Tr("Shrink to Fit");
    }
    if (zoom == kZoomFitByOrientation) {
        return Tr("Fit by Orientation");
    }
    if (zoom == 0 || !isfinite(zoom)) {
        return StrL("-");
    }
    return fmt("%.f%%", zoom);
}

// A zoom edit's text: one of levels by name, or a typed number clamped to the
// zoom range. Empty, unreadable or a 0 level gives fallback.
float ParseZoomText(Str text, const Vec<float>& levels, float fallback) {
    for (float z : levels) {
        if (str::EqI(text, ZoomLevelStrExact(z))) {
            return z == 0 ? fallback : z;
        }
    }
    if (len(text) == 0) {
        return fallback;
    }
    float zoom = (float)atof(CStrTemp(text));
    if (zoom == 0 || !isfinite(zoom)) {
        return fallback;
    }
    return limitValue(zoom, kZoomMin, kZoomMax);
}

// A level as a list of them should offer it: a fit mode by name, a percentage
// exactly. ZoomLevelStr() rounds, which is right for "Zoom: 137%" in the corner
// of the window but turns the 12.5% level into a row saying "12%".
TempStr ZoomLevelStrExact(float zoom) {
    if (zoom <= 0) {
        return ZoomLevelStr(zoom);
    }
    return fmt("%g%%", zoom);
}

// clang-format off
static float gZoomLevels[] = {
    kZoomFitPage,
    kZoomFitWidth,
    kZoomFitHeight,
    kZoomFitByOrientation,
    kZoomFitContent,
    kZoomFitVisible,
    kZoomShrinkToFit,
    6400.0,
    3200.0,
    1600.0,
    800.0,
    400.0,
    200.0,
    150.0,
    125.0,
    100.0,
    50.0,
    25.0,
    12.5,
    8.33f
};
static float gZoomLevelsChm[] = {
    800.0,
    400.0,
    200.0,
    150.0,
    125.0,
    100.0,
    50.0,
    25.0,
};
// clang-format on

// "#ff0000 #00ff00 ..." => list of colors. maxColors of 0 means no limit
void ParseColorList(Str s, Vec<Color>& out, int maxColors) {
    while (Str token = str::NextWord(s)) {
        if (maxColors != 0 && len(out) >= maxColors) {
            break;
        }
        ParsedColor parsed;
        ParseColor(parsed, token);
        if (parsed.parsedOk) {
            VecAppend(out, parsed.col);
        }
    }
}

TempStr SerializeColorList(const Vec<Color>& colors) {
    str::Builder buf;
    for (Color col : colors) {
        if (len(buf) > 0) {
            buf.AppendChar(' ');
        }
        buf.Append(SerializeColorTemp(col));
    }
    return ToStrTemp(buf);
}

// Fit/preset zoom values for the zoom combo (Settings) and Custom Zoom dialog.
void CollectZoomLevels(Vec<float>& out, bool forChm) {
    VecReset(out);
    auto* customZoomLevels = gSettings->zoomLevels;
    int n = customZoomLevels ? len(*customZoomLevels) : 0;
    if (n > 0) {
        if (!forChm) {
            for (int i = 0; i < 4; i++) {
                VecAppend(out, gZoomLevels[i]);
            }
        }
        float maxZoom = forChm ? 800 : kZoomMax;
        float minZoom = forChm ? 16 : kZoomMin;
        for (int i = 0; i < n; i++) {
            float zl = (*customZoomLevels)[n - i - 1]; // largest first
            if (zl >= minZoom && zl <= maxZoom) {
                VecAppend(out, zl);
            }
        }
        return;
    }
    float* zoomLevels = forChm ? gZoomLevelsChm : gZoomLevels;
    n = forChm ? dimofi(gZoomLevelsChm) : dimofi(gZoomLevels);
    for (int i = 0; i < n; i++) {
        VecAppend(out, zoomLevels[i]);
    }
}

Settings* gSettings = nullptr;

// leaves a user can edit by path: the scalar types and compact structs.
// Arrays, pointer sub-structs and internal fields are skipped
static void CollectSettingFieldsInStruct(Vec<SettingField>& out, const StructInfo* info, int baseOffset, Str prefix,
                                         bool forPolicy) {
    const char* fieldName = info->fieldNames;
    const char* fieldComment = info->fieldComments; // parallel to fieldNames
    for (u16 i = 0; i < info->fieldCount; i++) {
        const FieldInfo& field = info->fields[i];
        Str fname(fieldName);
        fieldName += len(fname) + 1;
        Str comment;
        if (fieldComment) {
            comment = Str(fieldComment);
            fieldComment += len(comment) + 1;
        }
        bool includeUpdateCheck = forPolicy && !len(prefix) && str::Eq(fname, StrL("CheckForUpdates"));
        if ((field.internal && !includeUpdateCheck) || field.secret || field.type == SettingType::Comment ||
            field.offset == (size_t)-1) {
            continue;
        }
        int offset = baseOffset + (int)field.offset;
        TempStr path = len(prefix) > 0 ? fmt("%s.%s", prefix, fname) : str::DupTemp(fname);
        switch (field.type) {
            case SettingType::Struct:
                CollectSettingFieldsInStruct(out, (const StructInfo*)field.value, offset, path, forPolicy);
                break;
            case SettingType::Bool:
            case SettingType::Int:
            case SettingType::Float:
            case SettingType::String:
            case SettingType::Color:
            case SettingType::Compact: {
                SettingField sf;
                sf.path = path;
                sf.comment = comment;
                sf.field = &field;
                sf.offset = offset;
                VecAppend(out, sf);
                break;
            }
            default:
                break;
        }
    }
}

void CollectSettingFields(Vec<SettingField>& out, bool forPolicy) {
    if (!gSettings) {
        return;
    }
    CollectSettingFieldsInStruct(out, &gSettingsInfo, 0, {}, forPolicy);
}

// the layout is fixed at compile time, so an offset stays valid across the
// reload that replaces gSettings
u8* SettingFieldPtr(int offset) {
    return (u8*)gSettings + offset;
}

// Walk setting metadata for the field matching name (case-insensitive leaf or
// full dotted path), whatever its type.
static bool FindSettingInStruct(const StructInfo* info, u8* base, Str prefix, Str name, SettingType* typeOut,
                                u8** ptrOut) {
    const char* fieldName = info->fieldNames;
    for (u16 i = 0; i < info->fieldCount; i++) {
        const FieldInfo& field = info->fields[i];
        Str fname(fieldName);
        fieldName += len(fname) + 1;
        if (field.type == SettingType::Comment || field.offset == (size_t)-1) {
            continue;
        }
        u8* fieldPtr = base + field.offset;
        TempStr path = len(prefix) > 0 ? fmt("%s.%s", prefix, fname) : str::DupTemp(fname);
        if (field.type == SettingType::Struct) {
            const auto* sub = (const StructInfo*)field.value;
            if (FindSettingInStruct(sub, fieldPtr, path, name, typeOut, ptrOut)) {
                return true;
            }
            continue;
        }
        if (str::EqI(fname, name) || str::EqI(path, name)) {
            *typeOut = field.type;
            *ptrOut = fieldPtr;
            return true;
        }
    }
    return false;
}

// Case-insensitive leaf or dotted path (e.g. "SelectionToolbar", "Fullscreen.ShowMenubar").
bool* FindSettingsBoolSetting(Str name) {
    if (!gSettings || len(name) == 0) {
        return nullptr;
    }
    SettingType type = SettingType::Comment;
    u8* p = nullptr;
    if (!FindSettingInStruct(&gSettingsInfo, (u8*)gSettings, {}, name, &type, &p) || type != SettingType::Bool) {
        return nullptr;
    }
    return (bool*)p;
}

void ToggleSettingsBool(bool* p) {
    if (!p || IsSettingEnforced(p)) {
        return;
    }
    *p = !*p;
    ScheduleSaveSettings();
    ApplySettingsToOpenWindows();
}

// the FieldInfo of a setting by case-insensitive leaf or dotted path
static const FieldInfo* FindSettingField(const StructInfo* info, Str prefix, Str name) {
    const char* fieldName = info->fieldNames;
    for (u16 i = 0; i < info->fieldCount; i++) {
        const FieldInfo& field = info->fields[i];
        Str fname(fieldName);
        fieldName += len(fname) + 1;
        if (field.type == SettingType::Comment || field.offset == (size_t)-1) {
            continue;
        }
        TempStr path = len(prefix) > 0 ? fmt("%s.%s", prefix, fname) : str::DupTemp(fname);
        if (field.type == SettingType::Struct) {
            const FieldInfo* found = FindSettingField((const StructInfo*)field.value, path, name);
            if (found) {
                return found;
            }
            continue;
        }
        if (str::EqI(fname, name) || str::EqI(path, name)) {
            return &field;
        }
    }
    return nullptr;
}

// the allowed values of an enum setting, nullptr for any other setting
const char** GetSettingsEnumValues(Str path) {
    const FieldInfo* field = FindSettingField(&gSettingsInfo, {}, path);
    return field ? field->enumValues : nullptr;
}

// SaveSettings() re-generates these strings from their parsed twins, which would
// clobber the text we just wrote unless the twin is updated as well.
static void UpdateParsedSettingTwin(Str path, Str value) {
    if (str::EqI(path, StrL("DefaultDisplayMode"))) {
        gSettings->defaultDisplayModeEnum = DisplayModeFromString(value, DisplayMode::Automatic);
    } else if (str::EqI(path, StrL("DefaultZoom"))) {
        gSettings->defaultZoomFloat = ZoomFromString(value, kZoomActualSize);
    } else if (str::EqI(path, StrL("ImageUI.DefaultZoom"))) {
        gSettings->imageUI.defaultZoomFloat = ZoomFromString(value, 0);
    } else if (str::EqI(path, StrL("ComicBookUI.DefaultZoom"))) {
        gSettings->comicBookUI.defaultZoomFloat = ZoomFromString(value, 0);
    }
}

// Parses value for the setting's own type, writes it and applies it to the
// running app. Arrays and compact structs aren't handled: they need the
// advanced settings dialog or the settings file.
bool SetSettingsValueFromStr(Str path, Str value) {
    SettingType type = SettingType::Comment;
    u8* p = nullptr;
    if (!gSettings || len(path) == 0) {
        return false;
    }
    if (!FindSettingInStruct(&gSettingsInfo, (u8*)gSettings, {}, path, &type, &p) || IsSettingEnforced(p)) {
        return false;
    }
    // snapshot the settings that need an explicit apply (tabs, menu bar, ...)
    // before we overwrite them, so we can act on what actually changed
    SettingsApplyState before = GetSettingsApplyState();
    switch (type) {
        case SettingType::Bool:
            *(bool*)p = str::EqI(value, StrL("true")) || str::Eq(value, StrL("1"));
            break;
        case SettingType::Int:
            *(int*)p = ParseInt(value);
            break;
        case SettingType::Float:
            str::Parse(value, "%f", (float*)p);
            break;
        case SettingType::Color: {
            auto* parsed = (ParsedColor*)p;
            str::ReplaceWithCopy(&parsed->s, value);
            // the cached parse belonged to the old text
            parsed->wasParsed = false;
            parsed->parsedOk = false;
            break;
        }
        case SettingType::String:
            str::ReplaceWithCopy((Str*)p, value);
            break;
        default:
            return false;
    }
    UpdateParsedSettingTwin(path, value);
    ScheduleSaveSettings();
    // reload so everything derived from settings (theme, fonts, parsed colors,
    // custom commands, accelerators ...) is re-computed and applied
    ForceReloadSettings();
    ApplyChangedSettingsAndRelayout(before);
    return true;
}

FileState* NewFileState(Str filePath) {
    FileState* fs = (FileState*)DeserializeStruct(&gFileStateInfo, {});
    SetFileStatePath(fs, filePath);
    return fs;
}

FileEBookUI* NewFileEBookUI() {
    return (FileEBookUI*)DeserializeStruct(&gFileEBookUIInfo, {});
}

FileEBookUI* CopyFileEBookUI(const FileEBookUI* src) {
    if (!src) {
        return nullptr;
    }
    auto* res = NewFileEBookUI();
    str::ReplaceWithCopy(&res->fontName, src->fontName);
    res->fontSize = src->fontSize;
    res->lineSpacing = src->lineSpacing;
    res->layoutDx = src->layoutDx;
    res->layoutDy = src->layoutDy;
    str::ReplaceWithCopy(&res->ignoreDocumentCSS, src->ignoreDocumentCSS);
    str::ReplaceWithCopy(&res->customCSS, src->customCSS);
    return res;
}

void DeleteFileEBookUI(FileEBookUI* v) {
    if (v) {
        FreeStruct(&gFileEBookUIInfo, v);
    }
}

void DeleteFileState(FileState* fs) {
    FreePixmap(fs->thumbnail);
    FreeStruct(&gFileStateInfo, fs);
}

Favorite* NewFavorite(Str pageNo, Str name, Str pageLabel) {
    Favorite* fav = (Favorite*)DeserializeStruct(&gFavoriteInfo, {});
    str::ReplaceWithCopy(&fav->pageNo, pageNo);
    str::ReplaceWithCopy(&fav->name, name);
    str::ReplaceWithCopy(&fav->pageLabel, pageLabel);
    return fav;
}

Favorite* NewFavorite(int pageNo, Str name, Str pageLabel) {
    return NewFavorite(FormatStoredPagePosTemp(pageNo), name, pageLabel);
}

void DeleteFavorite(Favorite* fav) {
    FreeStruct(&gFavoriteInfo, fav);
}

Settings* NewSettings(Str data) {
    auto* settings = (Settings*)DeserializeStruct(&gSettingsInfo, data);
    if (settings && str::ContainsI(data, StrL("IncludeCurrentPage"))) {
        SquareTreeNode* root = ParseSquareTree(data);
        auto* ai = root ? root->GetChild(StrL("CustomAI")) : nullptr;
        if (ai && str::IsNull(ai->GetValue(StrL("Context"))) &&
            str::EqI(ai->GetValue(StrL("IncludeCurrentPage")), StrL("true"))) {
            str::ReplaceWithCopy(&settings->customAI.context, StrL("current page"));
        }
        delete root;
    }
    return settings;
}

// With file history turned off the only thing worth keeping about a file is a
// favorite the user added on purpose. Everything else in a FileState is history
// by definition, and some entries have no user content at all: searching
// creates one just to hang the session-only "jump back here" favorite on
// (SetSearchStartFavorite), which left a bare FilePath in the settings file of
// someone who asked us not to remember opened files (issue #5899).
static bool FileStateWorthKeepingWithoutHistory(FileState* fs) {
    if (!fs) {
        return false;
    }
    // per-document ebook settings are configuration the user typed, not history
    if (fs->eBookUI) {
        return true;
    }
    if (!fs->favorites) {
        return false;
    }
    for (Favorite* fav : *fs->favorites) {
        if (!fav->isTemporary) {
            return true;
        }
    }
    return false;
}

// FileState identity kept when RememberStatePerDocument is false. Display
// fields (page, zoom, scroll, window) are omitted (#5907).
static SeqStrings kFileStateKeepNoPerDoc =
    "Favorites\0EBookUI\0FilePath\0DocTitle\0DocAuthor\0DecryptionKey\0OpenCount\0LastClosedTime\0IsPinned\0IsMissing\0"
    "UseDefaultState\0";

// prevData is used to preserve fields that exists in prevField but not in Settings
// caller has to free()
Str SerializeSettings(Settings* prefs, Str prevData, SerializeOpt opt) {
    // The two settings mean different things and must not be conflated (#5907):
    // RememberStatePerDocument = false only drops the per-document state (page,
    // zoom, scroll, window placement) - the list of files stays, because that is
    // what the home page shows. RememberOpenedFiles = false drops the list
    // itself, keeping only files the user hung a favorite on (#5899).
    bool dropPerDocState = !prefs->rememberStatePerDocument || !prefs->rememberOpenedFiles;
    bool dropHistory = !prefs->rememberOpenedFiles;

    // History filtering uses the effective permissions above. Only the
    // serialized preference values come from the user's unmodified settings.
    Settings personal;
    if (prefs == gSettings && gPersonalValues && opt == SerializeOpt::All) {
        personal = *prefs;
        CopyPolicyFields(&personal, gPersonalValues, true);
        prefs = &personal;
    }
    if (!dropPerDocState) {
        return SerializeStruct(&gSettingsInfo, prefs, prevData, opt, kObsoleteSettings);
    }

    Vec<FileState> states;
    for (FileState* fs : *prefs->fileStates) {
        if (dropHistory && !FileStateWorthKeepingWithoutHistory(fs)) {
            continue;
        }
        if (!VecAppend(states, *fs)) {
            return {};
        }
        VecLast(states).useDefaultState = true;
        if (dropHistory) {
            VecLast(states).docTitle = {};
            VecLast(states).docAuthor = {};
        }
    }

    Vec<FileState*> statePtrs;
    if (len(states) > 0 && !VecReserve(statePtrs, len(states))) {
        return {};
    }
    for (FileState& fs : states) {
        VecAppend(statePtrs, &fs);
    }
    Settings snapshot = *prefs;
    snapshot.fileStates = &statePtrs;

    FieldInfo keepFields[dimof(gFileStateFields)];
    str::Builder keepNames;
    int nKeep = 0;
    const char* srcName = gFileStateInfo.fieldNames;
    for (int i = 0; i < dimofi(gFileStateFields); i++) {
        Str name(srcName);
        if (SeqStrIndex(kFileStateKeepNoPerDoc, name) >= 0) {
            keepFields[nKeep++] = gFileStateFields[i];
            keepNames.Append(Str(srcName, len(name) + 1));
        }
        srcName += len(name) + 1;
    }
    StructInfo fileInfo = gFileStateInfo;
    fileInfo.fields = keepFields;
    fileInfo.fieldNames = ToStr(keepNames).s;
    fileInfo.fieldCount = (u16)nKeep;

    Vec<FieldInfo> settingsFields;
    if (!VecAppendN(settingsFields, gSettingsInfo.fields, gSettingsInfo.fieldCount)) {
        return {};
    }
    for (FieldInfo& field : settingsFields) {
        if (field.type == SettingType::Array && field.offset == offsetof(Settings, fileStates)) {
            field.value = (intptr_t)&fileInfo;
            StructInfo settingsInfo = gSettingsInfo;
            settingsInfo.fields = VecData(settingsFields);
            return SerializeStruct(&settingsInfo, &snapshot, prevData, opt, kObsoleteSettings);
        }
    }
    ReportIf(true);
    return {};
}

void DeleteSettings(Settings* gp) {
    if (!gp) {
        return;
    }

    for (FileState* ds : *gp->fileStates) {
        FreePixmap(ds->thumbnail);
    }
    FreeStruct(&gSettingsInfo, gp);
}

SessionData* NewSessionData() {
    return (SessionData*)DeserializeStruct(&gSessionDataInfo, {});
}

TabState* NewTabState(FileState* fs) {
    TabState* state = (TabState*)DeserializeStruct(&gTabStateInfo, {});
    str::ReplaceWithCopy(&state->filePath, fs->filePath);
    str::ReplaceWithCopy(&state->displayMode, fs->displayMode);
    str::ReplaceWithCopy(&state->pageNo, fs->pageNo);
    str::ReplaceWithCopy(&state->zoom, fs->zoom);
    state->rotation = fs->rotation;
    state->scrollPos = fs->scrollPos;
    str::ReplaceWithCopy(&state->splitView, fs->splitView);
    state->showToc = fs->showToc;
    str::ReplaceWithCopy(&state->sidebarView, fs->sidebarView);
    *state->tocState = *fs->tocState;
    state->columns = fs->columns;
    state->automaticColumns = fs->automaticColumns;
    return state;
}

void DeleteTabState(TabState* state) {
    FreeStruct(&gTabStateInfo, state);
}

void FreeSessionData(SessionData* data) {
    FreeStruct(&gSessionDataInfo, data);
}

void FreeSessionDataVec(Vec<SessionData*>* sessionData) {
    ReportIf(!sessionData);
    if (!sessionData) {
        return;
    }
    for (SessionData* data : *sessionData) {
        FreeSessionData(data);
    }
    VecReset(*sessionData);
}

void SetFileStatePath(FileState* fs, Str path) {
    if (fs->filePath && str::EqI(fs->filePath, path)) {
        return;
    }
    str::ReplaceWithCopy(&fs->filePath, path);
}

void SetFileStatePath(FileState* fs, WStr path) {
    SetFileStatePath(fs, ToUtf8Temp(path));
}

Themes* ParseThemes(Str data) {
    return (Themes*)DeserializeStruct(&gThemesInfo, data);
}

void FreeParsedThemes(Themes* themes) {
    if (!themes) {
        return;
    }
    FreeStruct(&gThemesInfo, themes);
}

// The *UI.WindowBgCol setting for the canvas around this engine's pages: PDF,
// DjVu and XPS share FixedPageUI's, reflowed ebooks have EBookUI's (#6543)
ParsedColor& CanvasBgColSetting(EngineBase* engine) {
    if (engine->kind == kindEngineComicBooks) {
        return gSettings->comicBookUI.windowBgCol;
    }
    if (engine->isImageCollection) {
        return gSettings->imageUI.windowBgCol;
    }
    if (engine->isReflowable) {
        return gSettings->eBookUI.windowBgCol;
    }
    return gSettings->fixedPageUI.windowBgCol;
}

static void FreeManageStampsItem(ManageStampsItem& it) {
    str::Free(it.text);
    str::Free(it.color);
    str::Free(it.key);
    it = {};
}

ManageStampsModel::~ManageStampsModel() {
    for (ManageStampsItem& it : items) {
        FreeManageStampsItem(it);
    }
}

void ManageStampsInit(ManageStampsModel* m) {
    for (ManageStampsItem& it : m->items) {
        FreeManageStampsItem(it);
    }
    VecClear(m->items);
    for (Stamp* st : *gSettings->stamps) {
        if (!st || str::IsEmptyOrWhiteSpace(st->text)) {
            continue;
        }
        ManageStampsItem it;
        it.text = str::Dup(st->text);
        it.color = str::Dup(st->color.s);
        it.key = str::Dup(st->key);
        VecAppend(m->items, it);
    }
    m->sel = len(m->items) > 0 ? 0 : -1;
}

// a new stamp after the selected one (or at the end), selected
bool ManageStampsAdd(ManageStampsModel* m, Str text, Str color) {
    if (str::IsEmptyOrWhiteSpace(text)) {
        return false;
    }
    ManageStampsItem it;
    it.text = str::Dup(text);
    it.color = str::Dup(color);
    int idx = (m->sel >= 0 && m->sel < len(m->items)) ? m->sel + 1 : len(m->items);
    VecInsertAt(m->items, idx, it);
    m->sel = idx;
    return true;
}

bool ManageStampsUpdate(ManageStampsModel* m, Str text, Str color) {
    if (m->sel < 0 || m->sel >= len(m->items) || str::IsEmptyOrWhiteSpace(text)) {
        return false;
    }
    ManageStampsItem& it = m->items[m->sel];
    str::ReplaceWithCopy(&it.text, text);
    str::ReplaceWithCopy(&it.color, color);
    return true;
}

void ManageStampsRemove(ManageStampsModel* m) {
    if (m->sel < 0 || m->sel >= len(m->items)) {
        return;
    }
    FreeManageStampsItem(m->items[m->sel]);
    VecRemoveAt(m->items, m->sel);
    if (m->sel >= len(m->items)) {
        m->sel = len(m->items) - 1;
    }
}

bool ManageStampsCanMove(ManageStampsModel* m, int dir) {
    int to = m->sel + dir;
    return m->sel >= 0 && m->sel < len(m->items) && to >= 0 && to < len(m->items);
}

void ManageStampsMove(ManageStampsModel* m, int dir) {
    if (!ManageStampsCanMove(m, dir)) {
        return;
    }
    int to = m->sel + dir;
    std::swap(m->items[m->sel], m->items[to]);
    m->sel = to;
}

static void FreeStamp(Stamp* st) {
    str::Free(st->text);
    str::Free(st->color.s);
    str::Free(st->key);
    free(st);
}

// writes the stamps to the settings, which re-creates their commands
void ManageStampsApply(ManageStampsModel* m) {
    for (Stamp* st : *gSettings->stamps) {
        if (st) {
            FreeStamp(st);
        }
    }
    VecClear(*gSettings->stamps);
    for (ManageStampsItem& it : m->items) {
        Stamp* st = AllocStruct<Stamp>();
        str::ReplaceWithCopy(&st->text, it.text);
        if (!str::IsEmptyOrWhiteSpace(it.color)) {
            SetColorText(st->color, it.color);
        }
        if (len(it.key) > 0) {
            str::ReplaceWithCopy(&st->key, it.key);
        }
        VecAppend(*gSettings->stamps, st);
    }
    logf("ManageStampsApply: %d stamps\n", len(m->items));
    ScheduleSaveSettings();
    ForceReloadSettings();
}

// for -dbg-control TestManageStamps: one stamp per line, '*' marks the selected one
TempStr ManageStampsStateTemp(ManageStampsModel* m) {
    str::Builder out;
    for (int i = 0; i < len(m->items); i++) {
        ManageStampsItem& it = m->items[i];
        out.Append(fmt("%s%s|%s\n", i == m->sel ? StrL("*") : StrL(""), it.text, it.color));
    }
    return ToStrTemp(out);
}
