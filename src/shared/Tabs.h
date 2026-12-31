/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

constexpr int kTabBarDy = 24;
constexpr int kVerticalTabsMinDx = 120;
constexpr int kVerticalTabsMaxDx = 600;
bool UseVerticalTabs();
int VerticalTabsWidth();
void ToggleVerticalTabs();
void RenameTab(WindowTab*);
void RefreshTabTitles(MainWindow*, WindowTab* only = nullptr);

struct MenuModel;

class EngineBase;
struct Pixmap;

// A snapshot for the palette's @@ grid. Rows keep their original numbers when
// filtered. A worker can render them without touching the window or its tabs.
struct TabPreview {
    u64 tabId = 0;
    int number = 0;
    Str title;
    Str tooltip;
    EngineBase* engine = nullptr;
    int page = 1;
    int rotation = 0;
    Str cachedPath;

    Pixmap* Render(int dx, int dy) const;
};

struct TabOverview {
    Vec<TabPreview> items;
    int selected = 1;

    TabOverview(MainWindow*, Str filter);
    ~TabOverview();
    void Activate(MainWindow*, int item) const;
};

#if OS_WIN
int GetTabbarHeight(HWND, float factor = 1.f);
void CreateTabbar(MainWindow*);
void UpdateTabWidth(MainWindow*);
void SetTabsInTitlebar(MainWindow* win, bool inTitlebar);
void SetTabInfoColor(WindowTab*);
void UpdateTabIsError(WindowTab*);
#endif

void SaveCurrentWindowTab(MainWindow*);
void LoadModelIntoTab(WindowTab*);

WindowTab* AddTabToWindow(MainWindow* win, WindowTab* tab, bool deferUpdate = false);
void TabsOnCloseWindow(MainWindow*);
void TabsOnChangedDoc(MainWindow*);
void TabsSelect(MainWindow* win, int tabIndex);
bool TabsHandlePress(MainWindow*, int idx, bool ctrl, bool shift);
void TabsClearSelection(MainWindow*);
void TabsSelectionChanged(MainWindow*);
void CloseTabSelection(WindowTab*);
bool TabsOnAltDigit(MainWindow* win, int vk);
void GoToHomeTab(MainWindow*);
void AddExtraHomeTab(MainWindow*);
void AddStartupHomeTab(MainWindow*);
enum class HomeTabKind {
    Pinned,
    Extra,
};
WindowTab* NewHomeTab(MainWindow*, HomeTabKind);
WindowTab* FindHomeTab(MainWindow*);
WindowTab* HomeTabToReuse(MainWindow*);
void CollectClosableTabs(MainWindow*, Vec<WindowTab*>&);
struct AppCommandCtx;
void SetTabCloseFlags(AppCommandCtx&);
void TabsOnCtrlTab(MainWindow* win, bool reverse);
void RemoveTab(WindowTab*);
TempStr MakeTabTooltipTemp(WindowTab* tab, bool dirty = false);
extern int gTabTooltipSizeLookups;
void CloseAllTabs(MainWindow*);
void MoveTab(MainWindow* win, int dir);

// the tab strip shows a suffix with the current page ("3/17") when
// ShowPageNumberInTabs is on
TempStr TabPageSuffixTemp(WindowTab* tab);
void UpdateTabPageText(WindowTab* tab);
void TabsLanguageChanged(MainWindow* win);
bool TabIsDirty(WindowTab* tab);

// is the tab bar shown at all (orig's UpdateTabWidth)
bool TabsAreVisible(MainWindow* win);
// a tab dropped outside the strip moves to `newWin`, or into a new window
void MaybeMigrateTab(WindowTab* tab, MainWindow* newWin, Point releasePt = {});
MainWindow* MigrateOneTab(WindowTab*, MainWindow*, Point releasePt);

void CollectTabsToClose(MainWindow* win, WindowTab* currTab, Vec<WindowTab*>& toCloseOther,
                        Vec<WindowTab*>& toCloseRight, Vec<WindowTab*>& toCloseLeft);
void CloseCollectedTabs(MainWindow* win, const Vec<WindowTab*>& toClose);
WindowTab* NewSessionTab(MainWindow* win, TabState* state);
WindowTab* NewMissingSessionTab(MainWindow* win, TabState* state);
bool IsMissingTemporaryFile(Str path);
void CloseMissingFileTabs(MainWindow* win);
// the tab's right-click menu; the caller owns the model
MenuModel* BuildTabContextMenu(MainWindow* win, WindowTab* tabUnderMouse);
MenuModel* BuildStripGroupMenu(MainWindow* win, int groupId);
void TabContextMenuCommand(MainWindow* win, WindowTab* tabUnderMouse, int cmdId);
