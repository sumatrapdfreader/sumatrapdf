/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

/*
A favorite is a bookmark (we call it a favorite, like Internet Explorer, to
differentiate from bookmarks inside a PDF file (which really are
table of contents)).

We can have multiple favorites per file.

A favorite stores a page number, an optional name and page label, and
the scroll position on that page. Several favorites can share a position.
A floating favorite follows scrolling after a jump to it or a manual
position update. Only its position and floating flag persist, not activation.

Favorites do not remember presentation settings like zoom or viewing mode -
they are for navigation only. Presentation settings are remembered on a
per-file basis in FileHistory.
*/

struct WindowTab;
struct DocController;
struct DisplayModel;
struct MainWindow;
struct MenuModel;
struct CustomCommand;
struct Location;

// one row of the favorites tree: a file node with its favorites under it, or a
// single favorite when the file has only one
struct FavTreeItem {
    ~FavTreeItem();

    uintptr_t userData = 0;
    FavTreeItem* parent = nullptr;
    Str text;
    bool isExpanded = false;
    int fileNameOffset = -1;
    int fileNameLen = 0;

    // not owned by us
    Favorite* favorite = nullptr;

    Vec<FavTreeItem*> children;
};

struct FavTreeModel : TreeModel {
    ~FavTreeModel() override;

    TreeItem Root() override;

    Str Text(TreeItem ti) override;
    TreeItem Parent(TreeItem ti) override;
    int ChildCount(TreeItem ti) override;
    TreeItem ChildAt(TreeItem ti, int idx) override;
    bool IsExpanded(TreeItem ti) override;
    void SetUserData(TreeItem ti, uintptr_t userData) override;
    uintptr_t GetUserData(TreeItem ti) override;

    FavTreeItem* root = nullptr;
};

bool HasFavorites();
void AddFavoriteWithLabelAndName(MainWindow* win, int pageNo, Str pageLabel, Str nameIn);
void ApplyAddFavorite(MainWindow* win, Str filePath, int pageNo, Str pageLabel, Str name);
void AddFavoriteForPage(MainWindow* win, int pageNo);
void AddFavoriteForCurrentPage(MainWindow* win);
// ctrl, when it's the DocController for filePath, lets a chaptered doc's
// favorite be matched by (chapter, page) instead of the stale flat pageNo
void DelFavorite(Str filePath, int pageNo, DocController* ctrl = nullptr);
void DelFavorite(FileState* fs, Favorite* fav);
#if OS_WIN
void CreateFavorites(MainWindow* win);
#endif

// a menu being built: HMENU in orig, gpui's model in ng
#if defined(SUMATRA_NG)
using MenuRef = MenuModel*;
#else
using MenuRef = HMENU;
#endif
void RebuildFavMenu(MainWindow* win, MenuRef menu);
// implemented by each app
void MenuAppendString(MenuRef m, Str title, int cmdId);
TempStr FavAddMenuTextTemp(Str addText);
void AppendFavMenus(MenuRef m, Str currFilePath);
void ToggleFavorites(MainWindow* win); // sidebar
// the full-window favorites list (CmdFavoriteShowInTab)
void ToggleFavoritesTab(MainWindow* win);
WindowTab* FindFavoritesTab(MainWindow* win);
void PopulateFavTreeIfNeeded(MainWindow* win);
void GoToFavoriteByCmd(MainWindow* win, CustomCommand* cmd);
void UpdateFavoritesTree(MainWindow* win);
void UpdateFavoritesTreeForAllWindows();
void RememberFavTreeExpansionState(MainWindow* win);
bool IsPageInFavorites(Str filePath, int pageNo, DocController* ctrl = nullptr);

TempStr FavReadableNameTemp(Favorite* fn);

// the favorites pane (src/gui/Sidebar.cpp) drives these
void GoToFavForTreeItem(MainWindow* win, FavTreeItem* fti);
MenuModel* BuildFavContextMenu(MainWindow* win, FavTreeItem* fti);
void FavContextMenuCommand(MainWindow* win, FavTreeItem* fti, int cmdId);
void FavFilterChanged(MainWindow* win);

void GoToNextFavorite(MainWindow* win, bool forward);
void GoToFavorite(MainWindow* win, FileState* fs, Favorite* fav);
void JumpToFavorite(MainWindow* win, Favorite* fav);

void SetSearchStartFavorite(MainWindow* win);

bool FavoritesSortedByName();
void ToggleSortFavoritesByName();

// one row of the Edit Favorites list: a file (fav is null) or one of its favorites
struct FavEditRow {
    FileState* fs = nullptr;
    Favorite* fav = nullptr;
};

enum class FavMove {
    Up,
    Down,
};

void BuildFavEditRows(Vec<FavEditRow>& rows);
TempStr FavEditRowTextTemp(const FavEditRow& row);
int FavoriteId(Favorite* fav);
Favorite* FindFavoriteById(FileState* fs, int id);
bool CanUpdateFavorite(MainWindow* win, FileState* fs, Favorite* fav);
void UpdateFavoritePosition(MainWindow* win, FileState* fs, Favorite* fav);
void SetFavoriteFloating(FileState* fs, Favorite* fav, bool floating);
void UpdateFloatingFavorite(DisplayModel* dm);
void RenameFavorite(FileState* fs, Favorite* fav, Str name);
bool CanMoveFavorite(FileState* fs, Favorite* fav, FavMove dir);
void MoveFavorite(FileState* fs, Favorite* fav, FavMove dir);

// --- shared by FavoritesCommon.cpp and each app's Favorites.cpp ---

struct FavMenuEntry {
    Str filePath;
    int favoriteId;
    int cmdId;
};

struct GoToFavoritePageData {
    MainWindow* win;
    int favoriteId;
};

FileState* GetByFavorite(Favorite* fn);
FileState* GetFavByFilePath(Str filePath);
PointF CurrentFavoriteScrollPos(MainWindow* win, int pageNo);
bool ApplyFavoriteView(MainWindow* win, Str pageNoStr, PointF scrollPos, bool addNavPt);
void AddOrReplaceFav(Str filePath, Str storedPagePos, Str name, Str pageLabel, PointF scrollPos, Location loc);
void RemoveAllFavForFile(Str filePath);
TempStr FavCompactReadableNameTemp(FileState* fav, Favorite* fn, bool isCurrent = false);
void SetFavCmdIds(Vec<FavMenuEntry>& favs);
void GetSortedFilePaths(StrVec& filePathsSortedOut, FileState* toIgnore = nullptr);
void GoToFavoritePage(GoToFavoritePageData* d);
// implemented by each app
void GoToFavoritePage(MainWindow* win, Favorite* fav);
FavTreeModel* BuildFavTreeModel(MainWindow* win, Str filter);
TocItem* TocItemForPageNo(TocItem* item, int pageNo);
void RememberFavTreeExpansionStateForAllWindows();

constexpr int kMaxFavMenus = 10;
void AppendFavMenuItems(MenuRef m, FileState* f, Vec<FavMenuEntry>& favs, int& idx, bool combined, bool isCurrent);

// Note: those might be too big
constexpr int kMaxFavSubmenus = 10;
