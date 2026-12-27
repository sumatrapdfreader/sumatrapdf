/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#if !OS_WIN
#include "VirtKeys.h"
#endif
#include "Settings.h"
#include "Commands.h"
#include "ShortcutParse.h"
#include "Translations.h"
#include "Accelerators.h"

constexpr u8 kVirt = KeyShortcut::kVirtKey;
constexpr u8 kShift = KeyShortcut::kShiftKey;
constexpr u8 kCtrl = KeyShortcut::kCtrlKey;
constexpr u8 kAlt = KeyShortcut::kAltKey;
constexpr u8 kCmd = KeyShortcut::kCmdKey;

// note: even letter shortcuts like 'k' are marked as FVIRTKEY so that they
// work even on non-english keyboards (cyrillic, hebrew)
// VK_A is 'A' etc. which corresponds to 'a' key.
// To get 'A' need explicitly use FSHIFT.
// https://learn.microsoft.com/en-us/windows/win32/menurc/using-keyboard-accelerators?referrer=grok.com
// https://grok.com/share/bGVnYWN5_d83c2956-4ce2-4c74-ba4d-9794d1760ccb?rid=746312cc-7d0f-4479-abec-25c394652cac
// NOLINTBEGIN(modernize-use-designated-initializers)
static Accel gBuiltInAccelerators[] = {
    {{kVirt, 'K'}, CmdScrollUp},
    {{kVirt, 'J'}, CmdScrollDown},
    {{kVirt, 'H'}, CmdScrollLeft},
    {{kVirt, 'L'}, CmdScrollRight},
    {{kVirt, VK_UP}, CmdScrollUp},
    {{kVirt, VK_DOWN}, CmdScrollDown},
    {{kVirt, VK_LEFT}, CmdScrollLeft},
    {{kVirt, VK_RIGHT}, CmdScrollRight},

    {{kShift | kVirt, VK_UP}, CmdScrollUpHalfPage},
    {{kShift | kVirt, VK_DOWN}, CmdScrollDownHalfPage},

    {{kShift | kVirt, VK_LEFT}, CmdScrollLeftPage},
    {{kShift | kVirt, VK_RIGHT}, CmdScrollRightPage},

    {{kVirt, VK_NEXT}, CmdScrollDownPage},
    {{kVirt, VK_PRIOR}, CmdScrollUpPage},

    {{kVirt, VK_SPACE}, CmdScrollDownPage},
    {{kVirt, VK_RETURN}, CmdScrollDownPage},
    {{kCtrl | kVirt, VK_DOWN}, CmdScrollDownPage},

    {{kShift | kVirt, VK_SPACE}, CmdScrollUpPage},
    {{kShift | kVirt, VK_RETURN}, CmdScrollUpPage},
    {{kCtrl | kVirt, VK_UP}, CmdScrollUpPage},

    {{kVirt, 'N'}, CmdGoToNextPage},
    //{{kCtrl | kVirt, VK_NEXT}, CmdGoToNextPage},

    {{kVirt, 'P'}, CmdGoToPrevPage},
    //{{kCtrl | kVirt, VK_PRIOR}, CmdGoToPrevPage},

    {{kVirt, VK_HOME}, CmdGoToFirstPage},
    {{kCtrl | kVirt, VK_HOME}, CmdGoToFirstPage},
    {{kVirt, VK_END}, CmdGoToLastPage},
    {{kCtrl | kVirt, VK_END}, CmdGoToLastPage},

    {{kVirt, VK_BACK}, CmdNavigateBack},
    {{kAlt | kVirt, VK_LEFT}, CmdNavigateBack},
    {{kShift | kVirt, VK_BACK}, CmdNavigateForward},
    {{kAlt | kVirt, VK_RIGHT}, CmdNavigateForward},

    {{kCtrl | kVirt, 'O'}, CmdOpenFile},
    {{kShift | kCtrl | kVirt, VK_RIGHT}, CmdOpenNextFileInFolder},
    {{kShift | kCtrl | kVirt, VK_LEFT}, CmdOpenPrevFileInFolder},
    {{kShift | kCtrl | kVirt, VK_UP}, CmdNavigateFilesInFolder},
    {{kVirt, VK_F2}, CmdRenameFile},
    {{kCtrl | kVirt, 'W'}, CmdClose},
    {{kCtrl | kVirt, 'N'}, CmdNewWindow},
    {{kShift | kCtrl | kVirt, 'N'}, CmdDuplicateInNewWindow},
    {{kCtrl | kVirt, 'S'}, CmdSaveAs},
    //{{kShift | kCtrl | kVirt, 'S'}, CmdCreateShortcutToFile},

    {{kCtrl | kVirt, 'A'}, CmdSelectAll},
    {{kCtrl | kVirt, 'B'}, CmdFavoriteAdd},
    {{kCtrl | kVirt, 'C'}, CmdCopySelection},
    {{kCtrl | kVirt, VK_INSERT}, CmdCopySelection},
    {{kCtrl | kVirt, 'V'}, CmdPasteClipboardImage},
    {{kCtrl | kVirt, 'X'}, CmdCutAnnotation},
    {{kCtrl | kVirt, 'Z'}, CmdUndo},
    {{kShift | kCtrl | kVirt, 'Z'}, CmdRedo},
    {{kCtrl | kVirt, 'D'}, CmdProperties},
    {{kCtrl | kVirt, 'F'}, CmdFindFirst},
    {{kCtrl | kVirt, 'H'}, CmdFindReplace},
    {{kCtrl | kVirt, VK_OEM_5}, CmdToggleSplitView},
    {{kCtrl | kShift | kVirt, VK_OEM_5}, CmdToggleStackedSplit},
#if !OS_DARWIN
    {{kShift | kCtrl | kVirt, 'F'}, CmdFindInFiles},
    // a Mac has this for scrolling a page, see gPlatformAccelerators
    {{kAlt | kVirt, VK_DOWN}, CmdFindHistory},
#endif
    {{kCtrl | kVirt, 'G'}, CmdGoToPage},
    {{kVirt, 'G'}, CmdGoToPage},
    {{kCtrl | kVirt, 'K'}, CmdCommandPalette},
    //{{kAlt | kVirt, 'K'}, CmdCommandPaletteOnlyTabs}, // removed in 3.6
    // the palette's mode prefixes, typed as ASCII accelerators (any layout)
    {{0, '>'}, CmdCommandPalette},
    {{0, '@'}, CmdNavigateTabs},
    {{0, '#'}, CmdNavigateHistory},
    {{0, '$'}, CmdNavigateFavorites},
    {{0, '%'}, CmdNavigateTableOfContents},
    {{0, '&'}, CmdNavigateThumbnail},
    {{0, '*'}, CmdNavigateAnnotations},
    {{0, '='}, CmdQuickEditSettings},
    {{kShift | kCtrl | kVirt, 'S'}, CmdSaveAnnotations},
    {{kCtrl | kVirt, 'P'}, CmdPrint},
    {{kCtrl | kVirt, 'Q'}, CmdExit},
    {{kVirt, VK_ESCAPE}, CmdDefaultEsc},
    {{kCtrl | kVirt, 'Y'}, CmdZoomCustom},
    {{kCtrl | kVirt, '0'}, CmdZoomFitPage},
    {{kCtrl | kVirt, VK_NUMPAD0}, CmdZoomFitPage},
    {{kCtrl | kVirt, '1'}, CmdZoomActualSize},
    {{kCtrl | kVirt, VK_NUMPAD1}, CmdZoomActualSize},
    {{kCtrl | kVirt, '2'}, CmdZoomFitWidth},
    {{kCtrl | kVirt, VK_NUMPAD2}, CmdZoomFitWidth},
    {{kCtrl | kVirt, '3'}, CmdZoomFitContent},
    {{kCtrl | kVirt, VK_NUMPAD3}, CmdZoomFitContent},
    {{kCtrl | kVirt, '4'}, CmdZoomToSelection},
    {{kCtrl | kVirt, VK_NUMPAD4}, CmdZoomToSelection},
    {{kCtrl | kVirt, VK_ADD}, CmdZoomIn},
    {{kCtrl | kVirt, VK_SUBTRACT}, CmdZoomOut},
    {{kCtrl | kVirt, VK_OEM_MINUS}, CmdZoomOut},
    {{kCtrl | kVirt, '6'}, CmdSinglePageView},
    {{kCtrl | kVirt, VK_NUMPAD6}, CmdSinglePageView},
    {{kCtrl | kVirt, '7'}, CmdFacingView},
    {{kCtrl | kVirt, VK_NUMPAD7}, CmdFacingView},
    {{kCtrl | kVirt, '8'}, CmdBookView},
    {{kCtrl | kVirt, VK_NUMPAD8}, CmdBookView},
    {{kShift | kCtrl | kVirt, VK_ADD}, CmdRotateRight},
    {{kCtrl | kVirt, VK_OEM_PLUS}, CmdZoomIn},
    {{kShift | kCtrl | kVirt, VK_OEM_PLUS}, CmdRotateRight},
    {{kVirt, VK_F3}, CmdFindNext},
    {{kShift | kVirt, VK_F3}, CmdFindPrev},
    {{kCtrl | kVirt, VK_F3}, CmdFindNextSel},
    {{kShift | kCtrl | kVirt, VK_F3}, CmdFindPrevSel},
    {{kCtrl | kVirt, VK_F4}, CmdClose},
    {{kVirt, VK_F6}, CmdMoveFrameFocus},
    {{kVirt, VK_F7}, CmdSelectTextViaKeyboard},
    {{kCtrl | kVirt, VK_F7}, CmdNextPdfChange},
    {{kCtrl | kShift | kVirt, VK_F7}, CmdPrevPdfChange},
    {{kVirt, VK_F8}, CmdToggleToolbar},
    {{kShift | kVirt, VK_F8}, CmdToggleCaption},
    {{kVirt, VK_F9}, CmdToggleMenuBar},
    {{kCtrl | kVirt, 'L'}, CmdTogglePresentationMode},
    {{kVirt, VK_F5}, CmdTogglePresentationMode},
    {{kShift | kVirt, VK_F11}, CmdTogglePresentationMode},
    {{kShift | kCtrl | kVirt, 'L'}, CmdToggleFullscreen},
    {{kVirt, VK_F11}, CmdToggleFullscreen},
    {{kShift | kCtrl | kVirt, 'H'}, CmdToggleAutomaticallyScroll},
    {{kVirt, VK_F12}, CmdToggleBookmarks},
    {{kShift | kVirt, VK_F12}, CmdNavigateTableOfContents},
    {{kShift | kCtrl | kVirt, VK_SUBTRACT}, CmdRotateLeft},
    {{kShift | kCtrl | kVirt, VK_OEM_MINUS}, CmdRotateLeft},
    {{kShift | kCtrl | kVirt, 'T'}, CmdReopenLastClosedFile},
    {{kCtrl | kVirt, 'T'}, CmdNewTab},
    {{kAlt | kVirt, 'T'}, CmdTranslateSelectionTooltip},
    {{kCtrl | kVirt, VK_NEXT}, CmdNextTab},
    {{kCtrl | kVirt, VK_PRIOR}, CmdPrevTab},
    {{kCtrl | kShift | kVirt, VK_NEXT}, CmdMoveTabRight},
    {{kCtrl | kShift | kVirt, VK_PRIOR}, CmdMoveTabLeft},
    {{kCtrl | kVirt, VK_TAB}, CmdNextTabSmart},
    {{kCtrl | kShift | kVirt, VK_TAB}, CmdPrevTabSmart},
    {{kVirt, VK_F1}, CmdHelpOpenManual},
    // '?' i.e. Shift + '/'
    {{kShift | kVirt, VK_OEM_2}, CmdToggleKeyboardHelp},

    {{kVirt, 'A'}, CmdCreateAnnotHighlight},
    {{kVirt, 'U'}, CmdCreateAnnotUnderline},

    {{kVirt | kShift, 'I'}, CmdInvertColors},
    {{kVirt, 'I'}, CmdTogglePageInfo},

    {{kCtrl | kVirt, VK_DELETE}, CmdDeleteAnnotation},

    {{kVirt, 'Q'}, CmdCloseCurrentDocument},
    {{kVirt, 'R'}, CmdReloadDocument},
    {{kVirt, 'Z'}, CmdToggleZoom},
    {{kVirt, 'F'}, CmdToggleFullscreen},
    {{kShift | kVirt, 'F'}, CmdToggleKeyboardLinkFollowing},
    // '['
    {{kVirt, VK_OEM_4}, CmdRotateLeft},
    // ']'
    {{kVirt, VK_OEM_6}, CmdRotateRight},
    {{kVirt, 'M'}, CmdToggleCursorPosition},
    {{kVirt, 'W'}, CmdPresentationWhiteBackground},
    // for Logitech's wireless presenters which target PowerPoint's shortcuts
    // fVirt 0 makes this an ASCII accelerator: it matches the typed '.'
    // on any layout (VK_OEM_PERIOD is only the US-layout virtual key)
    {{0, '.'}, CmdPresentationBlackBackground},
    {{kVirt, 'C'}, CmdToggleContinuousView},

    // Shift + CreateAnnot*: cmd patched to "CmdCreateAnnot* openedit" before
    // the accelerator table is built, so they turn on Edit PDF mode.
    {{kVirt | kShift, 'A'}, CmdCreateAnnotHighlight},
    {{kVirt | kShift, 'U'}, CmdCreateAnnotUnderline},
};

