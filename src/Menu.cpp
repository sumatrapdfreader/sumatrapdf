/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/AutoWin.h"
#include "base/CmdLineArgs.h"
#include "base/File.h"
#include "base/Launch.h"
#include "gui/Dpi.h"
#include "base/Win.h"
#include "base/Pixmap.h"
#include "base/GdiPlusUtil.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/Gfx.h"
#include "gui/PlatformFont.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "FileHistory.h"
#include "Theme.h"
#include "Annotation.h"
#include "AnnotTextPopup.h"
#include "AnnotEditToolbar.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Canvas.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "ComparePdf.h"
#include "ContentEditCommon.h"
#include "ImageReplace.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "ExternalViewers.h"
#include "Favorites.h"
#include "FileThumbnails.h"
#include "HomePage.h"
#include "HomePageCommon.h"
#include "Translations.h"
#include "Toolbar.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "SearchAndDDE.h"
#include "PagePosition.h"
#include "resource.h"
#include "DarkMode.h"
#include "Tabs.h"
#include "Accelerators.h"
#include "ImageSaveCropResize.h"
#include "GoogleLens.h"
#include "CommandAvailability.h"
#include "ReadAloud.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "TableOfContents.h"
#include "SidebarPanel.h"
#include "ServerFiles.h"
#include "Menu.h"
#include "MenuCommon.h"
#include "MenuDefs.h"
#include "MouseMode.h"
#include "ToolbarCommon.h"

// clang-format off
static MenuDef menuDefZoomShort[] = {
    {
        TrN("Fit &Page"),
        CmdZoomFitPage,
    },
    {
        TrN("&Actual Size"),
        CmdZoomActualSize,
    },
    {
        TrN("Fit &Width"),
        CmdZoomFitWidth,
    },
    {
        TrN("Fit &Height"),
        CmdZoomFitHeight,
    },
    {
        TrN("Fit by &Orientation"),
        CmdZoomFitByOrientation,
    },
    {
        TrN("Fit &Content"),
        CmdZoomFitContent,
    },
    {
        TrN("Fit &Visible"),
        CmdZoomFitVisible,
    },
    {
        TrN("&Shrink to Fit"),
        CmdZoomShrinkToFit,
    },
    {
        TrN("Custom &Zoom..."),
        CmdZoomCustom,
    },
    {
        TrN("&To Selection"),
        CmdZoomToSelection,
    },
    {
        StrL(kMenuSeparator),
        0,
    },
    {
        {},
        0,
    },
};

//[ ACCESSKEY_GROUP Context Menu (Main)
static MenuDef menuDefContext[] = {
    {
        TrN("S&election"),
        menuDefSelection,
    },
    {
        TrN("Visual Search with Google &Lens"),
        menuDefGoogleLens,
    },
    {
        TrN("Copy Link &Address"),
        CmdCopyLinkTarget,
    },
    {
        TrN("Copy Co&mment"),
        CmdCopyComment,
    },
    {
        TrN("Sho&w Comment"),
        CmdShowAnnotationText,
    },
    {
        TrN("Add Comme&nt..."),
        CmdAddComment,
    },
    {
        TrN("Save Attachment..."),
        CmdSaveAttachment,
    },
    {
        TrN("Selected &Image"),
        menuDefContextImage,
    },
    // note: strings cannot be "" or else items are not there
    {
        StrL("Add to favorites"),
        CmdFavoriteAdd,
    },
    {
        StrL("Remove from favorites"),
        CmdFavoriteDel,
    },
    {
        TrN("Sh&ow"),
        menuDefShow,
    },
    {
        TrN("Mo&use Mode"),
        menuDefMouseMode,
    },
    {
        StrL(kMenuSeparator),
        0,
    },
    {
        TrN("AI Chat with Document Using"),
        menuDefDocumentAIChat,
    },
    {
        TrN("Document"),
        menuDefDocumentOperations,
    },
    {
        TrN("Recognize Text (OCR)"),
        menuDefOcr,
    },
    {
        TrN("Read Aloud"),
        menuDefContextReadAloud,
    },
    {
        TrN("Edit Page Content"),
        CmdToggleEditContent,
    },
    {
        TrN("Annotations"),
        menuDefContextAnnotations,
    },
    {
        TrN("Show Errors..."),
        CmdShowErrors,
    },
    {
        TrN("E&xit Fullscreen"),
        CmdToggleFullscreen, // only seen in full-screen mode
    },
    {
        {},
        0,
    },
};
//] ACCESSKEY_GROUP Context Menu (Main)

// clang-format on

// clang-format off
static int disableIfDirectoryOrBrokenPDF[] = {
    CmdRenameFile,
    CmdDeleteFile,
    CmdDeleteFileAndOpenNext,
    CmdSendByEmail,
    CmdOpenWithAcrobat,
    CmdOpenWithFoxit,
    CmdOpenWithPdfXchange,
    CmdShowInFolder, // TODO: why?
};

static UINT_PTR menusNoTranslate[] = {
    CmdZoom6400,
    CmdZoom3200,
    CmdZoom1600,
    CmdZoom800,
    CmdZoom400,
    CmdZoom200,
    CmdZoom150,
    CmdZoom125,
    CmdZoom100,
    CmdZoom50,
    CmdZoom25,
    CmdZoom12_5,
    CmdZoom8_33,
};
// clang-format on

#define cmdIdInList(name) CmdIdInList(cmdId, name, dimof(name))

static void AddFileMenuItem(HMENU menuFile, const FileHistoryEntry& fe, int index) {
    ReportIf(!menuFile);
    if (!menuFile) {
        return;
    }

    TempStr menuString = path::GetBaseNameTemp(fe.path);
    // shorten very long file names so that menu isn't too wide
    const int kMaxRunes = 70;
    menuString = ShortenStringUtf8InTheMiddleTemp(menuString, kMaxRunes);

    TempStr fileName = MenuToSafeStringTemp(menuString);
    int menuIdx = (index + 1) % 10;
    menuString = fmt("&%d) %s", menuIdx, fileName);
    uint flags = MF_BYCOMMAND | MF_ENABLED | MF_STRING;
    InsertMenuW(menuFile, CmdExit, flags, (uint)fe.cmdId, CWStrTemp(menuString));
}

static void AppendRecentFilesToMenu(HMENU m) {
    if (!CanAccessDisk()) {
        return;
    }

    Vec<FileHistoryEntry> files;
    for (int i = 0; i < kFileHistoryMaxRecent; i++) {
        FileState* fs = FileHistoryGet(i);
        if (!fs || fs->isMissing) {
            break;
        }
        Str fp = fs->filePath;
        if (len(fp) == 0) {
            // comes from settings file so can be missing due to user modifications
            continue;
        }
        VecAppend(files, FileHistoryEntry{fp, 0});
    }
    if (len(files) == 0) {
        return;
    }

    SetFileHistoryCmdIds(files);
    for (int i = 0; i < len(files); i++) {
        AddFileMenuItem(m, files[i], i);
    }

    InsertMenuW(m, CmdExit, MF_BYCOMMAND | MF_SEPARATOR, 0, nullptr);
}

static void AppendCommandsToMenu(HMENU m, const Vec<CustomCommand*>& cmds, bool isEnabled) {
    for (CustomCommand* cmd : cmds) {
        if (len(cmd->name) == 0) {
            continue;
        }
        TempStr menuString = CustomCommandMenuTitleTemp(cmd);
        int cmdId = cmd->id;
        menuString = AppendAccelKeyToMenuStringTemp(menuString, cmdId);
        UINT flags = MF_STRING;
        flags |= isEnabled ? MF_ENABLED : MF_DISABLED;
        WCHAR* ws = CWStrTemp(menuString);
        AppendMenuW(m, flags, (UINT_PTR)cmd->id, ws);
    }
}

static void AppendThemesToMenu(HMENU m) {
    Vec<CustomCommand*> cmds;
    GetCommandsWithOrigId(cmds, CmdSetTheme);
    AppendCommandsToMenu(m, cmds, true);
}

static void AppendMouseModesToMenu(HMENU m) {
    Vec<CustomCommand*> cmds;
    GetCommandsWithOrigId(cmds, CmdSetMouseMode);
    AppendCommandsToMenu(m, cmds, true);
    CheckMenuRadioItem(m, MouseModeCmdId(MouseMode::Default), MouseModeCmdId(MouseMode::Zoom),
                       MouseModeCmdId(GetMouseMode()), MF_BYCOMMAND);
}

static void CheckToolbarMode(HMENU m, MainWindow* win) {
    CheckMenuRadioItem(m, ToolbarModeCmdId(kToolbarShow), ToolbarModeCmdId(kToolbarHide),
                       ToolbarModeCmdId(ToolbarModeForWindow(win)), MF_BYCOMMAND);
}

// the submenu is named Toolbar: its items are the modes and the next one
static void AppendToolbarModesToMenu(HMENU m, BuildMenuCtx* ctx) {
    for (int mode : kToolbarModesInMenu) {
        int cmdId = ToolbarModeCmdId(mode);
        TempStr s = AppendAccelKeyToMenuStringTemp(ToolbarModeDisplayName(mode), cmdId);
        AppendMenuW(m, MF_STRING, (UINT_PTR)cmdId, CWStrTemp(s));
    }
    // shows F8, which goes to the next mode (#6714)
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    TempStr next = AppendAccelKeyToMenuStringTemp(Tr("&Next Mode"), CmdToggleToolbar);
    AppendMenuW(m, MF_STRING, (UINT_PTR)CmdToggleToolbar, CWStrTemp(next));
    // MenuUpdateStateForWindow() does the menu bar
    if (ctx && ctx->tab && ctx->tab->win) {
        CheckToolbarMode(m, ctx->tab->win);
    }
}

static void AppendSelectionHandlersToMenu(HMENU m, bool isEnabled) {
    Vec<CustomCommand*> cmds;
    GetCommandsWithOrigId(cmds, CmdSelectionHandler);
    AppendCommandsToMenu(m, cmds, isEnabled);
}

// TextSnippets: one is an item of its own, several get a submenu
static void AppendTextSnippetsToMenu(HMENU m) {
    Vec<CustomCommand*> cmds;
    GetCommandsWithOrigId(cmds, CmdInsertTextSnippet);
    if (len(cmds) < 2) {
        AppendCommandsToMenu(m, cmds, true);
        return;
    }
    HMENU sub = CreatePopupMenu();
    AppendCommandsToMenu(sub, cmds, true);
    AppendMenuW(m, MF_POPUP | MF_ENABLED, (UINT_PTR)sub, ToWStrTemp(Tr("Insert Te&xt")).s);
}

// custom text stamps and Manage Stamps..., in a Stamps submenu
static void AppendStampsToMenu(HMENU m) {
    Vec<CustomCommand*> cmds;
    GetCommandsWithOrigId(cmds, CmdInsertTextStamp);
    HMENU sub = CreatePopupMenu();
    AppendCommandsToMenu(sub, cmds, true);
    if (len(cmds) > 0) {
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
    }
    TempStr manage = AppendAccelKeyToMenuStringTemp(Tr("&Manage Stamps..."), CmdManageStamps);
    AppendMenuW(sub, MF_STRING | MF_ENABLED, (UINT_PTR)CmdManageStamps, CWStrTemp(manage));
    AppendMenuW(m, MF_POPUP | MF_ENABLED, (UINT_PTR)sub, ToWStrTemp(Tr("Sta&mps")).s);
}

