/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- shared by MenuCommon.cpp and each app's Menu.cpp ---

struct MenuDef;
struct CustomCommand;
struct AppCommandCtx;
struct WindowTab;

bool HideContextMenuEntry(const MenuDef* menu, const MenuDef& item, const AppCommandCtx& ctx);
bool IsEditMenuDef(const MenuDef* menu);
void EditMenuEntryState(const MenuDef* menu, int cmdId, bool* remove, bool* disable);
void GetEditMenuCmds(Vec<int>& out);
bool IsOcrMenuChecked(WindowTab* tab, int cmdId);
bool ShowDebugMenu();
void GetMenuBarTitles(StrVec& out);
TempStr CustomCommandMenuTitleTemp(CustomCommand* cmd);
struct FileHistoryEntry {
    Str path;
    int cmdId;
};
void SetFileHistoryCmdIds(Vec<FileHistoryEntry>& files);
TempStr CleanupURLForClipboardCopyTemp(Str s);

// the fixed entries of the zoom menu
struct ZoomMenuId {
    int cmdId;
    float zoom;
};
extern const ZoomMenuId gZoomMenuIds[];
extern const int gZoomMenuIdsCount;
int CmdIdFromVirtualZoom(float virtualZoom);
float ZoomMenuItemToZoom(int menuItemId);

bool CmdIdInList(uintptr_t cmdId, uintptr_t* idsList, int n);
int PageLayoutCommand(DisplayMode mode, DisplayModel* dm);