// Per-platform layer over the table above:
//
//   gPlatformAccelerators   added first, so they win a key over a built-in
//                           and are the shortcut menus show for the command
//   IsDroppedOnPlatform()   built-ins that mean nothing on this platform
//   ToPlatformShortcut()    a built-in's key as this platform spells it
#if OS_DARWIN
static Accel gPlatformAccelerators[] = {
    // Find Next / Previous own Command+G; Go to Page moves where Preview has it
    {{kCmd | kVirt, 'G'}, CmdFindNext},
    {{kShift | kCmd | kVirt, 'G'}, CmdFindPrev},
    {{kAlt | kCmd | kVirt, 'G'}, CmdGoToPage},

    {{kCmd | kVirt, VK_OEM_COMMA}, CmdOptions},
    {{kCmd | kVirt, 'I'}, CmdProperties},
    {{kCmd | kVirt, 'D'}, CmdFavoriteAdd},
    {{kShift | kCmd | kVirt, VK_OEM_2}, CmdHelpOpenManual},

    // ⌘+ is ⇧⌘= on most keyboards: zoom, not the built-in rotate
    {{kShift | kCmd | kVirt, VK_OEM_PLUS}, CmdZoomIn},
    {{kShift | kCmd | kVirt, VK_OEM_MINUS}, CmdZoomOut},
    // Use Selection for Find
    {{kCmd | kVirt, 'E'}, CmdFindNextSel},
    {{kShift | kCmd | kVirt, 'W'}, CmdCloseWindow},

    {{kCmd | kVirt, '0'}, CmdZoomActualSize},
    {{kCmd | kVirt, VK_NUMPAD0}, CmdZoomActualSize},
    {{kCmd | kVirt, '9'}, CmdZoomFitPage},
    {{kCmd | kVirt, VK_NUMPAD9}, CmdZoomFitPage},

    {{kCtrl | kCmd | kVirt, 'F'}, CmdToggleFullscreen},
    {{kShift | kCmd | kVirt, 'F'}, CmdTogglePresentationMode},
    // Keep Control here since Command+Shift+F starts presentation mode.
    {{kShift | kCtrl | kVirt, 'F'}, CmdFindInFiles},
    {{kCtrl | kCmd | kVirt, 'S'}, CmdToggleBookmarks},
    {{kAlt | kCmd | kVirt, 'T'}, CmdToggleToolbar},

    // '{' and '}'
    {{kShift | kCmd | kVirt, VK_OEM_4}, CmdPrevTab},
    {{kShift | kCmd | kVirt, VK_OEM_6}, CmdNextTab},
    {{kCmd | kVirt, VK_OEM_4}, CmdNavigateBack},
    {{kCmd | kVirt, VK_OEM_6}, CmdNavigateForward},

    {{kCmd | kVirt, VK_UP}, CmdGoToFirstPage},
    {{kCmd | kVirt, VK_DOWN}, CmdGoToLastPage},
    {{kAlt | kVirt, VK_UP}, CmdScrollUpPage},
    {{kAlt | kVirt, VK_DOWN}, CmdScrollDownPage},

    // the key above Return is Backspace; a Mac calls it Delete
    {{kCmd | kVirt, VK_BACK}, CmdDeleteAnnotation},
};
#elif OS_LINUX
static Accel gPlatformAccelerators[] = {
    {{kCtrl | kVirt, VK_OEM_COMMA}, CmdOptions},
};
#else
// a zero-length array is not C++
static Accel gPlatformAccelerators[] = {
    {{0, 0}, 0},
};
#endif
// NOLINTEND(modernize-use-designated-initializers)