static void AppendExternalViewersToMenu(HMENU menuFile, Str filePath) {
    if (!CanAccessDisk() || (filePath && !file::Exists(filePath))) {
        return;
    }
    Vec<CustomCommand*> cmds;
    GetCommandsWithOrigId(cmds, CmdViewWithExternalViewer);
    for (CustomCommand* cmd : cmds) {
        Str commandLine = GetCommandStringArg(cmd, kCmdArgCommandLine, {});
        Str filter = GetCommandStringArg(cmd, kCmdArgFilter, {});
        if (str::IsEmptyOrWhiteSpace(commandLine)) {
            continue;
        }
        if (filter && !(filePath && PathMatchFilter(filePath, filter))) {
            continue;
        }
        TempStr name = cmd->name;
        if (str::IsEmptyOrWhiteSpace(cmd->name)) {
            if (str::IsEmptyOrWhiteSpace(name)) {
                StrNode* args = ParseCmdLine(ToWStrTemp(commandLine));
                AutoFreeStrNode freeArgs(args);
                StrNode* arg0 = args;
                for (int i = 0; arg0 && i < 2; i++) {
                    arg0 = arg0->next;
                }
                int nArgs = 0;
                for (StrNode* n = arg0; n; n = n->next) {
                    nArgs++;
                }
                if (nArgs <= 0) {
                    continue;
                }
                name = path::GetBaseNameTemp(arg0->s);
                int dotPos = str::IndexOfChar(name, '.');
                if (dotPos >= 0) {
                    name = str::DupTemp(Str(name.s, dotPos));
                }
            }
        }
        // TempStr menuString = fmt(Tr("Open in %s"), name);
        TempStr menuString = name;
        int cmdId = cmd->id;
        menuString = AppendAccelKeyToMenuStringTemp(menuString, cmdId);
        WCHAR* ws = CWStrTemp(menuString);
        InsertMenuW(menuFile, cmdId, MF_BYCOMMAND | MF_ENABLED | MF_STRING, (UINT_PTR)cmdId, ws);
        if (len(filePath) == 0) {
            MenuSetEnabled(menuFile, cmdId, false);
        }
    }
}

// shows duplicate separator if no external viewers
static void DynamicPartOfFileMenu(HMENU menu, BuildMenuCtx* ctx) {
    AppendRecentFilesToMenu(menu);

    // Suppress menu items that depend on specific software being installed:
    // e-mail client, Adobe Reader, Foxit, PDF-XChange
    // Don't hide items here that won't always be hidden
    // (MenuUpdateStateForWindow() is for that)
    for (int i = 0; gOpenWithKnownExternalViewerCmds[i]; i++) {
        int cmdId = gOpenWithKnownExternalViewerCmds[i];
        bool remove, disable;
        GetCommandIdState(ctx, cmdId, &remove, &disable);
        if (remove || disable) {
            MenuRemove(menu, cmdId);
        }
    }
}

void RemoveBadMenuSeparators(HMENU menu) {
    int nMenus;
    // remove separator items at the beginning
again1:
    nMenus = GetMenuItemCount(menu);
    if (nMenus == 0) {
        return;
    }
    UINT id = GetMenuItemID(menu, 0);
    if (id == kMenuSeparatorID) {
        RemoveMenu(menu, 0, MF_BYPOSITION);
        goto again1;
    }
    // remove separator items at the end
again2:
    nMenus = GetMenuItemCount(menu);
    if (nMenus == 0) {
        return;
    }
    id = GetMenuItemID(menu, nMenus - 1);
    if (id == kMenuSeparatorID) {
        RemoveMenu(menu, nMenus - 1, MF_BYPOSITION);
        goto again2;
    }
    // remove 2 or more consequitive separator items
again3:
    nMenus = GetMenuItemCount(menu);
    for (int i = 1; i < nMenus; i++) {
        id = GetMenuItemID(menu, i);
        UINT idPrev = GetMenuItemID(menu, i - 1);
        if ((id == idPrev) && (id == kMenuSeparatorID)) {
            RemoveMenu(menu, i, MF_BYPOSITION);
            goto again3;
        }
    }
}

static void MenuSetEnabledForDocumentCommands(HMENU menu, bool hasDocument) {
    for (int cmdId = (int)CmdFirst; cmdId <= (int)CmdLast; cmdId++) {
        if (!CmdWorksWithoutDocument(cmdId)) {
            MenuSetEnabled(menu, cmdId, hasDocument);
        }
    }
}

// In Hebrew menus, keep both parentheses in the Latin run, including for
// labels like "(OCR)" and "(Change Language)..." as well as "(&F)" (#6735).
static Str HebrewMenuTitleForDisplay(Str title) {
    Str lrm = StrL("\xE2\x80\x8E");
    str::Builder out;
    int start = 0;
    for (int i = 0; i < len(title); i++) {
        if (title.s[i] != '(') {
            continue;
        }
        bool hasLetter = false;
        int j = i + 1;
        for (; j < len(title); j++) {
            char c = title.s[j];
            if (c < ' ' || c > '~' || c == '(' || c == ')') {
                break;
            }
            hasLetter |= str::IsAlNum(c) && !str::IsDigit(c);
        }
        if (!hasLetter || j == len(title) || title.s[j] != ')') {
            continue;
        }
        out.Append(Str(title.s + start, i - start));
        out.Append(lrm);
        out.Append(Str(title.s + i, j - i + 1));
        out.Append(lrm);
        start = j + 1;
        i = j;
    }
    if (start == 0) {
        return title;
    }
    out.Append(Str(title.s + start, len(title) - start));
    return ToStrTemp(out);
}

// Windows can draw the '(' with the preceding script's fallback font.
// Separate the whole access key with a zero-width space, also for keys
// already present in the translation (#6735).
static Str MenuBarTitleForDisplay(Str title) {
    int pos = len(title) - 4;
    if (pos > 0 && title.s[pos] == '(' && title.s[pos + 1] == '&' && title.s[pos + 3] == ')') {
        return str::JoinTemp(Str(title.s, pos), StrL("\xE2\x80\x8B"), Str(title.s + pos, 4));
    }
    return title;
}

HMENU BuildMenuFromDef(MenuDef* menuDef, HMENU menu, BuildMenuCtx* ctx) {
    ReportIf(!menu);

    bool isDebugMenu = menuDef == menuDefDebug;
    bool hebrew = str::Eq(trans::GetCurrentLangCode(), StrL("he"));
    int i = 0;
    StrVec barTitles;
    if (menuDef == menuDefMenubar) {
        GetMenuBarTitles(barTitles);
    }

    if (menuDef == menuDefThemes) {
        AppendThemesToMenu(menu);
    }
    if (menuDef == menuDefMouseMode) {
        AppendMouseModesToMenu(menu);
    }
    if (menuDef == menuDefToolbarMode) {
        AppendToolbarModesToMenu(menu, ctx);
    }

    bool addExternalViewersNext = false;
    while (true) {
        MenuDef md = menuDef[i];
        if (len(md.title) == 0) { // sentinel
            break;
        }
        i++;

        if (addExternalViewersNext && ctx) {
            // append user external viewers after menu item with CmdOpenWithHtmlHelp
            WindowTab* tab = ctx->tab;
            Str path = tab ? tab->filePath : Str{};
            AppendExternalViewersToMenu(menu, path);
            addExternalViewersNext = false;
        }

        int cmdId = md.cmdId;

        if (cmdId == CmdOpenWithHtmlHelp) {
            addExternalViewersNext = true;
        }

        // TextSnippets go right after Free Text
        bool snippetsHere = menuDef == menuDefCreateAnnotUnderCursor && cmdId == CmdAnnotationHighlightBrush;
        if (snippetsHere && ctx && ctx->supportsAnnots) {
            AppendTextSnippetsToMenu(menu);
            AppendStampsToMenu(menu);
        }

        // custom selection handlers go before the built-in translate / search submenus
        if (md.submenu == menuDefTranslateWith) {
            // handlers run on selected text
            bool canSelectText = !ctx || !ctx->isImageCollection || ctx->hasRecognizedImageText;
            if (canSelectText && menuDef == menuDefMainSelection) {
                AppendSelectionHandlersToMenu(menu, true);
            } else if (canSelectText && menuDef == menuDefSelection) {
                AppendSelectionHandlersToMenu(menu, ctx ? ctx->hasSelection : false);
            }
        }

        MenuDef* subMenuDef = md.submenu;
        bool isSubMenu = subMenuDef != nullptr;

        // handle separators before command state checks
        if (str::Eq(md.title, StrL(kMenuSeparator))) {
            AppendMenuW(menu, MF_SEPARATOR, kMenuSeparatorID, nullptr);
            continue;
        }

        // Command availability applies to leaf items.
        bool removeMenu = false;
        bool disableMenu = false;
        // a null ctx means "don't auto-gate commands" -- the caller (e.g. the
        // ToC / Favorites context menus) does its own per-item filtering and
        // wants all items present. With an empty ctx, GetCommandIdState's
        // no-document gate would wrongly strip document-dependent commands.
        if (!isSubMenu && ctx) {
            GetCommandIdState(ctx, cmdId, &removeMenu, &disableMenu);
        }
        if (!isSubMenu) {
            EditMenuEntryState(menuDef, cmdId, &removeMenu, &disableMenu);
        }
        if (ctx) {
            removeMenu |= HideContextMenuEntry(menuDef, md, *ctx);
        }
        removeMenu |= ((subMenuDef == menuDefDebug) && !ShowDebugMenu());
        // editing is for PDFs only, for now
        removeMenu |= (subMenuDef == menuDefEdit) && !(ctx && ctx->isPdf);
        // without Annotations.SignatureImage it would just be Insert Image
        removeMenu |= !isSubMenu && cmdId == CmdSignWithImage && len(gSettings->annotations.signatureImage) == 0;
        if (removeMenu) {
            continue;
        }

        bool noTranslate = isDebugMenu || (!isSubMenu && cmdIdInList(menusNoTranslate));
        noTranslate |= (subMenuDef == menuDefDebug);
        Str title = md.title;
        if (!noTranslate) {
            title = Str(trans::GetTranslation(md.title));
        }
        if (len(barTitles) > 0) {
            title = barTitles.At(i - 1);
        }
        if (hebrew) {
            title = HebrewMenuTitleForDisplay(title);
        } else if (len(barTitles) > 0) {
            title = MenuBarTitleForDisplay(title);
        }

        if (isSubMenu) {
            HMENU subMenu = BuildMenuFromDef(subMenuDef, CreatePopupMenu(), ctx);
            if (GetMenuItemCount(subMenu) == 0) {
                DestroyMenu(subMenu);
                continue;
            }
            MENUINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = MIM_MENUDATA;
            info.dwMenuData = (ULONG_PTR)subMenuDef;
            SetMenuInfo(subMenu, &info);

            UINT flags = MF_POPUP | (disableMenu ? MF_DISABLED : MF_ENABLED);
            if (subMenuDef == menuDefFile) {
                DynamicPartOfFileMenu(subMenu, ctx);
            }
            if (subMenuDef == menuDefReadAloud) {
                SetReadAloudAppSubmenu(subMenu);
            }
            if (subMenuDef == menuDefContextReadAloud) {
                SetReadAloudContextSubmenu(subMenu);
            }
            WCHAR* ws = CWStrTemp(title);
            AppendMenuW(menu, flags, (UINT_PTR)subMenu, ws);
        } else {
            // Ctrl+C / Ctrl+V are bound to CmdCopySelection and
            // CmdPasteClipboardImage, which hand off to these when an
            // annotation is what there is to copy or paste. Show the key the
            // user actually presses rather than nothing.
            int accelCmdId = cmdId;
            if (cmdId == CmdCopyAnnotation) {
                accelCmdId = CmdCopySelection;
            } else if (cmdId == CmdPasteAnnotation) {
                accelCmdId = CmdPasteClipboardImage;
            }
            title = AppendAccelKeyToMenuStringTemp(title, accelCmdId);
            UINT flags = MF_STRING | (disableMenu ? MF_DISABLED : MF_ENABLED);
            if (menuDef == menuDefOcr && ctx && IsOcrMenuChecked(ctx->tab, cmdId)) {
                flags |= MF_CHECKED;
            }
            WCHAR* ws = CWStrTemp(title);
            AppendMenuW(menu, flags, cmdId, ws);
        }
    }
    RemoveBadMenuSeparators(menu);
    return menu;
}

static void BuildMenuZoom(HMENU m) {
    auto* prefs = gSettings;
    auto* customZoomLevels = prefs->zoomLevels;
    int n = len(*customZoomLevels);
    if (n <= 0) {
        return;
    }
    MenuEmpty(m);
    TempStr title;
    int cmdId;
    BuildMenuFromDef(menuDefZoomShort, m, nullptr);
    for (int i = 0; i < n; i++) {
        int idx = n - i - 1; // largest first
        float zl = (*customZoomLevels)[idx];
        cmdId = (*prefs->zoomLevelsCmdIds)[idx];
        title = ZoomLevelStr(zl);
        title = AppendAccelKeyToMenuStringTemp(title, cmdId);
        UINT flags = MF_STRING | MF_ENABLED;
        WCHAR* ws = CWStrTemp(title);
        AppendMenuW(m, flags, cmdId, ws);
    }
}

