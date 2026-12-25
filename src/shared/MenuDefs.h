/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Menu definitions: tables that orig and ng share live in MenuDefs.cpp, the
// ones that differ in each app's Menu.cpp. Each ends with an empty entry.

struct MenuDef {
    Str title;
    int cmdId = 0;
    MenuDef* submenu = nullptr;

    constexpr MenuDef(Str title, int cmdId) : title(title), cmdId(cmdId) {}
    constexpr MenuDef(Str title, MenuDef* submenu) : title(title), submenu(submenu) {}
};

#define kMenuSeparator "-----"

// id of a separator that has to be addressable
constexpr uint kMenuSeparatorID = (uint)-13;

extern MenuDef menuDefFileOpen[];
extern MenuDef menuDefFile[];
extern MenuDef menuDefEdit[];
extern MenuDef menuDefEditAddAnnot[];
extern MenuDef menuDefEditAnnot[];
extern MenuDef menuDefEditPages[];
extern MenuDef menuDefEditBookmarks[];
extern MenuDef menuDefEditSign[];
extern MenuDef menuDefEditDocument[];
extern MenuDef menuDefShow[];
extern MenuDef menuDefView[];
extern MenuDef menuDefColumns[];
struct DisplayModel;
void CreateColumnMenuCommands();
int CheckedColumnMenuId(DisplayModel* dm);
extern MenuDef menuDefGoTo[];
extern MenuDef menuDefOcr[];
extern MenuDef menuDefZoom[];
extern MenuDef menuDefThemes[];
extern MenuDef menuDefMouseMode[];
extern MenuDef menuDefToolbarMode[];
extern MenuDef menuDefSettings[];
extern MenuDef menuDefTabGroups[];
extern MenuDef menuDefFavorites[];
extern MenuDef menuDefHelp[];
extern MenuDef menuDefDebug[];
extern MenuDef menuDefGoogleLens[];
extern MenuDef menuDefTranslateWith[];
extern MenuDef menuDefSearchWith[];
extern MenuDef menuDefMainSelection[];
extern MenuDef menuDefSelection[];
extern MenuDef menuDefReadAloud[];
extern MenuDef menuDefContextReadAloud[];
extern MenuDef menuDefMenubar[];
extern MenuDef menuDefCreateAnnotFromSelection[];
extern MenuDef menuDefContextAnnotations[];
extern MenuDef menuDefContextImage[];
extern MenuDef menuDefDocumentAIChat[];
extern MenuDef menuDefDocumentOperations[];
extern MenuDef menuDefContextStart[];
extern MenuDef menuDefContextToolbar[];
extern MenuDef menuDefContextTab[];
extern MenuDef menuDefStripGroup[];
extern MenuDef menuDefContextToc[];
extern MenuDef menuDefContextFav[];
extern MenuDef menuDefCreateAnnotUnderCursor[];