static bool IsDroppedOnPlatform(const KeyShortcut& sc) {
#if OS_DARWIN
    // Option+arrows move by word in a text field
    if (sc.alt && !sc.ctrl && (sc.vk == VK_LEFT || sc.vk == VK_RIGHT)) {
        return true;
    }
    // Windows idioms: Ctrl+F4 closes, Ctrl+Insert copies
    return sc.ctrl && (sc.vk == VK_F4 || sc.vk == VK_INSERT);
#else
    (void)sc;
    return false;
#endif
}

static KeyShortcut ToPlatformShortcut(KeyShortcut sc) {
#if OS_DARWIN
    // Command is what Ctrl is elsewhere. Switching tabs stays on Control.
    bool isTabKey = sc.vk == VK_TAB || sc.vk == VK_NEXT || sc.vk == VK_PRIOR;
    if (sc.ctrl && !isTabKey) {
        sc.ctrl = false;
        sc.cmd = true;
    }
#endif
    return sc;
}

static Accel* gAccels = nullptr;
static int gAccelsCount = 0;
static AccelStroke* gAccelStrokes = nullptr;
static int gAccelStrokesCount = 0;
#if OS_WIN
static HACCEL gAccelTables[(int)MarkupSelection::Count][3]{};
#endif

// Custom Shortcuts clone a unique command id, so the accelerator is stored
// under that id. Treat it as the original command when looking up bindings.
static bool AccelIsForCmd(const Accel& a, int cmdId) {
    if (a.cmd == cmdId) {
        return true;
    }
    // only a custom command can alias cmdId; the list walk below is per
    // accelerator per menu item, so skip it for built-in ids
    if (a.cmd < (int)CmdFirstCustom) {
        return false;
    }
    CustomCommand* cmd = FindCustomCommand(a.cmd);
    return cmd && cmd->origId == cmdId;
}