// Custom ZoomLevels menu items use dynamically allocated command ids (not in
// CmdZoomFirst..CmdZoomLast). Map an absolute zoom % to that custom id, or 0.
static int CustomZoomCmdIdFromLevel(float zoomVirtual) {
    auto* prefs = gSettings;
    if (!prefs || !prefs->zoomLevels || !prefs->zoomLevelsCmdIds) {
        return 0;
    }
    int n = len(*prefs->zoomLevels);
    if (n <= 0 || len(*prefs->zoomLevelsCmdIds) != n) {
        return 0;
    }
    // same fuzz as DisplayModel::GetNextZoomStep
    constexpr float kZoomFuzz = 0.01f;
    for (int i = 0; i < n; i++) {
        float zl = (*prefs->zoomLevels)[i];
        if (zoomVirtual + kZoomFuzz >= zl && zoomVirtual - kZoomFuzz <= zl) {
            return (*prefs->zoomLevelsCmdIds)[i];
        }
    }
    return 0;
}

static void ZoomMenuItemCheck(HMENU m, int cmdId, bool canZoom) {
    for (int zi = 0; zi < gZoomMenuIdsCount; zi++) {
        auto&& it = gZoomMenuIds[zi];
        MenuSetEnabled(m, it.cmdId, canZoom);
    }

    auto* prefs = gSettings;
    Vec<int>* customIds = prefs ? prefs->zoomLevelsCmdIds : nullptr;
    int nCustom = customIds ? len(*customIds) : 0;
    for (int i = 0; i < nCustom; i++) {
        MenuSetEnabled(m, (*customIds)[i], canZoom);
    }

    // Uncheck all fixed zoom menu commands in the radio range
    for (int zi = 0; zi < gZoomMenuIdsCount; zi++) {
        auto&& it = gZoomMenuIds[zi];
        MenuSetChecked(m, it.cmdId, false);
    }
    // Uncheck all custom ZoomLevels commands (ids are not a contiguous radio range)
    for (int i = 0; i < nCustom; i++) {
        MenuSetChecked(m, (*customIds)[i], false);
    }

    if (!canZoom || cmdId == 0) {
        return;
    }

    // Fixed Fit*/Actual Size / built-in percentage commands
    if (cmdId >= CmdZoomFirst && cmdId <= CmdZoomLast) {
        if (CmdZoom100 == cmdId) {
            cmdId = CmdZoomActualSize;
        }
        CheckMenuRadioItem(m, CmdZoomFirst, CmdZoomLast, cmdId, MF_BYCOMMAND);
        if (CmdZoomActualSize == cmdId) {
            // also mark 100% when present in the default menu
            CheckMenuRadioItem(m, CmdZoom100, CmdZoom100, CmdZoom100, MF_BYCOMMAND);
        }
        return;
    }

    // Custom ZoomLevels percentage entry (issue #5832)
    MenuSetChecked(m, cmdId, true);
    // When at 100%, also mark "Actual Size" if present
    if (nCustom > 0) {
        int id100 = CustomZoomCmdIdFromLevel(100.0f);
        if (id100 != 0 && id100 == cmdId) {
            MenuSetChecked(m, CmdZoomActualSize, true);
        }
    }
}

static void MenuUpdateZoom(MainWindow* win) {
    float zoomVirtual = gSettings->defaultZoomFloat;
    if (win->IsDocLoaded()) {
        zoomVirtual = win->ctrl->GetZoomVirtual();
    }

    int menuId = 0;
    // Prefer custom ZoomLevels command ids when that menu is active (issue #5832).
    // Fit/virtual zooms still use fixed CmdZoomFit* ids.
    if (zoomVirtual > 0) {
        menuId = CustomZoomCmdIdFromLevel(zoomVirtual);
    }
    if (menuId == 0) {
        menuId = CmdIdFromVirtualZoom(zoomVirtual);
    }
    ZoomMenuItemCheck(win->menu, menuId, win->IsDocLoaded());
}

static void MenuUpdatePrintItem(MainWindow* win, HMENU menu, bool disableOnly = false) {
    bool filePrintEnabled = win->IsDocLoaded();
#ifdef DISABLE_DOCUMENT_RESTRICTIONS
    bool filePrintAllowed = true;
#else
    bool filePrintAllowed = !filePrintEnabled || !win->AsFixed() || win->AsFixed()->GetEngine()->AllowsPrinting();
#endif
    if (auto* browser = win->AsBrowser()) {
        filePrintAllowed = browser->allowsPrinting;
    }

    for (MenuDef* defp = menuDefFile; len(defp->title) > 0; defp++) {
        MenuDef& def = *defp;
        if (def.cmdId != CmdPrint) {
            continue;
        }
        TempStr printItem = trans::GetTranslation(def.title);
        if (!filePrintAllowed) {
            printItem = Tr("&Print... (Denied)");
        } else {
            printItem = AppendAccelKeyToMenuStringTemp(printItem, CmdPrint);
        }
        if (!filePrintAllowed || !disableOnly) {
            WCHAR* ws = CWStrTemp(printItem);
            ModifyMenuW(menu, CmdPrint, MF_BYCOMMAND | MF_STRING, (UINT_PTR)CmdPrint, ws);
        }
        MenuSetEnabled(menu, CmdPrint, filePrintEnabled && filePrintAllowed);
    }
}

static void RebuildFileMenu(WindowTab* tab, HMENU menu) {
    MenuEmpty(menu);
    auto* ctx = NewBuildMenuCtx(tab, Point{0, 0});
    AutoDelete delCtx(ctx);
    BuildMenuFromDef(menuDefFile, menu, ctx);
    DynamicPartOfFileMenu(menu, ctx);
    RemoveBadMenuSeparators(menu);
}

static bool IsFileCloseMenuEnabled() {
    for (int i = 0; i < len(gWindows); i++) {
        if (gWindows[i]->IsDocLoaded()) {
            return true;
        }
    }
    return false;
}

static void SetMenuStateForSelection(WindowTab* tab, HMENU menu) {
    bool isTextSelected = tab && tab->win && tab->win->showSelection && tab->selectionOnPage;
    for (int i = 0; disableIfNoSelection[i]; i++) {
        MenuSetEnabled(menu, (int)disableIfNoSelection[i], isTextSelected);
    }
    auto* curr = gFirstCustomCommand;
    while (curr) {
        if (curr->origId == CmdSelectionHandler) {
            MenuSetEnabled(menu, curr->id, isTextSelected);
        }
        curr = curr->next;
    }
}

static void MenuUpdateDisplayMode(MainWindow* win) {
    bool enabled = win->IsDocLoaded();
    DisplayMode displayMode = gSettings->defaultDisplayModeEnum;
    if (enabled) {
        displayMode = win->ctrl->GetDisplayMode();
    }
    DisplayModel* dm = win->AsFixed();

    for (int id = CmdViewLayoutFirst; id <= CmdViewLayoutLast; id++) {
        MenuSetEnabled(win->menu, id, enabled);
    }
    int id = PageLayoutCommand(displayMode, dm);
    for (int cmd : {CmdSinglePageView, CmdFacingView, CmdBookView}) {
        MenuSetChecked(win->menu, cmd, cmd == id);
    }
    int columnId = CheckedColumnMenuId(dm);
    for (MenuDef* item = menuDefColumns; item->title.s; item++) {
        if (item->cmdId) {
            MenuSetEnabled(win->menu, item->cmdId, enabled);
            MenuSetChecked(win->menu, item->cmdId, item->cmdId == columnId);
        }
    }
    MenuSetChecked(win->menu, CmdToggleContinuousView, IsContinuous(displayMode));
    MenuSetChecked(win->menu, CmdToggleAutomaticallyScroll, ReadingAutoScrollIsOn(win));
    for (int cmd = CmdComparePdfs; cmd <= CmdCloseComparison; cmd++) {
        MenuSetEnabled(win->menu, cmd, CanCompareCommand(win, cmd));
    }
    MenuSetChecked(win->menu, CmdRevisionOverlay, ShowingRevisionOverlay(win));
    for (int cmd = CmdToggleSplitView; cmd <= CmdCloseSplitView; cmd++) {
        MenuSetEnabled(win->menu, cmd, CanSplitCommand(win, cmd));
    }
    MenuSetChecked(win->menu, CmdToggleSplitView, SplitChecked(win, CmdToggleSplitView));
    MenuSetChecked(win->menu, CmdToggleStackedSplit, SplitChecked(win, CmdToggleStackedSplit));
    MenuSetChecked(win->menu, CmdToggleVerticalTabs, UseVerticalTabs());
    for (int cmd = CmdReadModeOriginal; cmd <= CmdReadModeSentenceLines; cmd++) {
        MenuSetChecked(win->menu, cmd, ReadDisplayChecked(win, cmd));
    }
    MenuSetChecked(win->menu, CmdToggleReadMode, win->CurrentTab() && win->CurrentTab()->IsReadMode());
    MenuSetChecked(win->menu, CmdToggleParagraphFocus, ParagraphFocusOn(win));
    MenuSetChecked(win->menu, CmdToggleReadingBar, ReadingBarIsOn(win));
    MenuSetChecked(win->menu, CmdToggleReadingBarInvert, gSettings && gSettings->readingBar.invert);
    MenuSetChecked(win->menu, CmdToggleNightLight, gSettings && gSettings->fixedPageUI.nightLight);

    if (dm && win->CurrentTab()) {
        bool mangaMode = dm->GetDisplayR2L();
        MenuSetChecked(win->menu, CmdToggleFacingStepOne, dm->GetFacingStepOne());
        MenuSetChecked(win->menu, CmdToggleMangaMode, mangaMode);
        MenuSetEnabled(win->menu, CmdToggleMangaMode, true);
        MenuSetChecked(win->menu, CmdToggleAutoRotateWidePages, gSettings->comicBookUI.autoRotateWidePages);
        MenuSetChecked(win->menu, CmdToggleUniformPageWidth, dm->GetUniformPageWidth());
        MenuSetEnabled(win->menu, CmdToggleUniformPageWidth, true);
        MenuSetChecked(win->menu, CmdToggleTrimEmptyMargins, dm->GetTrimEmptyMargins());
        MenuSetEnabled(win->menu, CmdToggleTrimEmptyMargins, true);
        MenuSetChecked(win->menu, CmdToggleTrimTopBottom, dm->GetTrimTopBottom());
        MenuSetEnabled(win->menu, CmdToggleTrimTopBottom, true);
        MenuSetChecked(win->menu, CmdToggleTrimHeadersFooters, dm->GetTrimHeadersFooters());
        MenuSetEnabled(win->menu, CmdToggleTrimHeadersFooters, true);
        MenuSetEnabled(win->menu, CmdTrimHeadersFootersDialog, true);
        MenuSetChecked(win->menu, CmdToggleMirror, dm->GetMirror());
        MenuSetEnabled(win->menu, CmdShowWholePages, dm->HasUserCrop());
        MenuSetChecked(win->menu, CmdToggleCropPreview, dm->HasUserCrop() && dm->GetCropPreview());
        MenuSetChecked(win->menu, CmdLockSelectionRatio, win->lockSelectionRatio);
        MenuSetEnabled(win->menu, CmdSaveTrimmedPagesAs, dm->HasSaveableTrim());
        MenuSetChecked(win->menu, CmdToggleReadColumns, dm->GetReadColumns());
        MenuSetEnabled(win->menu, CmdToggleColumnsWholePage, dm->GetReadColumns());
        MenuSetChecked(win->menu, CmdToggleColumnsWholePage, dm->ShowsColumnsWholePage());
    }
}

// the Show submenu's items are on/off toggles: check the ones that are on
static void SetShowMenuChecks(HMENU m, MainWindow* win) {
    for (MenuDef* d = menuDefShow; d->title.s; d++) {
        int cmdId = d->cmdId;
        if (cmdId == 0) {
            continue; // separator
        }
        bool on = false;
        if (ToggleCmdState(win, nullptr, cmdId, on)) {
            MenuSetChecked(m, cmdId, on);
        }
    }
}

// what the Edit menu's commands can do now: undo, the selection, the
// selected annotation change without the menu bar being rebuilt
static void MenuUpdateEditMenu(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->IsDocLoaded()) {
        return;
    }
    auto* ctx = NewBuildMenuCtx(tab, Point{0, 0});
    AutoDelete delCtx(ctx);
    Vec<int> cmds;
    GetEditMenuCmds(cmds);
    for (int cmdId : cmds) {
        bool remove = false;
        bool disable = false;
        GetCommandIdState(ctx, cmdId, &remove, &disable);
        MenuSetEnabled(win->menu, cmdId, !remove && !disable);
    }
}

static void MenuUpdateStateForWindow(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();

    bool hasDocument = tab && tab->IsDocLoaded();
    MenuSetEnabledForDocumentCommands(win->menu, hasDocument);
    MenuUpdateEditMenu(win);

    SetMenuStateForSelection(tab, win->menu);
    MenuSetEnabled(win->menu, CmdClose, IsFileCloseMenuEnabled());

    MenuUpdatePrintItem(win, win->menu);

    bool enabled = win->IsDocLoaded() && HasTocForTab(tab);
    MenuSetEnabled(win->menu, CmdToggleBookmarks, enabled);

    bool documentSpecific = win->IsDocLoaded();
    bool bookmarksShown = IsSidebarViewShown(win, SidebarView::Bookmarks);
    bool checked = documentSpecific ? bookmarksShown : gSettings->showToc;
    MenuSetChecked(win->menu, CmdToggleBookmarks, checked);
    MenuSetEnabled(win->menu, CmdToggleThumbnails, CanShowThumbnails(tab));
    MenuSetChecked(win->menu, CmdToggleThumbnails, IsSidebarViewShown(win, SidebarView::Thumbnails));

    MenuSetChecked(win->menu, CmdFavoriteToggle, IsSidebarViewShown(win, SidebarView::Favorites));
    MenuSetChecked(win->menu, CmdFavoriteShowInTab, FindFavoritesTab(win) != nullptr);
    CheckToolbarMode(win->menu, win);
    bool menuBarVisible = false;
    ToggleCmdState(win, nullptr, CmdToggleMenuBar, menuBarVisible);
    MenuSetChecked(win->menu, CmdToggleMenuBar, menuBarVisible);
    MenuSetChecked(win->menu, CmdToggleCaption, gSettings->showCaption);
    MenuSetChecked(win->menu, CmdToggleSidebarAutoHide, gSettings->sidebarAutoHide);
    // CmdChangeScrollbar doesn't need a check mark - it opens a dialog
    MenuUpdateDisplayMode(win);
    MenuUpdateZoom(win);

    if (win->IsDocLoaded() && tab) {
        MenuSetEnabled(win->menu, CmdNavigateBack, tab->ctrl->CanNavigate(-1));
        MenuSetEnabled(win->menu, CmdNavigateForward, tab->ctrl->CanNavigate(1));
    }

    // TODO: is this check too expensive?
    bool fileExists = tab && file::Exists(tab->filePath);

    if (tab && tab->ctrl && !fileExists && dir::Exists(tab->filePath)) {
        for (int id : disableIfDirectoryOrBrokenPDF) {
            MenuSetEnabled(win->menu, id, false);
        }
    } else if (fileExists && CouldBePDFDoc(tab)) {
        for (int id : disableIfDirectoryOrBrokenPDF) {
            MenuSetEnabled(win->menu, id, true);
        }
    }

    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    MenuSetChecked(win->menu, CmdSearchScannedPages, tab && tab->searchScannedPages);
    MenuSetChecked(win->menu, CmdToggleAutoOcr, tab && tab->autoOcr);
    if (engine) {
        MenuSetEnabled(win->menu, CmdFindFirst, NeedsFindUI(win));
    }

    if (win->IsDocLoaded() && !fileExists) {
        MenuSetEnabled(win->menu, CmdRenameFile, false);
        MenuSetEnabled(win->menu, CmdDeleteFile, false);
        MenuSetEnabled(win->menu, CmdDeleteFileAndOpenNext, false);
    }

    CheckMenuRadioItem(win->menu, gFirstSetThemeCmdId, gLastSetThemeCmdId, gCurrSetThemeCmdId, MF_BYCOMMAND);
    CheckMenuRadioItem(win->menu, MouseModeCmdId(MouseMode::Default), MouseModeCmdId(MouseMode::Zoom),
                       MouseModeCmdId(GetMouseMode()), MF_BYCOMMAND);

    MenuSetChecked(win->menu, CmdToggleLinks, gSettings->showLinks);
    MenuSetChecked(win->menu, CmdToggleEditPDF, win->pdfAnnotationsToolbarEnabled);
    MenuSetChecked(win->menu, CmdToggleEditContent, IsContentEditOn(win));
    MenuSetChecked(win->menu, CmdToggleShowAnnotations, tab && !tab->hideAnnotations);
    MenuSetChecked(win->menu, CmdTogglePageBoxes, win->showPageBoxes);
    MenuSetChecked(win->menu, CmdToggleHighlightFormFields, gSettings->highlightFormFields);
    MenuSetChecked(win->menu, CmdToggleTransparencyGrid, ShowTransparencyGrid());
    MenuSetChecked(win->menu, CmdTogglePageGrid, ShowPageGrid());
    MenuSetChecked(win->menu, CmdMeasure, win->measurementToolbar != nullptr);
    MenuSetChecked(win->menu, CmdToggleImages, ShowImageOutlines());
    MenuSetChecked(win->menu, CmdDebugShowFitContentArea, ShowFitContentArea());
    MenuSetChecked(win->menu, CmdDebugToggleRenderInfo, IsRenderInfoWindowVisible());
    MenuSetChecked(win->menu, CmdDebugToggleCacheInfo, IsCacheInfoWindowVisible());
    MenuSetEnabled(win->menu, CmdTabGroupSave, HasOpenedDocuments(win));
    MenuSetChecked(win->menu, CmdToggleFilePicker, gSettings && str::EqI(gSettings->filePicker, StrL("sumatrapdf")));
}

// SumatraPDF Web's Upload to server / Delete from server. While linked,
// Delete File reads Delete local. A changed server copy can be replaced.
static void AppendServerItems(HMENU popup, Str filePath) {
    if (!ServerFilesListed()) {
        return;
    }
    MenuSetText(popup, CmdDeleteFile, Tr("Delete Local"));
    AppendMenuW(popup, MF_SEPARATOR, kMenuSeparatorID, nullptr);
    ServerFileState st = GetServerFileState(filePath, file::GetSize(filePath));
    if (st != ServerFileState::Same) {
        AppendMenuW(popup, MF_STRING, CmdUploadToServer, ToWStrTemp(Tr("Upload to Server")).s);
    }
    if (st != ServerFileState::None) {
        AppendMenuW(popup, MF_STRING, CmdDeleteFromServer, ToWStrTemp(Tr("Delete from Server")).s);
    }
}

// the home page entry's menu; nullptr if it has none
HMENU BuildHomeContextMenu(MainWindow* win, Str path) {
    if (!HasPermission(Perm::SavePreferences | Perm::DiskAccess) || !SettingsRememberOpenedFiles() ||
        !gSettings->showStartPage) {
        return nullptr;
    }
    if (len(path) == 0 || !path::IsAbsolute(path)) {
        return nullptr;
    }
    // a server-only file: open (downloads it) or delete the server copy
    if (IsServerOnlyFile(path)) {
        HMENU popup = CreatePopupMenu();
        AppendMenuW(popup, MF_STRING, CmdOpenSelectedDocument, ToWStrTemp(Tr("&Open Document")).s);
        AppendMenuW(popup, MF_STRING, CmdDeleteFromServer, ToWStrTemp(Tr("Delete from Server")).s);
        return popup;
    }
    FileState* fs = FileHistoryFindByPath(path);
    if (!fs) {
        return nullptr;
    }

    BuildMenuCtx ctx;
    ctx.isDocLoaded = true;
    ctx.filePath = path;
    HMENU popup = BuildMenuFromDef(menuDefContextStart, CreatePopupMenu(), &ctx);
    MenuSetChecked(popup, CmdPinSelectedDocument, fs->isPinned);
    // Del is home-page-only (not a global accelerator), so AppendAccelKey won't
    // pick it up — show it next to Remove From History explicitly
    MenuSetText(popup, CmdForgetSelectedDocument, str::JoinTemp(Tr("&Remove from History"), StrL("\tDel")));
    // a second tab of the file only makes sense when it is open here already;
    // otherwise Open Document does the same
    if (!FindTabByFilePath(path, win)) {
        RemoveMenu(popup, CmdOpenSelectedDocumentNewCopy, MF_BYCOMMAND);
    }
    AppendServerItems(popup, path);
    // the file moved: point its history entry at where it is now
    if (!file::Exists(path)) {
        AppendMenuW(popup, MF_SEPARATOR, kMenuSeparatorID, nullptr);
        AppendMenuW(popup, MF_STRING, CmdLocateFile, ToWStrTemp(Tr("Locate File...")).s);
    }
    return popup;
}

static HMENU BuildHomeContextMenu(MainWindow* win, const StrVec& paths) {
    if (paths.IsEmpty()) {
        return nullptr;
    }
    HMENU menu = BuildHomeContextMenu(win, paths[0]);
    if (!menu || len(paths) == 1) {
        return menu;
    }
    for (int i = 1; i < len(paths); i++) {
        HMENU other = BuildHomeContextMenu(win, paths[i]);
        for (int j = GetMenuItemCount(menu) - 1; j >= 0; j--) {
            UINT cmd = GetMenuItemID(menu, j);
            if (cmd == (UINT)-1 || cmd == kMenuSeparatorID) {
                continue;
            }
            UINT state = other ? GetMenuState(other, cmd, MF_BYCOMMAND) : (UINT)-1;
            if (state == (UINT)-1 || state & (MF_DISABLED | MF_GRAYED)) {
                DeleteMenu(menu, j, MF_BYPOSITION);
            }
        }
        if (other) {
            DestroyMenu(other);
        }
    }
    MenuSetChecked(menu, CmdPinSelectedDocument, HomeFilesAllPinned(paths));
    RemoveBadMenuSeparators(menu);
    return menu;
}

static void HomeContextMenuCommand(MainWindow* win, Str path, int cmd) {
    if (CmdOpenSelectedDocument == cmd) {
        HomePageOpenFile(win, path);
        return;
    }
    if (CmdOpenSelectedDocumentNewCopy == cmd) {
        // like Ctrl + click: another tab even though the file is open
        LoadArgs args(path, win);
        args.activateExisting = false;
        StartLoadDocument(&args);
        return;
    }

    if (CmdShowInFolder == cmd) {
        ShowFileInFolder(win, path);
        return;
    }

    if (CmdUploadToServer == cmd) {
        UploadFileToServer(win, path);
        return;
    }

    if (CmdLocateFile == cmd) {
        HomePageLocateFile(win, path);
        return;
    }

    if (CmdDeleteFromServer == cmd) {
        DeleteFileFromServer(win, path);
        return;
    }

    if (CmdDeleteFile == cmd) {
        if (!CanAccessDisk() || gPluginMode) {
            return;
        }
        // own the path: delete closes tabs and rewrites history
        TempStr pathOwned = str::DupTemp(path);
        if (file::Exists(pathOwned)) {
            WindowTab* tab = FindTabByFilePath(pathOwned);
            if (tab) {
                if (!MaybeSaveAnnotations(tab)) {
                    return;
                }
                CloseTab(tab, false);
            }
            DeleteFileFromDiskAndHistory(pathOwned);
        } else {
            // missing file: still drop it from history
            ForgetFileFromFrequentlyRead(win, pathOwned);
            return;
        }
        if (IsMainWindowValidAndNotClosing(win)) {
            win->DeleteToolTip();
            win->RedrawAll(true);
        }
        return;
    }

    FileState* fs = FileHistoryFindByPath(path);
    if (!fs) {
        return;
    }

    if (CmdPinSelectedDocument == cmd) {
        fs->isPinned = !fs->isPinned;
        HomePinsChanged();
        return;
    }

    if (CmdForgetSelectedDocument == cmd) {
        ForgetFileFromFrequentlyRead(win, path);
        return;
    }
}

static void RunHomeContextCommand(MainWindow* win, const StrVec& paths, int cmd) {
    if (cmd == 0 || RunHomeFilesCommand(win, paths, cmd)) {
        return;
    }
    StrVec serverPaths;
    for (Str path : paths) {
        if (!IsMainWindowValidAndNotClosing(win)) {
            return;
        }
        if (len(paths) > 1 && cmd == CmdOpenSelectedDocument && IsServerOnlyFile(path)) {
            serverPaths.Append(path);
        } else {
            HomeContextMenuCommand(win, path, cmd);
        }
    }
    if (!serverPaths.IsEmpty()) {
        RunServerFilesBatch(win, serverPaths, ServerFileAction::Open);
    }
}