static int ResolveAccel(const Accel& a, MarkupSelection selection) {
    if (a.markup == MarkupSelection::None || selection == MarkupSelection::Text || a.markup == selection) {
        return a.cmd;
    }
    return a.fallbackCmd;
}

int ResolveMarkupShortcut(int cmd, MarkupSelection selection) {
    if (cmd >= (int)CmdFirstCustom && selection != MarkupSelection::Text) {
        for (int i = 0; i < gAccelsCount; i++) {
            if (gAccels[i].cmd == cmd) {
                return ResolveAccel(gAccels[i], selection);
            }
        }
    }
    return cmd;
}

#if OS_WASM
// Keys a page never gets, or that people need the browser to keep (reload,
// developer tools, the address bar). WasmShell.js asks the app about every
// other chord the browser would take.
bool IsBrowserReservedShortcut(const KeyShortcut& sc) {
    if (!sc.isVirt) {
        return false;
    }
    u16 k = sc.vk;
    if (sc.alt) {
        return k == VK_F4 || k == VK_LEFT || k == VK_RIGHT || k == VK_HOME;
    }
    if (!sc.ctrl && !sc.cmd) {
        return k == VK_F5 || k == VK_F12;
    }
    if (k == VK_TAB || k == VK_PRIOR || k == VK_NEXT || k == VK_F4 || k == VK_F5) {
        return true;
    }
    if (sc.shift) {
        return k == 'I' || k == 'J' || k == 'C' || k == 'N' || k == 'T' || k == 'W' || k == 'R' || k == VK_DELETE;
    }
    return k == 'R' || k == 'L' || k == 'W' || k == 'N' || k == 'T';
}

// The command bound to a key, or 0. ch is the character the key types, for
// shortcuts given as a character ('?', '+').
int WasmAcceleratorCmd(u16 vk, u32 ch, bool ctrl, bool shift, bool alt, MarkupSelection selection) {
    int n = 0;
    const Accel* accels = GetAcceleratorTable(n);
    for (int i = 0; i < n; i++) {
        const KeyShortcut& sc = accels[i].sc;
        if (sc.ctrl != ctrl || sc.alt != alt || sc.cmd) {
            continue;
        }
        bool match = sc.isVirt ? (sc.vk == vk && sc.shift == shift) : (ch != 0 && sc.vk == ch);
        if (match && !IsBrowserReservedShortcut(sc)) {
            return ResolveAccel(accels[i], selection);
        }
    }
    return 0;
}
#endif

// the key cmdId is bound to, appended to a menu string. Parsing shortcut
// strings lives in ShortcutParse.h.
TempStr AppendAccelKeyToMenuStringTemp(TempStr menuStr, int cmdId) {
    for (int i = 0; i < gAccelsCount; i++) {
        const Accel& a = gAccels[i];
#if OS_WASM
        // the menu shouldn't promise a key the browser keeps
        if (IsBrowserReservedShortcut(a.sc)) {
            continue;
        }
#endif
        if (AccelIsForCmd(a, cmdId)) {
            return AppendAccelKeyToMenuStringTemp(menuStr, a.sc);
        }
    }
    return menuStr;
}

// All keys bound to cmdId, formatted for display and joined with ", ", e.g.
// "↑, K" or "Ctrl + F". Returns empty when nothing is bound. maxCount caps how
// many bindings are listed (a command can have several, like arrows + hjkl).
// Reads the effective, user-override-aware table, so it shows what actually
// works right now.
TempStr ShortcutsForCmdTemp(int cmdId, int maxCount) {
    TempStr res = str::DupTemp(StrL(""));
    StrVec seen;
    int n = 0;
    for (int i = 0; i < gAccelsCount && n < maxCount; i++) {
        const Accel& a = gAccels[i];
        if (!AccelIsForCmd(a, cmdId)) {
            continue;
        }
#if OS_WASM
        if (IsBrowserReservedShortcut(a.sc)) {
            continue;
        }
#endif
        TempStr withTab = AppendAccelKeyToMenuStringTemp(StrL(""), a.sc);
        if (len(withTab) == 0 || withTab.s[0] != '\t') {
            continue;
        }
        TempStr key = Str(withTab.s + 1); // drop the leading '\t'
        if (len(key) == 0) {
            continue;
        }
        // skip a duplicate that formats to the same text (e.g. '+' and numpad '+')
        if (seen.Contains(key)) {
            continue;
        }
        seen.Append(key);
        if (n > 0) {
            res = str::JoinTemp(res, StrL(", "));
        }
        res = str::JoinTemp(res, key);
        n++;
    }
    return res;
}

static bool sameAccelKey(const Accel& a1, const Accel& a2) {
    return a1.sc.SameKey(a2.sc);
}

// clang-format off
static u16 gNotSafeKeys[] = {
    VK_LEFT,
    VK_RIGHT,
    VK_UP,
    VK_DOWN,
    VK_SPACE,
    VK_RETURN,
    VK_INSERT,
    VK_DELETE,
    VK_BACK,
    VK_HOME,
    VK_END,
    // like Home/End: a list or tree with the focus pages through its own items.
    // The find window's results list only got them once they stopped
    // accelerating to CmdScrollUpPage / CmdScrollDownPage (issue #6117)
    VK_PRIOR,
    VK_NEXT,
    VK_OEM_4,
    VK_OEM_6,
    VK_OEM_2 // '?' opens keyboard help, but must still type into edit controls
};
// clang-format on

// a hackish way to determine if we should allow processing a given
// accelerator in custom controls. This is to disable accelerators
// like 'n' or 'left arrow' in e.g. edit control so that they don't
// block regular processing of key events and mess up edit control
// at the same time, we do want most accelerators to be enabed even
// if edit or tree view control has focus
bool IsSafeAccel(const Accel& a) {
    u16 k = a.sc.vk;
    u8 mods = a.sc.Mods();
    if (mods == 0) {
        // regular keys like 'n', without any shift / alt modifier
        return false;
    }

    // regular keys are also coded as FVIRTKEY or FVIRTKEY | FSHIFT
    // so that they work based on virtual keyboard code to support
    // non-english keyboards
    if (k >= 'A' && k <= 'Z') {
        if (mods == kVirt) {
            return false;
        }
        if (mods == (kVirt | kShift)) {
            return false;
        }
    }

    // whitelist Alt + Left, Alt + Right to enable document
    // navigation when focus is in edit or tree control
    // https://github.com/sumatrapdfreader/sumatrapdf/issues/3688#issuecomment-1728271753
    if (mods == (kVirt | kAlt)) {
        if ((k == VK_LEFT) || (k == VK_RIGHT)) {
            return true;
        }
    }

    if ((mods == (kCtrl | kVirt) || mods == (kCmd | kVirt)) && (k == 'V')) {
        // Ctrl+V should work normally in edit controls (paste text)
        return false;
    }

    for (u16 notSafe : gNotSafeKeys) {
        if (notSafe == k) {
            return false;
        }
    }
    return true;
}

// Folder browsing (Ctrl+Shift+arrows) is meaningless to a tree view or to a
// document shown in the WebView2, but an edit control uses those keys to select
// by word. So it's safe everywhere except the edit table: after clicking a link
// in a .md / .html file the arrows stopped browsing the folder (issue #6089).
static bool isSafeOutsideEditAccel(const Accel& a, int cmd) {
    if (IsSafeAccel(a)) {
        return true;
    }
    // a plain arrow rebound to the command still has to move in the tree
    bool isChord = a.sc.ctrl || a.sc.alt || a.sc.cmd;
    if (!isChord) {
        return false;
    }
    return cmd == CmdOpenNextFileInFolder || cmd == CmdOpenPrevFileInFolder || cmd == CmdNavigateFilesInFolder ||
           cmd == CmdFindHistory;
}

// keys the tree uses to move / activate; those stay with the control even
// when a command is bound to them. Ctrl/Alt chords are still accelerators.
// PageUp / PageDown are not here: they scroll the document (issue #1841)
static bool isTreeNavKey(u16 k) {
    return k == VK_LEFT || k == VK_RIGHT || k == VK_UP || k == VK_DOWN || k == VK_HOME || k == VK_END ||
           k == VK_SPACE || k == VK_RETURN || k == VK_TAB || k == VK_ADD || k == VK_SUBTRACT || k == VK_MULTIPLY;
}