// The home page menu of the selected entry (else the first), one
// "idx\tkind\tcmd\tdisabled\tchecked\ttitle\taccel" row per item, as ng's
// TestMainMenu.
TempStr HomeContextMenuRowsTemp(MainWindow* win, int invoke) {
    if (!win->IsCurrentTabAbout()) {
        return {};
    }
    StrVec paths;
    HomePageMenuPaths(win, {}, paths);
    HMENU popup = BuildHomeContextMenu(win, paths);
    if (!popup) {
        return {};
    }
    if (invoke != 0) {
        UINT state = GetMenuState(popup, invoke, MF_BYCOMMAND);
        DestroyMenu(popup);
        if (state == (UINT)-1 || state & (MF_DISABLED | MF_GRAYED)) {
            return StrL("ERR command unavailable");
        }
        bool blocked = gBlockExternalLaunch;
        if (invoke == CmdShowInFolder) {
            gBlockExternalLaunch = true;
        }
        int before = gExternalLaunchesBlocked;
        RunHomeContextCommand(win, paths, invoke);
        gBlockExternalLaunch = blocked;
        return fmt("OK launchesBlocked=%d", gExternalLaunchesBlocked - before);
    }
    str::Builder out;
    int n = GetMenuItemCount(popup);
    for (int i = 0; i < n; i++) {
        WCHAR buf[256]{};
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STATE | MIIM_STRING | MIIM_SUBMENU;
        mii.dwTypeData = buf;
        mii.cch = dimof(buf);
        if (!GetMenuItemInfoW(popup, (UINT)i, TRUE, &mii)) {
            continue;
        }
        if (mii.fType & MFT_SEPARATOR) {
            out.Append(fmt("%d\t-\t\t0\t0\t\t\n", i));
            continue;
        }
        Str kind = mii.hSubMenu ? StrL("S") : StrL("I");
        Str cmd = mii.hSubMenu ? Str{} : GetCommandName((int)mii.wID);
        TempStr text = ToUtf8Temp(WStr(buf));
        Str accel;
        int tab = str::IndexOfChar(text, '\t');
        if (tab >= 0) {
            accel = Str(text.s + tab + 1, len(text) - tab - 1);
            text = str::DupTemp(Str(text.s, tab));
        }
        Str title = ParseMenuAccelTextTemp(text).display;
        int disabled = (mii.fState & MFS_DISABLED) ? 1 : 0;
        int checked = (mii.fState & MFS_CHECKED) ? 1 : 0;
        out.Append(fmt("%d\t%s\t%s\t%d\t%d\t%s\t%s\n", i, kind, cmd, disabled, checked, title, accel));
    }
    DestroyMenu(popup);
    return ToStrTemp(out);
}

void OnAboutContextMenu(MainWindow* win, int x, int y) {
    if (!HasPermission(Perm::SavePreferences | Perm::DiskAccess) || !SettingsRememberOpenedFiles() ||
        !gSettings->showStartPage) {
        return;
    }

    // Prefer the file under the click; keyboard/context-menu key falls back to
    // the keyboard-selected home entry.
    TempStr path = HomePageFilePathAtTemp(win, x, y);
    bool fromClick = path && path::IsAbsolute(path);
    // Keep keyboard selection in sync with the right-clicked thumbnail
    if (fromClick) {
        HomePageOnHover(win, x, y);
    }

    StrVec paths;
    HomePageMenuPaths(win, fromClick ? path : Str{}, paths);
    HMENU popup = BuildHomeContextMenu(win, paths);
    if (!popup) {
        return;
    }
    Point pt = HwndMapWindowPoint(win->hwndCanvas, HWND_DESKTOP, {x, y});
    // keyboard menu (no hit under the cursor): place at cursor or near the frame
    if (!fromClick) {
        Point cursor = GetCursorPosition();
        if (!cursor.IsEmpty()) {
            pt = cursor;
        } else {
            Rect rc = HwndWindowRect(win->hwndFrame);
            pt = Point(rc.x + 40, rc.y + 80);
        }
    }
    INT cmd = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, win->hwndFrame, nullptr);
    DestroyMenu(popup);
    RunHomeContextCommand(win, paths, cmd);
}

// removes a file from the Frequently Read list on the home page. Files with
// favorites are only hidden (so the favorites aren't lost). Used by both the
// context menu and the per-thumbnail ✕ button (issue #283).
void ForgetFileFromFrequentlyRead(MainWindow* win, Str filePath) {
    FileState* fs = FileHistoryFindByPath(filePath);
    if (!fs) {
        return;
    }
    TempStr path = str::DupTemp(fs->filePath);
    if (len(*fs->favorites) > 0) {
        // only hide documents with favorites
        FileHistoryDemote(fs->filePath, true);
    } else {
        FileHistoryRemove(fs);
        DeleteFileState(fs);
    }
    DeleteThumbnailForFile(path);
    ScheduleSaveSettings();
    win->DeleteToolTip();
    win->RedrawAll(true);
}