// tree: letter shortcuts (and everything else) run the command; only the
// navigation keys above, without Ctrl/Alt, are left for the tree
bool IsSafeTreeAccel(const Accel& a) {
    if (a.sc.ctrl || a.sc.alt || a.sc.cmd) {
        return true;
    }
    return !isTreeNavKey(a.sc.vk);
}

// Command bound to a key+modifiers among the accelerators that are "safe" to
// process while a custom control (edit / tree / WebView2-hosted CHM) has focus.
// Returns the command id, or 0 if none. Used to forward app shortcuts that a
// focused control would otherwise swallow.
int SafeAcceleratorCmd(u16 vk, bool ctrl, bool shift, bool alt, bool cmd, MarkupSelection selection) {
    u8 mods = kVirt;
    if (cmd) {
        mods |= kCmd;
    }
    if (ctrl) {
        mods |= kCtrl;
    }
    if (shift) {
        mods |= kShift;
    }
    if (alt) {
        mods |= kAlt;
    }
    for (int i = 0; i < gAccelsCount; i++) {
        const Accel& a = gAccels[i];
        if (a.sc.vk == vk && a.sc.Mods() == mods) {
            int resolved = ResolveAccel(a, selection);
            return isSafeOutsideEditAccel(a, resolved) ? resolved : 0;
        }
    }
    return 0;
}

// Command bound to a virtual key + modifiers, or 0. For keys that don't go
// through the accelerator table, e.g. mouse side buttons ("Ctrl + XButton1").
int AcceleratorCmd(u16 vk, bool ctrl, bool shift, bool alt, bool cmd) {
    u8 mods = kVirt;
    mods |= cmd ? kCmd : 0;
    mods |= ctrl ? kCtrl : 0;
    mods |= shift ? kShift : 0;
    mods |= alt ? kAlt : 0;
    for (int i = 0; i < gAccelsCount; i++) {
        const Accel& a = gAccels[i];
        if (a.sc.vk == vk && a.sc.Mods() == mods) {
            return a.cmd;
        }
    }
    return 0;
}

// The keypad's * rotates the page, so the '*' it types must not also run the
// ASCII accelerator (#6760). The character comes after the key, in an event of
// its own, so remember the last key pressed.
static bool gLastKeyIsKeypadMultiply = false;

void AcceleratorsOnKeyDown(int vk) {
    gLastKeyIsKeypadMultiply = vk == VK_MULTIPLY;
}

bool IsKeypadMultiplyChar(u32 ch) {
    return ch == '*' && gLastKeyIsKeypadMultiply;
}

// the command of an ASCII accelerator ({0, ch}, no modifiers): it matches
// the typed character, so it works on any keyboard layout
int AsciiAcceleratorCmd(u32 ch, MarkupSelection selection) {
    for (int i = 0; i < gAccelsCount; i++) {
        const Accel& a = gAccels[i];
        if (!a.sc.isVirt && a.sc.Mods() == 0 && a.sc.vk == ch) {
            return ResolveAccel(a, selection);
        }
    }
    return 0;
}

namespace {
enum class AccelSource {
    Custom,
    BuiltIn
};

struct AccelTablesBuilder {
    Accel* accels = nullptr;
    int nAccels = 0;

    void Add(Accel accel, AccelSource source = AccelSource::Custom);
};
} // namespace

void AccelTablesBuilder::Add(Accel accel, AccelSource source) {
    for (int i = 0; i < nAccels; i++) {
        if (sameAccelKey(accels[i], accel)) {
            Accel& existing = accels[i];
            if (source == AccelSource::BuiltIn && existing.markup != MarkupSelection::None &&
                existing.fallbackCmd == 0) {
                existing.fallbackCmd = accel.cmd;
            }
            return;
        }
    }
    accels[nAccels++] = accel;
}

// custom commands that define a shortcut; an upper bound for the tables
static int CountCustomShortcuts() {
    int n = 0;
    for (auto* curr = gFirstCustomCommand; curr; curr = curr->next) {
        if ((curr->id > 0) && !str::IsEmptyOrWhiteSpace(curr->key) && !IsGlobalShortcut(curr->key) &&
            curr->origId != CmdScreenshot) {
            n++;
        }
    }
    return n;
}

static void AddCustomShortcuts(AccelTablesBuilder& b) {
    for (auto* curr = gFirstCustomCommand; curr; curr = curr->next) {
        if ((curr->id <= 0) || str::IsEmptyOrWhiteSpace(curr->key)) {
            continue;
        }
        // global shortcuts are registered with the OS, not accelerators
        if (IsGlobalShortcut(curr->key) || curr->origId == CmdScreenshot) {
            continue;
        }
        Accel accel{};
        accel.cmd = curr->id;
        switch (curr->origId) {
            case CmdCreateAnnotHighlight:
                accel.markup = MarkupSelection::Rectangle;
                break;
            case CmdCreateAnnotUnderline:
            case CmdCreateAnnotStrikeOut:
            case CmdCreateAnnotSquiggly:
                accel.markup = MarkupSelection::Text;
                break;
        }
        if (ParseAccelShortcutString(curr->key, accel.sc)) {
            b.Add(accel);
        }
    }
}