void OnWindowContextMenu(MainWindow* win, int x, int y) {
    DisplayModel* dm = win->AsFixed();
    ReportIf(!dm);
    if (!dm) {
        return;
    }

    Point cursorPos{x, y};
    WindowTab* tab = win->CurrentTab();
    int pageNoUnderEl = 0;
    IPageElement* pageEl = dm->GetElementAtPos(cursorPos, &pageNoUnderEl);

    Str value = {};
    if (pageEl) {
        value = pageEl->GetValue();
    }

    auto* ctx = NewBuildMenuCtx(tab, cursorPos);
    AutoDelete delCtx(ctx);
    ctx->isPageContextMenu = true;
    HMENU popup = BuildMenuFromDef(menuDefContext, CreatePopupMenu(), ctx);
    ctx->isPageContextMenu = false;

    // in fullscreen, add "Menu" as first item containing the full menu bar
    bool isFullScreen = win->IsFullScreenOrPresentation();
    if (isFullScreen) {
        HMENU menuBarCopy = BuildMenuFromDef(menuDefMenubar, CreatePopupMenu(), ctx);
        WCHAR* menuLabel = CWStrTemp(Tr("Menu"));
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_STRING | MIIM_SUBMENU;
        mii.hSubMenu = menuBarCopy;
        mii.dwTypeData = menuLabel;
        InsertMenuItemW(popup, 0, TRUE, &mii);
    }

    int pageNoUnderCursor = dm->GetPageNoByPoint(cursorPos);
    EngineBase* engine = dm->GetEngine();

    bool onImage = pageEl && pageEl->Is(kindPageElementImage);
    onImage = onImage || (engine && engine->kind == kindEngineImage);
    if (pageNoUnderCursor > 0) {
        TempStr pageItem;
        if (ShowChapterUi(win->ctrl)) {
            Location loc = win->ctrl->LocationFromPageNo(pageNoUnderCursor);
            pageItem = fmt(Tr("Chapter %d Page %d").s, loc.chapter, loc.page);
        } else {
            TempStr pageLabel = win->ctrl->GetPageLabelTemp(pageNoUnderCursor);
            pageItem = fmt(Tr("Page %s").s, pageLabel);
        }
        MenuSetText(popup, CmdSearchGoogleLensPage, pageItem);
    }

    // on an annotation that has a comment, the item edits it
    if (!ctx->hasSelection && ctx->annotationUnderCursor && AnnotationHasText(ctx->annotationUnderCursor)) {
        MenuSetText(popup, CmdAddComment, Tr("Edit Comme&nt..."));
    }

    win->contextMenuPt = cursorPos;
    win->contextMenuPageNo = pageNoUnderCursor;
    win->contextMenuReadPage = 0;
    win->contextMenuReadGlyph = -1;
    if (pageNoUnderCursor > 0) {
        win->contextMenuPagePt = dm->CvtFromScreen(cursorPos, pageNoUnderCursor);
        int readPage = 0;
        int readGlyph = 0;
        if (ReadAloudGetCursorStart(dm, cursorPos, &readPage, &readGlyph)) {
            win->contextMenuReadPage = readPage;
            win->contextMenuReadGlyph = readGlyph;
        }
    }
    bool canRead = engine && engine->CanSelectPageText();
    win->contextMenuPtValid = canRead && win->contextMenuReadGlyph >= 0;
    HMENU readAloudCtxMenu = GetReadAloudContextSubmenu();
    if (readAloudCtxMenu && canRead) {
        RebuildReadAloudMenu(win, readAloudCtxMenu, true, win->contextMenuPtValid);
    }

    if (!pageEl || !pageEl->Is(kindPageElementDest) || !PageDestHasAddress(pageEl->AsLink())) {
        MenuRemove(popup, CmdCopyLinkTarget);
    }
    bool hasCommentToCopy = pageEl && pageEl->Is(kindPageElementComment) && value;
    if (ctx->annotationUnderCursor) {
        hasCommentToCopy = !str::IsEmptyOrWhiteSpace(Contents(ctx->annotationUnderCursor));
    }
    if (!hasCommentToCopy) {
        MenuRemove(popup, CmdCopyComment);
    }
    // show "Save Attachment" only for file attachment annotations
    {
        bool isFileAttachment = false;
        if (pageEl && pageEl->Is(kindPageElementDest)) {
            IPageDestination* elDest = pageEl->AsLink();
            if (elDest && elDest->GetKind() == kindDestinationLaunchEmbedded) {
                isFileAttachment = true;
            }
        }
        if (!isFileAttachment) {
            MenuRemove(popup, CmdSaveAttachment);
        }
    }
    {
        bool isImageEngine = tab && tab->GetEngineType() == kindEngineImage;
        if (!onImage && !isImageEngine) {
            MenuRemove(popup, CmdCopyImage);
        }
        if (!onImage) {
            MenuRemove(popup, CmdSaveImage);
        }
        if (!pageEl || !pageEl->Is(kindPageElementImage)) {
            MenuRemove(popup, CmdReplaceImage);
            MenuRemove(popup, CmdEditImageExternally);
        }
        if (!isImageEngine && !onImage) {
            MenuRemove(popup, CmdCropImage);
            MenuRemove(popup, CmdResizeImage);
            MenuRemove(popup, CmdConvertImageToPdf);
        }
        // remove the Image submenu entirely if no items left
        if (!onImage && !isImageEngine) {
            // find and remove the submenu by scanning top-level items
            int n = GetMenuItemCount(popup);
            for (int j = 0; j < n; j++) {
                HMENU sub = GetSubMenu(popup, j);
                if (sub && GetMenuItemCount(sub) == 0) {
                    RemoveMenu(popup, j, MF_BYPOSITION);
                    break;
                }
            }
        }
    }

    if (!engine || !engine->HasErrors()) {
        MenuRemove(popup, CmdShowErrors);
    }

    if (!isFullScreen) {
        MenuRemove(popup, CmdToggleFullscreen);
    }
    SetMenuStateForSelection(tab, popup);

    MenuUpdatePrintItem(win, popup, true);
    MenuSetEnabled(popup, CmdToggleBookmarks, HasTocForTab(win->CurrentTab()));
    MenuSetChecked(popup, CmdToggleBookmarks, IsSidebarViewShown(win, SidebarView::Bookmarks));
    MenuSetEnabled(popup, CmdToggleThumbnails, CanShowThumbnails(tab));
    MenuSetChecked(popup, CmdToggleThumbnails, IsSidebarViewShown(win, SidebarView::Thumbnails));

    MenuSetEnabled(popup, CmdFavoriteToggle, HasFavorites());
    MenuSetChecked(popup, CmdFavoriteToggle, IsSidebarViewShown(win, SidebarView::Favorites));
    MenuSetEnabled(popup, CmdFavoriteShowInTab, HasFavorites() && SettingsUseTabs());
    MenuSetEnabled(popup, CmdEditFavorites, HasFavorites());
    MenuSetChecked(popup, CmdFavoriteShowInTab, FindFavoritesTab(win) != nullptr);
    SetShowMenuChecks(popup, win);
    MenuSetChecked(popup, CmdToggleEditContent, IsContentEditOn(win));

    Str filePath = win->ctrl->GetFilePath();
    bool favsSupported = HasPermission(Perm::SavePreferences) && CanAccessDisk();
    if (favsSupported) {
        if (pageNoUnderCursor > 0) {
            bool isBookmarked = IsPageInFavorites(filePath, pageNoUnderCursor, win->ctrl);

            TempStr addText;
            TempStr delText;
            if (ShowChapterUi(win->ctrl)) {
                Location loc = win->ctrl->LocationFromPageNo(pageNoUnderCursor);
                addText = fmt(Tr("Add Chapter %d Page %d to Favorites...").s, loc.chapter, loc.page);
                delText = fmt(Tr("Remove Chapter %d Page %d from Favorites").s, loc.chapter, loc.page);
            } else {
                TempStr pageLabel = win->ctrl->GetPageLabelTemp(pageNoUnderCursor);
                addText = fmt(Tr("Add Page %s to Favorites...").s, pageLabel);
                delText = fmt(Tr("Remove Page %s from Favorites").s, pageLabel);
            }

            if (isBookmarked) {
                MenuRemove(popup, CmdFavoriteAdd);
                MenuSetText(popup, CmdFavoriteDel, delText);
            } else {
                MenuRemove(popup, CmdFavoriteDel);
                TempStr s = AppendAccelKeyToMenuStringTemp(addText, CmdFavoriteAdd);
                MenuSetText(popup, CmdFavoriteAdd, s);
            }
        } else {
            MenuRemove(popup, CmdFavoriteAdd);
            MenuRemove(popup, CmdFavoriteDel);
        }
    }

    RemoveBadMenuSeparators(popup);

    // highlight the element under cursor while context menu is open
    if (pageEl && pageNoUnderEl > 0) {
        win->contextMenuHighlightRect = pageEl->GetRect();
        win->contextMenuHighlightPageNo = pageNoUnderEl;
        win->contextMenuHighlightAnnot = nullptr;
        if (pageEl->Is(kindPageElementComment)) {
            win->contextMenuHighlightAnnot =
                ContextMenuMarkAnnot(ctx->annotationUnderCursor, pageEl->GetRect(), pageNoUnderEl);
        }
        HwndRepaintNow(win->hwndCanvas);
    }

    Point pt = HwndMapWindowPoint(win->hwndCanvas, HWND_DESKTOP, {x, y});
    UINT flags = TPM_RETURNCMD | TPM_RIGHTBUTTON;
    int cmdId = TrackPopupMenu(popup, flags, pt.x, pt.y, 0, win->hwndFrame, nullptr);
    DestroyMenu(popup);

    // TrackPopupMenu runs a nested message loop; during that time the window
    // can be force-closed (e.g. by a plugin host destroying the parent).
    // If that happened, all our cached pointers (win, dm, pageEl, etc.) are dangling.
    // DDE or a reload can also replace the document while the window lives on.
    if (!IsMainWindowValidAndNotClosing(win) || win->AsFixed() != dm || win->CurrentTab() != tab) {
        return;
    }

    // clear the highlight after context menu closes
    if (win->contextMenuHighlightPageNo > 0) {
        win->contextMenuHighlightPageNo = 0;
        win->contextMenuHighlightAnnot = nullptr;
        HwndRepaintNow(win->hwndCanvas);
    }

    auto* cmd = FindCustomCommand(cmdId);
    if (cmd && cmd->origId == CmdSelectionHandler) {
        HwndSendCommand(win->hwndFrame, cmd->id);
        return;
    }
    // a text snippet goes where the menu was opened
    if (cmd && (cmd->origId == CmdInsertTextSnippet || cmd->origId == CmdInsertTextStamp)) {
        HwndSendCommand(win->hwndFrame, cmd->id, MAKELPARAM(x, y));
        return;
    }

    // handle in FrameOnCommand() in SumatraPDF.cpp
    if (CommandUsesContextMenuPoint(cmdId)) {
        LPARAM lpArg = MAKELPARAM(x, y);
        HwndSendCommand(win->hwndFrame, cmdId, lpArg);
        return;
    }

    switch (cmdId) {
        case CmdSearchGoogleLens:
            SearchGoogleLensSelection(tab);
            return;
        case CmdSearchGoogleLensPage:
            SearchGoogleLensPage(tab, pageNoUnderCursor);
            return;
        case CmdSearchGoogleLensImage:
            SearchGoogleLensImage(tab, pageEl);
            return;
        case CmdReplaceImage:
            ReplaceImageFromFile(win, pageEl);
            return;
        case CmdEditImageExternally:
            EditImageExternally(win, pageEl);
            return;
        case CmdSaveImage:
        case CmdCropImage:
        case CmdResizeImage:
        case CmdConvertImageToPdf: {
            if (!pageEl || !pageEl->Is(kindPageElementImage)) {
                HwndSendCommand(win->hwndFrame, cmdId);
                return;
            }
            EngineBase* imgEngine = dm->GetEngine();
            ImageEditMode m = ImageEditMode::Save;
            bool selectPdf = false;
            if (cmdId == CmdCropImage) {
                m = ImageEditMode::Crop;
            } else if (cmdId == CmdResizeImage) {
                m = ImageEditMode::Resize;
            } else if (cmdId == CmdConvertImageToPdf) {
                selectPdf = true;
            }
            // a standalone image file: load from disk so Save can write the original
            // bytes when the image is not cropped or resized
            if (imgEngine->kind == kindEngineImage && imgEngine->FilePath()) {
                ShowImageEditWindow(win->hwndFrame, m, imgEngine->FilePath(), nullptr, selectPdf);
                return;
            }
            RenderedBitmap* bmp = imgEngine->GetImageForPageElement(pageEl);
            if (!bmp) {
                return;
            }
            TempStr dir = path::GetDirTemp(filePath);
            TempStr base = path::GetBaseNameTemp(filePath);
            TempStr noExt = path::GetPathNoExtTemp(base);
            Str origData = imgEngine->GetImageDataForPageElement(pageEl);
            Str ext = ImageSaveExtFromData(origData);
            if (len(ext) == 0) {
                ext = StrL(".png");
            }
            TempStr destPath = path::JoinTemp(dir, fmt("%s_page_%d%s", noExt, pageNoUnderCursor, ext));
            ShowImageEditWindow(win->hwndFrame, m, destPath, bmp, selectPdf, origData);
            str::Free(origData);
            delete bmp;
            return;
        };

        case CmdCopyLinkTarget: {
            if (len(value) > 0) {
                TempStr tmp = CleanupURLForClipboardCopyTemp(value);
                CopyTextToClipboard(tmp);
            }
            return;
        };
        case CmdAddComment:
            // the text selection becomes a highlight; else the annotation the
            // menu was opened on gets its comment edited
            if (ctx->hasSelection) {
                HwndSendCommand(win->hwndFrame, CmdAddComment);
            } else {
                AddCommentToAnnotation(win, ctx->annotationUnderCursor);
            }
            return;
        case CmdShowAnnotationText: {
            Annotation* annot = ctx->annotationUnderCursor;
            if (annot) {
                ShowAnnotationTextPopup(win, annot);
            }
            return;
        }

        case CmdCopyComment: {
            Str comment = value;
            if (ctx->annotationUnderCursor) {
                // The page element's value is hover text. For FreeText that is
                // only the author because the contents are already on the page.
                comment = Contents(ctx->annotationUnderCursor);
            }
            if (!str::IsEmptyOrWhiteSpace(comment)) {
                CopyTextToClipboard(comment);
            }
            return;
        }

        case CmdSaveAttachment: {
            if (!pageEl || !pageEl->Is(kindPageElementDest)) {
                return;
            }
            IPageDestination* elDest = pageEl->AsLink();
            PageDestination* pd = (PageDestination*)elDest;
            if (!pd) {
                return;
            }
            // attachments are arbitrary binary
            Str data = EngineMupdfLoadEmbedded(engine, pd);
            if (len(data) == 0) {
                return;
            }
            Str fileName = pd->GetValue();
            TempStr dir = path::GetDirTemp(filePath);
            fileName = path::GetBaseNameTemp(fileName);
            TempStr dstPath = path::JoinTemp(dir, fileName);
            SaveDataToFile(win->hwndFrame, dstPath, data);
            str::Free(data);
            return;
        }

        case CmdCopyImage: {
            if (pageEl) {
                RenderedBitmap* bmp = dm->GetEngine()->GetImageForPageElement(pageEl);
                if (bmp) {
                    // via the Pixmap, so an image with an alpha channel reaches
                    // the clipboard with its transparency intact (#5844, #5598)
                    Pixmap* px = PixmapFromRenderedBitmap(bmp); // takes ownership of bmp
                    CopyPixmapToClipboard(px, false);
                    FreePixmap(px);
                }
            }
            return;
        }
        case CmdFavoriteAdd: {
            if (pageNoUnderCursor > 0) {
                AddFavoriteForPage(win, pageNoUnderCursor);
            }
            return;
        }
        case CmdFavoriteDel: {
            DelFavorite(filePath, pageNoUnderCursor, win->ctrl);
            return;
        }
    }
    // everything else we forward to FrameOnCommand() in SumatraPDF.cpp
    HwndSendCommand(win->hwndFrame, cmdId);
}

HMENU BuildMenu(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();

    auto* ctx = NewBuildMenuCtx(tab, Point{0, 0});
    AutoDelete delCtx(ctx);
    HMENU mainMenu = BuildMenuFromDef(menuDefMenubar, CreateMenu(), ctx);
    // BuildMenuFromDef just set the global to this window's submenu
    win->menuReadAloud = GetReadAloudAppSubmenu();
    return mainMenu;
}

void UpdateAppMenu(MainWindow* win, HMENU m) {
    ReportIf(!win);
    if (!win) {
        return;
    }
    MENUINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = MIM_MENUDATA;
    GetMenuInfo(m, &info);
    const auto* def = (const MenuDef*)info.dwMenuData;
    if (def == menuDefFile) {
        RebuildFileMenu(win->CurrentTab(), m);
    } else if (def == menuDefFavorites) {
        MenuEmpty(m);
        // build with a real ctx (not nullptr): command-visibility now hides
        // document-dependent commands when no document is loaded, and a null ctx
        // looks like "no document" -- which dropped CmdFavoriteAdd/CmdFavoriteDel
        // from the rebuilt menu, so RebuildFavMenu's MenuSetText then failed
        auto* ctx = NewBuildMenuCtx(win->CurrentTab(), Point{0, 0});
        AutoDelete delCtx(ctx);
        BuildMenuFromDef(menuDefFavorites, m, ctx);
        RebuildFavMenu(win, m);
    } else if (def == menuDefZoom) {
        BuildMenuZoom(m);
    } else if (m && m == win->menuReadAloud) {
        RebuildReadAloudMenu(win, m, false, false);
    } else if (IsReadAloudContextSubmenu(m)) {
        RebuildReadAloudMenu(win, m, true, win->contextMenuPtValid);
    }
    MenuUpdateStateForWindow(win);
}

// Alt temporarily exposes the native menu without changing the saved preference.
void ToggleMenuBar(MainWindow* win, bool showTemporarily) {
    ReportIf(!win->menu);

    if (win->InPresentation()) {
        return;
    }

    HWND hwnd = win->hwndFrame;

    if (showTemporarily) {
        if (win->tabsInTitlebar) {
            // can't show regular menu with custom caption, so do nothing
            return;
        }
        SetMenu(hwnd, win->menu);
        return;
    }

    if (win->IsFullScreen()) {
        gSettings->fullscreen.showMenubar = !gSettings->fullscreen.showMenubar;
        if (gSettings->fullscreen.showMenubar) {
            // use rebar-based menu bar (WS_CAPTION is stripped in fullscreen, so SetMenu won't work)
            CreateMenuBarRebar(win);
        } else {
            DestroyMenuBarRebar(win);
        }
        ScheduleUiUpdate(win);
        ShowMenuBarRebar(win);
        return;
    }

    gSettings->showMenubar = win->tabsInTitlebar ? !IsShowingMenuBarRebar(win) : GetMenu(hwnd) == nullptr;
    ApplyMenuBarVisibility(win);
}

// --- Menu bar as rebar control (used when tabs are in titlebar) ---

static int MenuBarToolbarIdealDy() {
    PlatformFont* font = GetAppMenuFont();
    int dy = PlatformFontLineHeight(font) + DpiScale(4);
    int minDy = DpiScale(kTabBarDy);
    return std::max(dy, minDy);
}