// Replace Shift+CreateAnnot* built-ins with a "CmdCreateAnnot* openedit"
// custom command so those shortcuts turn on Edit PDF mode. orig cmd ids are
// snapshotted once: LoadSettings frees custom commands and this runs again
// with new ids.
static void PatchCreateAnnotEditAccelerators() {
    static int origCmds[dimofi(gBuiltInAccelerators)];
    static bool didInit = false;
    if (!didInit) {
        for (int i = 0; i < dimofi(gBuiltInAccelerators); i++) {
            origCmds[i] = gBuiltInAccelerators[i].cmd;
        }
        didInit = true;
    }
    for (int i = 0; i < dimofi(gBuiltInAccelerators); i++) {
        int origId = origCmds[i];
        const KeyShortcut& sc = gBuiltInAccelerators[i].sc;
        if (!sc.shift) {
            continue;
        }
        if (sc.ctrl || sc.alt) {
            continue;
        }
        if (origId < CmdCreateAnnotFirst || origId > CmdCreateAnnotLast) {
            continue;
        }
        Str name = GetCommandName(origId);
        if (len(name) == 0) {
            continue;
        }
        CustomCommand* cmd = CreateCommandFromDefinition(fmt("%s openedit", name));
        if (cmd) {
            gBuiltInAccelerators[i].cmd = cmd->id;
        }
    }
}

// The gpui view of the table: one stroke per accelerator, duplicates and
// shortcuts gpui has no name for dropped.
static bool StrokeDup(int cmd, Str stroke) {
    for (int j = 0; j < gAccelStrokesCount; j++) {
        if (gAccelStrokes[j].cmd == cmd && str::Eq(gAccelStrokes[j].stroke, stroke)) {
            return true;
        }
    }
    return false;
}

static void AddAccelStroke(const Accel& accel, Str stroke) {
    if (len(stroke) == 0 || StrokeDup(accel.cmd, stroke)) {
        return;
    }
    gAccelStrokes[gAccelStrokesCount++] = {str::Dup(stroke), accel.cmd, accel.markup};
}

static void BuildAcceleratorStrokes() {
    gAccelStrokes = AllocArray<AccelStroke>(gAccelsCount);
    gAccelStrokesCount = 0;
    for (int i = 0; i < gAccelsCount; i++) {
        // an ASCII accelerator matches the typed character (AsciiAcceleratorCmd),
        // not a key gpui could name
        if (!gAccels[i].sc.isVirt) {
            continue;
        }
        TempStr stroke = ShortcutToGpuiStroke(gAccels[i].sc);
        if (len(stroke) == 0) {
            logf("BuildAcceleratorStrokes: no gpui key name for vk 0x%x\n", gAccels[i].sc.vk);
            continue;
        }
        AddAccelStroke(gAccels[i], stroke);
    }
}

#if OS_WIN
static void BuildWinAcceleratorTables(HACCEL* tables, MarkupSelection selection) {
    ACCEL* all = AllocArrayTemp<ACCEL>(gAccelsCount);
    ACCEL* edit = AllocArrayTemp<ACCEL>(gAccelsCount);
    ACCEL* tree = AllocArrayTemp<ACCEL>(gAccelsCount);
    int nAll = 0;
    int nEdit = 0;
    int nTree = 0;

    for (int i = 0; i < gAccelsCount; i++) {
        const Accel& a = gAccels[i];
        int cmd = ResolveAccel(a, selection);
        if (!cmd) {
            continue;
        }
        ACCEL native{a.sc.Mods(), a.sc.vk, (WORD)cmd};
        all[nAll++] = native;
        if (IsSafeAccel(a)) {
            edit[nEdit++] = native;
        }
        if (IsSafeTreeAccel(a)) {
            tree[nTree++] = native;
        }
    }

    tables[0] = CreateAcceleratorTableW(all, nAll);
    tables[1] = CreateAcceleratorTableW(edit, nEdit);
    tables[2] = CreateAcceleratorTableW(tree, nTree);
    ReportIf(!tables[0] || !tables[1] || !tables[2]);
}
#endif

void CreateSumatraAcceleratorTable() {
    gShortcutLangCode = trans::GetCurrentLangCode;
    ReportIf(gAccels);

    PatchCreateAnnotEditAccelerators();

    // an upper bound: Add() appends at most one entry per call, and it's called
    // once per built-in and once per custom shortcut
    int nMax = dimofi(gBuiltInAccelerators) + dimofi(gPlatformAccelerators) + CountCustomShortcuts();

    AccelTablesBuilder b;
    // accels outlives us in gAccels, so it has to be a real allocation
    b.accels = AllocArray<Accel>(nMax);

    AddCustomShortcuts(b);
    // add built-in but only if the shortcut doesn't conflict with custom shortcut
    for (Accel accel : gPlatformAccelerators) {
        if (accel.cmd != 0) {
            b.Add(accel, AccelSource::BuiltIn);
        }
    }
    for (Accel accel : gBuiltInAccelerators) {
        if (IsDroppedOnPlatform(accel.sc)) {
            continue;
        }
        accel.sc = ToPlatformShortcut(accel.sc);
        b.Add(accel, AccelSource::BuiltIn);
    }

    gAccels = b.accels;
    gAccelsCount = b.nAccels;
}

void FreeAcceleratorTables() {
#if OS_WIN
    for (auto& tables : gAccelTables) {
        for (HACCEL& table : tables) {
            if (table) {
                DestroyAcceleratorTable(table);
                table = nullptr;
            }
        }
    }
#endif
    for (int i = 0; i < gAccelStrokesCount; i++) {
        str::FreePtr(&gAccelStrokes[i].stroke);
    }
    free(gAccelStrokes);
    gAccelStrokes = nullptr;
    gAccelStrokesCount = 0;
    free(gAccels);
    gAccels = nullptr;
    gAccelsCount = 0;
}

const Accel* GetAcceleratorTable(int& nOut) {
    if (!gAccels) {
        CreateSumatraAcceleratorTable();
    }
    nOut = gAccelsCount;
    return gAccels;
}

const AccelStroke* GetAcceleratorStrokes(int& nOut) {
    if (!gAccels) {
        CreateSumatraAcceleratorTable();
    }
    if (!gAccelStrokes) {
        BuildAcceleratorStrokes();
    }
    nOut = gAccelStrokesCount;
    return gAccelStrokes;
}

#if OS_WIN
HACCEL* GetAcceleratorTables(MarkupSelection selection) {
    if (!gAccels) {
        CreateSumatraAcceleratorTable();
    }
    HACCEL* tables = gAccelTables[(int)selection];
    if (!tables[0]) {
        BuildWinAcceleratorTables(tables, selection);
    }
    return tables;
}
#endif

#if IS_DEBUG
// Folder browsing has to keep working when focus is inside the document (the
// WebView2 that shows .md / .html) or the bookmarks tree (issue #6089)
bool Accelerators_UnitTestFolderNavIsSafe() {
    int n = 0;
    GetAcceleratorTable(n); // builds gAccels if it isn't built yet
    bool cmd = ToPlatformShortcut(KeyShortcut(kCtrl | kVirt, VK_RIGHT)).cmd;
    bool ctrl = !cmd;
    if (SafeAcceleratorCmd(VK_RIGHT, ctrl, true, false, cmd) != CmdOpenNextFileInFolder) {
        return false;
    }
    if (SafeAcceleratorCmd(VK_LEFT, ctrl, true, false, cmd) != CmdOpenPrevFileInFolder) {
        return false;
    }
    if (SafeAcceleratorCmd(VK_UP, ctrl, true, false, cmd) != CmdNavigateFilesInFolder) {
        return false;
    }
#if !OS_DARWIN
    // opens the find history from a document in the WebView2 too
    if (SafeAcceleratorCmd(VK_DOWN, false, false, true) != CmdFindHistory) {
        return false;
    }
#endif
    // a bare arrow still belongs to the control, so it can scroll / move the selection
    return SafeAcceleratorCmd(VK_RIGHT, false, false, false) == 0;
}

// bookmarks / favorites tree: letter shortcuts run the command (e.g. t bound
// to CmdToggleBookmarks); arrows stay on the tree
bool Accelerators_UnitTestTreeTakesLetters() {
    Accel letter{{kVirt, 'T'}, CmdToggleBookmarks};
    if (!IsSafeTreeAccel(letter)) {
        return false;
    }
    Accel up{{kVirt, VK_UP}, CmdScrollUp};
    if (IsSafeTreeAccel(up)) {
        return false;
    }
    Accel pgDn{{kVirt, VK_NEXT}, CmdScrollDownPage};
    if (!IsSafeTreeAccel(pgDn)) {
        return false;
    }
    Accel enter{{kVirt, VK_RETURN}, CmdScrollDownPage};
    if (IsSafeTreeAccel(enter)) {
        return false;
    }
    Accel ctrlUp{{kCtrl | kVirt, VK_UP}, CmdScrollUpPage};
    return IsSafeTreeAccel(ctrlUp);
}

bool Accelerators_UnitTestCreateAnnotEdit() {
    int nAccels = 0;
    GetAcceleratorTable(nAccels);
    bool plainA = false;
    bool shiftA = false;
    bool plainU = false;
    bool shiftU = false;
    for (int i = 0; i < gAccelsCount; i++) {
        const Accel& a = gAccels[i];
        if (a.sc.vk != 'A' && a.sc.vk != 'U') {
            continue;
        }
        if (a.sc.Mods() == kVirt) {
            if (a.sc.vk == 'A') {
                plainA = a.cmd == CmdCreateAnnotHighlight;
            } else {
                plainU = a.cmd == CmdCreateAnnotUnderline;
            }
            continue;
        }
        if (a.sc.Mods() != (kVirt | kShift)) {
            continue;
        }
        CustomCommand* cmd = FindCustomCommand(a.cmd);
        if (!cmd || !GetCommandBoolArg(cmd, kCmdArgOpenEdit, false)) {
            continue;
        }
        if (a.sc.vk == 'A') {
            shiftA = cmd->origId == CmdCreateAnnotHighlight;
        } else {
            shiftU = cmd->origId == CmdCreateAnnotUnderline;
        }
    }
    return plainA && shiftA && plainU && shiftU;
}

// Shortcuts entries clone a unique command id; help/menus must still list
// that key on the original command.
bool Accelerators_UnitTestCustomShortcutShown() {
    int nAccels = 0;
    GetAcceleratorTable(nAccels);
    auto* base = CreateCommandFromDefinition(StrL("CmdOpenFile"));
    if (!base) {
        return false;
    }
    auto* cmd = CloneCustomCommand(base, {}, StrL("Ctrl + Shift + F24"));
    if (!cmd || cmd->id == CmdOpenFile) {
        return false;
    }
    FreeAcceleratorTables();
    CreateSumatraAcceleratorTable();
    TempStr keys = ShortcutsForCmdTemp(CmdOpenFile, 8);
#if OS_DARWIN
    return str::Contains(keys, StrL("\u2303\u21e7"
                                    "F24"));
#else
    return str::Contains(keys, StrL("Ctrl + Shift + F24"));
#endif
}
#endif