int GetMenuBarRebarHeight(MainWindow* win) {
    HWND hwnd = win ? win->hwndMenuReBar : nullptr;
    if (!hwnd || !::IsWindow(hwnd)) {
        return 0;
    }
    // RB_GETBARHEIGHT underreports by 1px without WS_BORDER
    int dy = (int)SendMessageW(hwnd, RB_GETBARHEIGHT, 0, 0) + 1;
    if (dy > 1) {
        return dy;
    }
    int ideal = MenuBarToolbarIdealDy();
    return ideal;
}

static LRESULT CALLBACK MenuBarReBarWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass,
                                            DWORD_PTR /*dwRefData*/) {
    if (WM_ERASEBKGND == uMsg) {
        // always paint background with theme color to avoid gray strips in light theme
        HDC hdc = (HDC)wParam;
        // DC_BRUSH: no brush allocation per erase
        COLORREF prevCol = SetDCBrushColor(hdc, ThemeControlBackgroundColor());
        HdcFillRect(hdc, HwndClientRect(hWnd), (HBRUSH)GetStockObject(DC_BRUSH));
        SetDCBrushColor(hdc, prevCol);
        return 1;
    }
    if (WM_NOTIFY == uMsg) {
        auto* win = FindMainWindowByHwnd(hWnd);
        NMHDR* hdr = (NMHDR*)lParam;
        if (win && hdr->code == NM_CUSTOMDRAW && hdr->hwndFrom == win->hwndMenuToolbar) {
            NMTBCUSTOMDRAW* custDraw = (NMTBCUSTOMDRAW*)hdr;
            switch (custDraw->nmcd.dwDrawStage) {
                case CDDS_PREPAINT:
                    return CDRF_NOTIFYITEMDRAW;
                case CDDS_ITEMPREPAINT: {
                    auto col = ThemeWindowTextColor();
                    UINT itemState = custDraw->nmcd.uItemState;
                    if (itemState & CDIS_DISABLED) {
                        col = ThemeWindowTextDisabledColor();
                    }
                    custDraw->clrText = col;
                    return CDRF_DODEFAULT;
                }
            }
        }
    }
    if (WM_NCDESTROY == uMsg) {
        RemoveWindowSubclass(hWnd, MenuBarReBarWndProc, uIdSubclass);
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

static int MenuBarButtonAt(HWND toolbar, Point pt) {
    int count = TbGetButtonCount(toolbar);
    for (int i = 0; i < count; i++) {
        TBBUTTON tb{};
        SendMessageW(toolbar, TB_GETBUTTON, i, (LPARAM)&tb);
        if (!(tb.fsState & TBSTATE_HIDDEN) && TbGetItemRect(toolbar, i).Contains(pt)) {
            return tb.idCommand;
        }
    }
    return 0;
}

static LRESULT CALLBACK MenuBarToolbarWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass,
                                              DWORD_PTR /*dwRefData*/) {
    if (uMsg == WM_LBUTTONDOWN || uMsg == WM_LBUTTONDBLCLK) {
        // Let the menu track the held button before the toolbar takes capture (#6809).
        int cmd = MenuBarButtonAt(hWnd, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        MainWindow* win = FindMainWindowByHwnd(hWnd);
        if (win && HandleMenuBarCommand(win, cmd)) {
            return 0;
        }
    }
    if (WM_ERASEBKGND == uMsg) {
        // don't erase background here; toolbar paints its own background during WM_PAINT
        // filling here causes visible flicker (erase then paint) during window resize
        return 1;
    }
    if (WM_NCDESTROY == uMsg) {
        RemoveWindowSubclass(hWnd, MenuBarToolbarWndProc, uIdSubclass);
    }
    return DefSubclassProc(hWnd, uMsg, wParam, lParam);
}

constexpr int kMenuBarCmdFirst = 50000;
constexpr int kMenuBarCmdOverflow = 50020;

struct MenuBarPopupNav {
    MainWindow* win = nullptr;
    HMENU rootMenu = nullptr;
    HMENU currentMenu = nullptr;
    UINT currentFlags = 0;
    Point lastMousePos;
    int nextMenuIdx = -1;
    // nextMenuIdx was picked with Left / Right, not by moving the mouse
    bool nextByKeyboard = false;
};

static MenuBarPopupNav gMenuBarPopupNav;

// track when a menu popup was last dismissed so a second click on the same
// menu bar button closes the popup instead of immediately reopening it
static int gMenuBarLastDismissedIdx = -1;
static u64 gMenuBarLastDismissedTick = 0;

static bool ShouldSwitchCustomMenuBarPopup(UINT vk) {
    if (!gMenuBarPopupNav.win || !gMenuBarPopupNav.rootMenu) {
        return false;
    }
    if (!gMenuBarPopupNav.currentMenu || gMenuBarPopupNav.currentMenu != gMenuBarPopupNav.rootMenu) {
        return false;
    }
    if (bit::IsMaskSet(gMenuBarPopupNav.currentFlags, (UINT)MF_POPUP)) {
        return false;
    }

    int menuCount = GetMenuItemCount(gMenuBarPopupNav.win->menu);
    if (menuCount <= 1) {
        return false;
    }

    if (vk != VK_LEFT && vk != VK_RIGHT) {
        return false;
    }
    int step = vk == VK_RIGHT ? 1 : -1;
    gMenuBarPopupNav.nextMenuIdx += IsUIRtl() ? -step : step;
    if (gMenuBarPopupNav.nextMenuIdx < 0) {
        gMenuBarPopupNav.nextMenuIdx = menuCount - 1;
    } else if (gMenuBarPopupNav.nextMenuIdx >= menuCount) {
        gMenuBarPopupNav.nextMenuIdx = 0;
    }
    gMenuBarPopupNav.nextByKeyboard = true;
    return true;
}

// check if mouse is over a different toolbar button and switch to it
static bool ShouldSwitchMenuBarOnMouseMove() {
    if (!gMenuBarPopupNav.win || !gMenuBarPopupNav.win->hwndMenuToolbar) {
        return false;
    }
    HWND hwndTb = gMenuBarPopupNav.win->hwndMenuToolbar;

    // Replacing a popup can generate WM_MOUSEMOVE under a stationary
    // pointer. Don't let it undo the keyboard selection (#6824).
    Point pt = HwndGetCursorPos(hwndTb);
    if (pt == gMenuBarPopupNav.lastMousePos) {
        return false;
    }
    gMenuBarPopupNav.lastMousePos = pt;
    int cmd = MenuBarButtonAt(hwndTb, pt);
    if (!cmd || cmd - kMenuBarCmdFirst == gMenuBarPopupNav.nextMenuIdx) {
        return false;
    }
    gMenuBarPopupNav.nextMenuIdx = cmd - kMenuBarCmdFirst;
    gMenuBarPopupNav.nextByKeyboard = false;
    return true;
}

static LRESULT CALLBACK MenuBarMsgFilterHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == MSGF_MENU && gMenuBarPopupNav.win) {
        MSG* msg = (MSG*)lParam;
        if ((msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) &&
            ShouldSwitchCustomMenuBarPopup((UINT)msg->wParam)) {
            EndMenu();
            return 1;
        }
        if (msg->message == WM_MOUSEMOVE && ShouldSwitchMenuBarOnMouseMove()) {
            EndMenu();
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

void UpdateCustomMenuBarMenuSelect(MainWindow* win, WPARAM wp, LPARAM lp) {
    if (gMenuBarPopupNav.win != win) {
        return;
    }

    UINT flags = HIWORD(wp);
    HMENU menu = (HMENU)lp;
    if (flags == 0xFFFF && !menu) {
        gMenuBarPopupNav.currentMenu = nullptr;
        gMenuBarPopupNav.currentFlags = 0;
        return;
    }

    gMenuBarPopupNav.currentMenu = menu;
    gMenuBarPopupNav.currentFlags = flags;
}

// Fit whole titles and reserve the last button only when needed.
int LayoutMenuBarButtons(MainWindow* win, int maxDx) {
    int count = len(win->menuBarWidths) - 1;
    if (count <= 0 || !win->hwndMenuToolbar) {
        return 0;
    }
    int dx = 2 * DpiGetSystemMetrics(SM_CXBORDER);
    for (int i = 0; i < count; i++) {
        dx += win->menuBarWidths[i];
    }
    int visible = count;
    if (dx > maxDx) {
        dx += win->menuBarWidths[count];
        while (visible > 0 && dx > maxDx) {
            dx -= win->menuBarWidths[--visible];
        }
    }
    if (win->menuBarVisible != visible) {
        win->menuBarVisible = visible;
        HWND tb = win->hwndMenuToolbar;
        for (int i = 0; i < count; i++) {
            SendMessageW(tb, TB_HIDEBUTTON, kMenuBarCmdFirst + i, i >= visible);
        }
        SendMessageW(tb, TB_HIDEBUTTON, kMenuBarCmdOverflow, visible == count);
    }
    return std::min(dx, maxDx);
}

static WCHAR* MenuBarTitleTemp(HMENU menu, int i) {
    int n = GetMenuStringW(menu, i, nullptr, 0, MF_BYPOSITION);
    WCHAR* name = AllocArrayTemp<WCHAR>(n + 1);
    GetMenuStringW(menu, i, name, n + 1, MF_BYPOSITION);
    return name;
}

void RebuildMenuBarButtons(MainWindow* win) {
    HWND hwndMb = win->hwndMenuToolbar;
    if (!hwndMb) {
        return;
    }

    // The font can change when switching languages (#6735).
    HwndSetFont(hwndMb, GetAppMenuFont()->GetHFont());
    // remove existing buttons
    while (SendMessageW(hwndMb, TB_DELETEBUTTON, 0, 0)) {
    }

    // Padding is in pixels and a button is 4 px wider than its text + padding
    // at any DPI, so scale the sum (#6704). Height already follows the font.
    constexpr int kBtnExtraDx = 4;
    int padDx = DpiScale(7 + kBtnExtraDx) - kBtnExtraDx;
    SendMessageW(hwndMb, TB_SETPADDING, 0, MAKELPARAM(padDx, 5));
    // no images: don't reserve room for them above the text
    SendMessageW(hwndMb, TB_SETBITMAPSIZE, 0, 0);

    VecReset(win->menuBarWidths);
    win->menuBarVisible = -1;
    HMENU menu = win->menu;
    int count = std::min(GetMenuItemCount(menu), kMenuBarCmdOverflow - kMenuBarCmdFirst);
    if (count <= 0) {
        return;
    }

    for (int i = 0; i <= count; i++) {
        TBBUTTON b{};
        b.iBitmap = I_IMAGENONE;
        b.idCommand = i == count ? kMenuBarCmdOverflow : kMenuBarCmdFirst + i;
        b.fsState = TBSTATE_ENABLED;
        b.fsStyle = BTNS_AUTOSIZE | BTNS_SHOWTEXT;
        b.iString = (INT_PTR)(i == count ? L"\u2630" : MenuBarTitleTemp(menu, i));
        TbAddButtons(hwndMb, 1, &b);
    }

    TbAutoSize(hwndMb);
    // Measure before hiding any buttons. Hidden titles have no TB_GETITEMRECT.
    for (int i = 0; i <= count; i++) {
        VecAppend(win->menuBarWidths, TbGetItemRect(hwndMb, i).dx);
    }
    LayoutMenuBarButtons(win, INT_MAX);

    if (win->hwndMenuReBar) {
        Rect rc = TbGetItemRect(hwndMb, 0);
        int menuBarDy = MenuBarToolbarIdealDy();
        if (rc.dy > 0) {
            menuBarDy = rc.dy + (2 * rc.y);
        }
        REBARBANDINFOW rbBand{};
        rbBand.cbSize = sizeof(REBARBANDINFOW);
        rbBand.fMask = RBBIM_CHILDSIZE;
        rbBand.cyChild = menuBarDy;
        rbBand.cyMinChild = menuBarDy;
        SendMessageW(win->hwndMenuReBar, RB_SETBANDINFO, 0, (LPARAM)&rbBand);
    }
}

void CreateMenuBarRebar(MainWindow* win) {
    if (!win || win->hwndMenuReBar) {
        return;
    }
    // embedded hosts (TC lister) must not get titlebar menu rebar chrome
    if (gMyWindowWasEmbedded) {
        return;
    }
    HWND hwndParent = win->hwndFrame;
    if (!hwndParent || !::IsWindow(hwndParent)) {
        return;
    }

    bool isRtl = IsUIRtl();
    HINSTANCE hinst = GetModuleHandle(nullptr);

    // create hidden; caller shows after the scheduled relayout positions it
    // no WS_BORDER (avoids 1px gap) and no RBS_BANDBORDERS (avoids gray band separators)
    DWORD style = WS_CHILD | WS_CLIPCHILDREN | RBS_VARHEIGHT;
    style |= CCS_NODIVIDER | CCS_NOPARENTALIGN;
    DWORD exStyle = WS_EX_TOOLWINDOW;
    if (isRtl) {
        exStyle |= WS_EX_LAYOUTRTL;
    }

    win->hwndMenuReBar = CreateWindowExW(exStyle, REBARCLASSNAME, nullptr, style, 0, 0, 0, 0, hwndParent,
                                         (HMENU)IDC_MENUBAR_REBAR, hinst, nullptr);
    SetWindowSubclass(win->hwndMenuReBar, MenuBarReBarWndProc, 0, 0);

    REBARINFO rbi{};
    rbi.cbSize = sizeof(REBARINFO);
    SendMessageW(win->hwndMenuReBar, RB_SETBARINFO, 0, (LPARAM)&rbi);
    SendMessageW(win->hwndMenuReBar, RB_SETBKCOLOR, 0, ThemeControlBackgroundColor());

    // not TBSTYLE_LIST: it left-aligns the text, so all the padding goes to the
    // right of it and the gap after the app icon doesn't grow with DPI (#6704)
    style = WS_CHILD | WS_CLIPSIBLINGS | TBSTYLE_FLAT;
    style |= CCS_NODIVIDER | CCS_NOPARENTALIGN;
    exStyle = 0;
    if (isRtl) {
        exStyle |= WS_EX_LAYOUTRTL;
    }

    win->hwndMenuToolbar = CreateWindowExW(exStyle, TOOLBARCLASSNAME, nullptr, style, 0, 0, 0, 0, win->hwndMenuReBar,
                                           (HMENU)IDC_MENUBAR, hinst, nullptr);
    SetWindowSubclass(win->hwndMenuToolbar, MenuBarToolbarWndProc, 0, 0);
    TbSetButtonStructSize(win->hwndMenuToolbar, sizeofi(TBBUTTON));

    if (!DarkModeIsActive()) {
        if (!IsCurrentThemeDefault()) {
            SetWindowTheme(win->hwndMenuToolbar, L"", L"");
        }
    }

    RebuildMenuBarButtons(win);

    Rect rc = TbGetItemRect(win->hwndMenuToolbar, 0);
    int menuBarDy = rc.dy + (2 * rc.y);
    if (menuBarDy <= 0) {
        menuBarDy = MenuBarToolbarIdealDy();
    }

    ShowWindow(win->hwndMenuToolbar, SW_SHOW);

    REBARBANDINFOW rbBand{};
    rbBand.cbSize = sizeof(REBARBANDINFOW);
    rbBand.fMask = RBBIM_STYLE | RBBIM_CHILD | RBBIM_CHILDSIZE;
    rbBand.fStyle = RBBS_FIXEDSIZE;
    rbBand.hwndChild = win->hwndMenuToolbar;
    rbBand.cxMinChild = 0;
    rbBand.cyMinChild = menuBarDy;
    rbBand.cx = 0;
    SendMessageW(win->hwndMenuReBar, RB_INSERTBAND, (WPARAM)-1, (LPARAM)&rbBand);

    DarkModeApplyToMenuBar(win->hwndMenuReBar);
}

void ShowMenuBarRebar(MainWindow* win) {
    HWND hwnd = win ? win->hwndMenuReBar : nullptr;
    if (hwnd && ::IsWindow(hwnd)) {
        ShowWindow(hwnd, SW_SHOW);
    }
}

void DestroyMenuBarRebar(MainWindow* win) {
    if (!win) {
        return;
    }
    // clear fields first so re-entrant layout/paint cannot SetWindowPos them
    HWND hwndTb = win->hwndMenuToolbar;
    HWND hwndRb = win->hwndMenuReBar;
    win->hwndMenuToolbar = nullptr;
    win->hwndMenuReBar = nullptr;
    // hide before destroy so nested paint is less likely to walk half-torn
    // rebar/toolbar scroll-arrow state (comctl32!DrawScrollBar AV)
    if (hwndRb && ::IsWindow(hwndRb)) {
        ShowWindow(hwndRb, SW_HIDE);
    }
    if (hwndTb && ::IsWindow(hwndTb)) {
        ShowWindow(hwndTb, SW_HIDE);
        DestroyWindow(hwndTb);
    }
    if (hwndRb && ::IsWindow(hwndRb)) {
        DestroyWindow(hwndRb);
    }
}

bool IsShowingMenuBarRebar(MainWindow* win) {
    if (!win) {
        return false;
    }
    HWND hwnd = win->hwndMenuReBar;
    if (!hwnd || !::IsWindow(hwnd)) {
        return false;
    }
    // host reparented us as WS_CHILD: menu rebar is being (or about to be)
    // torn down; treat as not showing so layout does not SetWindowPos it
    if (gMyWindowWasEmbedded) {
        return false;
    }
    if (win->InPresentation() || win->isQuickLook) {
        return false;
    }
    return true;
}

// fromKeyboard: opened with Alt / Alt+letter, so select the first item like a
// native menu bar does; that also shows the items' access keys (#6705)
bool HandleMenuBarCommand(MainWindow* win, int cmdId, bool fromKeyboard) {
    if (cmdId < kMenuBarCmdFirst || cmdId > kMenuBarCmdOverflow) {
        return false;
    }
    if (!win->hwndMenuToolbar) {
        return false;
    }

    int menuCount = GetMenuItemCount(win->menu);
    int menuIdx = cmdId - kMenuBarCmdFirst;

    // if same button was clicked shortly after dismissing its popup, treat as toggle-close
    u64 now = GetTickCount64();
    if (menuIdx == gMenuBarLastDismissedIdx && (now - gMenuBarLastDismissedTick) < 500) {
        gMenuBarLastDismissedIdx = -1;
        return true;
    }

    for (;;) {
        bool overflow = menuIdx == kMenuBarCmdOverflow - kMenuBarCmdFirst;
        if (overflow && (win->menuBarVisible < 0 || win->menuBarVisible >= menuCount)) {
            return true;
        }
        HMENU subMenu = overflow ? CreatePopupMenu() : GetSubMenu(win->menu, menuIdx);
        if (!subMenu) {
            return true;
        }
        if (overflow) {
            for (int i = win->menuBarVisible; i < menuCount; i++) {
                AppendMenuW(subMenu, MF_POPUP, (UINT_PTR)GetSubMenu(win->menu, i), MenuBarTitleTemp(win->menu, i));
            }
        }

        // Alt+letter can open a hidden title directly. Anchor it to the overflow button.
        int btnCmdId = menuIdx >= win->menuBarVisible ? kMenuBarCmdOverflow : kMenuBarCmdFirst + menuIdx;
        int btnIdx = (int)SendMessageW(win->hwndMenuToolbar, TB_COMMANDTOINDEX, btnCmdId, 0);
        Rect btnRect = TbGetItemRect(win->hwndMenuToolbar, btnIdx);
        btnRect = HwndMapRectToWindow(btnRect, win->hwndMenuToolbar, HWND_DESKTOP);
        UINT flags = TPM_TOPALIGN | (IsUIRtl() ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
        int x = btnRect.x;
        if (btnCmdId == kMenuBarCmdOverflow && !IsUIRtl()) {
            // Open toward the document, away from the right window edge.
            x += btnRect.dx;
            flags |= TPM_RIGHTALIGN;
        }

        gMenuBarPopupNav.win = win;
        gMenuBarPopupNav.rootMenu = subMenu;
        gMenuBarPopupNav.currentMenu = subMenu;
        gMenuBarPopupNav.currentFlags = 0;
        gMenuBarPopupNav.lastMousePos = HwndGetCursorPos(win->hwndMenuToolbar);
        gMenuBarPopupNav.nextMenuIdx = menuIdx;

        if (fromKeyboard) {
            // the menu loop takes it from the queue as if Down was pressed
            PostMessageW(win->hwndFrame, WM_KEYDOWN, VK_DOWN, 0);
        }
        HHOOK hook = SetWindowsHookExW(WH_MSGFILTER, MenuBarMsgFilterHook, nullptr, GetCurrentThreadId());
        TrackPopupMenu(subMenu, flags, x, btnRect.y + btnRect.dy, 0, win->hwndFrame, nullptr);
        if (hook) {
            UnhookWindowsHookEx(hook);
        }
        if (overflow) {
            // The main menu owns these submenus.
            while (RemoveMenu(subMenu, 0, MF_BYPOSITION)) {
            }
            DestroyMenu(subMenu);
        }

        int nextMenuIdx = gMenuBarPopupNav.nextMenuIdx;
        fromKeyboard = gMenuBarPopupNav.nextByKeyboard;
        gMenuBarPopupNav = {};
        if (nextMenuIdx == menuIdx || menuCount <= 1) {
            gMenuBarLastDismissedIdx = menuIdx;
            gMenuBarLastDismissedTick = GetTickCount64();
            break;
        }
        menuIdx = nextMenuIdx;
    }

    return true;
}

static WCHAR UpperChar(WCHAR c) {
    return (WCHAR)(UINT_PTR)CharUpperW((WCHAR*)(UINT_PTR)c);
}

// the access key of a menu bar title: the char after '&', else (like native
// menus) its first char; 0 if none
static WCHAR MenuTitleAccessKey(const WCHAR* s, bool* explicitKey) {
    *explicitKey = false;
    for (const WCHAR* p = s; *p; p++) {
        if (p[0] == L'&' && p[1] == L'&') {
            p++;
            continue;
        }
        if (p[0] == L'&' && p[1]) {
            *explicitKey = true;
            return UpperChar(p[1]);
        }
    }
    while (*s == L' ' || *s == L'&') {
        s++;
    }
    return *s ? UpperChar(*s) : 0;
}

// The letter of the key that typed c. Menu bar titles have ASCII letters as
// keys (AddMissingAccessKeys), and Alt + F types "a" on a Russian keyboard
// (#6705).
WCHAR MenuKeyLetter(WCHAR c) {
    WCHAR up = UpperChar(c);
    if (up >= 'A' && up <= 'Z') {
        return up;
    }
    SHORT vk = VkKeyScanW(c);
    int letter = vk == -1 ? 0 : (vk & 0xff);
    return letter >= 'A' && letter <= 'Z' ? (WCHAR)letter : up;
}

// The index of the menu bar title Alt + c opens, -1 if none.
int MenuBarTitleIndexForKey(HMENU menu, WCHAR c) {
    WCHAR accel = MenuKeyLetter(c);
    int count = GetMenuItemCount(menu);
    MENUITEMINFOW mii{};
    mii.cbSize = sizeof(MENUITEMINFOW);
    mii.fMask = MIIM_STRING;

    // an explicit &X wins over a title that only starts with X
    int firstLetterIdx = -1;
    for (int i = 0; i < count; i++) {
        mii.dwTypeData = nullptr;
        mii.cch = 0;
        GetMenuItemInfoW(menu, i, TRUE, &mii);
        if (!mii.cch) {
            continue;
        }
        mii.cch++;
        WCHAR* name = AllocArrayTemp<WCHAR>((int)mii.cch);
        mii.dwTypeData = name;
        GetMenuItemInfoW(menu, i, TRUE, &mii);

        bool explicitKey = false;
        WCHAR key = MenuTitleAccessKey(name, &explicitKey);
        if (key != accel) {
            continue;
        }
        if (explicitKey) {
            return i;
        }
        if (firstLetterIdx < 0) {
            firstLetterIdx = i;
        }
    }
    return firstLetterIdx;
}

// Activate a menu bar button by accelerator key (Alt+letter).
// If accel is 0, activate the first menu item.
// Returns true if handled.
bool ActivateMenuBarByAccel(MainWindow* win, WCHAR accel) {
    if (!win->hwndMenuToolbar || !win->menu) {
        return false;
    }
    if (GetMenuItemCount(win->menu) <= 0) {
        return false;
    }
    // if accel is 0 (bare Alt press), open the first menu
    if (accel == 0) {
        return HandleMenuBarCommand(win, kMenuBarCmdFirst, true);
    }
    int idx = MenuBarTitleIndexForKey(win->menu, accel);
    if (idx < 0 || idx >= kMenuBarCmdOverflow - kMenuBarCmdFirst) {
        return false;
    }
    return HandleMenuBarCommand(win, kMenuBarCmdFirst + idx, true);
}
