/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Everything that talks to darkmodelib. The rest of the app calls the functions
// in DarkMode.h and never names DarkMode:: itself, so the conditions that
// used to be repeated at ~40 call sites - is the library compiled in, is it
// enabled, is the current theme the default one - live here instead.

#include "base/Base.h"

#include <commdlg.h>
#include <uxtheme.h>
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AppTools.h"
#include "Theme.h"
#include "gui/win/TabsCtrl.h"

#include "DarkModeSubclass.h" // IWYU pragma: keep
#include "DarkMode.h"

// without darkmodelib, dialogs in a dark theme keep light title bars and
// controls (black checkbox labels on a black background)
#if !defined(_DARKMODELIB_NOT_USED)
static bool gUseDarkModeLib = true;
#else
static bool gUseDarkModeLib = false;
#endif

// Checkbox and radio labels: a themed button ignores the text color we answer
// WM_CTLCOLORSTATIC with and draws the label in the system theme's (black)
// color. darkmodelib paints them itself, but only on Windows 10 21H2 and later
// (dmlib::isEnabled()); on Windows 7 and older Windows 10 a dark theme had black
// labels on a black background (#6689). There we turn visual styles off for
// them, and an unthemed button uses our colors (Checkbox::OnMessageReflect).
static BOOL CALLBACK SetCheckboxThemeProc(HWND hwnd, LPARAM unthemed) {
    WCHAR cls[16];
    if (!GetClassNameW(hwnd, cls, dimof(cls)) || _wcsicmp(cls, WC_BUTTONW) != 0) {
        return TRUE;
    }
    LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    switch (style & BS_TYPEMASK) {
        case BS_CHECKBOX:
        case BS_AUTOCHECKBOX:
        case BS_3STATE:
        case BS_AUTO3STATE:
        case BS_RADIOBUTTON:
        case BS_AUTORADIOBUTTON:
            if ((style & BS_PUSHLIKE) == 0) {
                SetWindowTheme(hwnd, unthemed ? L"" : nullptr, unthemed ? L"" : nullptr);
            }
            break;
    }
    return TRUE;
}

static void ApplyCheckboxColorsWithoutDarkModeLib(HWND hwnd) {
    if (!hwnd || (gUseDarkModeLib && DarkMode::isAtLeastWindows10())) {
        return;
    }
    // the default theme has the system's colors: keep the native look
    EnumChildWindows(hwnd, SetCheckboxThemeProc, IsCurrentThemeDefault() ? 0 : 1);
}

bool DarkModeIsActive() {
    return gUseDarkModeLib && DarkMode::isEnabled();
}

void DarkModeInit() {
    // WindowBase::UpdateTheme() re-applies dark mode through this hook, so
    // gui/ never names darkmodelib. Installed even when the lib isn't used:
    // DarkModeApplyToWindow() no-ops then
    gWindowBaseApplyDarkMode = DarkModeApplyToWindow;
    // tests: behave as on an OS darkmodelib doesn't support (Windows 7)
    if (len(GetEnvVariableTemp(StrL("SUMATRA_TEST_NO_DARKMODELIB"))) > 0) {
        gUseDarkModeLib = false;
    }
    if (!gUseDarkModeLib) {
        return;
    }
    DarkMode::initDarkMode();
    DarkMode::setColorizeTitleBarConfig(true);
}

// push the current palette (which may be the system's, in high contrast mode)
// to darkmodelib, which draws the controls we don't draw ourselves
void DarkModeApplyThemeColors() {
    if (!gUseDarkModeLib) {
        return;
    }
    // TODO: we should apply themes to every theme other than 0
    // but in Solarized Light in Find dialog's input field text is invisible i.e. black
    // UINT mode = themeIdx == 0 ? kModeClassic : kModeDark;
    const bool isDarkCol = DarkMode::isColorDark(ThemeWindowControlBackgroundColor());
    DarkMode::DarkModeType modeType = DarkMode::DarkModeType::light;
    if (isDarkCol) {
        modeType = DarkMode::DarkModeType::dark;
    } else if (IsCurrentThemeDefault()) {
        modeType = DarkMode::DarkModeType::classic;
    }
    const UINT mode = static_cast<UINT>(modeType);
    DarkMode::setDarkModeConfigEx(mode);
    DarkMode::setDefaultColors(false);

    DarkMode::setBackgroundColor(ThemeWindowBackgroundColor());
    DarkMode::setCtrlBackgroundColor(ThemeWindowControlBackgroundColor());
    Color ctrlBg = ThemeWindowControlBackgroundColor();
    DarkMode::setHotBackgroundColor(ThemeHotBackgroundColor());
    DarkMode::setTextColor(ThemeWindowTextColor());
    DarkMode::setDarkerTextColor(ThemeWindowDarkerTextColor());
    DarkMode::setDisabledTextColor(ThemeWindowTextDisabledColor());
    DarkMode::setDlgBackgroundColor(ctrlBg);
    DarkMode::setLinkTextColor(ThemeWindowLinkColor());
    DarkMode::setEdgeColor(ThemeEdgeColor());
    DarkMode::setHotEdgeColor(ThemeHotEdgeColor());
    DarkMode::setDisabledEdgeColor(ThemeDisabledEdgeColor());
    DarkMode::setErrorBackgroundColor(ThemeErrorBackgroundColor());
    DarkMode::updateThemeBrushesAndPens();
    DarkMode::updateCommonDlgsBrushes();

    DarkMode::setViewTextColor(ThemeWindowTextColor());
    DarkMode::setViewBackgroundColor(ThemeWindowControlBackgroundColor());
    DarkMode::calculateTreeViewStyle();
}

void DarkModeRememberTreeViewStyle() {
    if (!gUseDarkModeLib) {
        return;
    }
    DarkMode::setPrevTreeViewStyle();
}

void ThemeStartPlatformColors() {
    DarkModeApplyThemeColors();
}

void ThemeApplyPlatformColors() {
    GuiColorsInitIfNeeded();
    gGuiColorsFromSystem = false;

    Color text = ThemeWindowTextColor();
    Color disabled = ThemeWindowTextDisabledColor();
    Color link = ThemeWindowLinkColor();
    Color ctlBg = ThemeWindowControlBackgroundColor();
    Color edge = ThemeEdgeColor();
    Color hotEdge = ThemeHotEdgeColor();

    gColsText[kColText] = text;
    gColsLink[kColText] = link;

    gColsBtn[kColBtnText] = text;
    gColsBtn[kColBtnBg] = AccentColor(ctlBg, 14);
    gColsBtn[kColBtnBgHover] = AccentColor(ctlBg, 28);
    gColsBtn[kColBtnBorder] = edge;
    gColsBtn[kColBtnTextDisabled] = disabled;

    gColsBtnDefault[kColBtnText] = text;
    gColsBtnDefault[kColBtnBg] = AccentColor(ctlBg, 26);
    gColsBtnDefault[kColBtnBgHover] = AccentColor(ctlBg, 40);
    gColsBtnDefault[kColBtnBorder] = hotEdge;
    gColsBtnDefault[kColBtnTextDisabled] = disabled;

    gColsIconBtn[kColIconBtnBgHover] = AccentColor(ctlBg, 20);
    gColsIconBtn[kColIconBtnBgSelected] = AccentColor(ctlBg, 36);
    gColsIconBtn[kColIconBtnChevron] = text;
    gColsIconBtn[kColIconBtnChevronDisabled] = disabled;

    gColsListBox[kColListText] = text;
    gColsListBox[kColListBg] = ctlBg;
    gColsListBox[kColListSel] = AccentColor(ctlBg, 25);
    gColsListBox[kColListSelFocused] = AccentColor(ctlBg, 45);
    gColsListBox[kColListScrollbar] = AccentColor(ctlBg, 60);

    gColsSplitter[kColSplitterBg] = ctlBg;
    gColsLine[kColLineFg] = edge;

    gColsSlider[kColSliderTrack] = AccentColor(ctlBg, 40);
    gColsSlider[kColSliderFill] = text;
    gColsSlider[kColSliderThumb] = text;
    gColsSlider[kColSliderThumbHover] = AccentColor(text, 20);

    gColsRichText[kColRichText] = text;
    gColsRichText[kColRichLink] = link;
    gColsRichText[kColRichBg] = ctlBg;

    gColsTab[kColTabText] = text;
    gColsTab[kColTabActiveText] = ThemeActiveTabTextColor();
    gColsTab[kColTabBarBg] = ThemeTabBarBackgroundColor();
    gColsTab[kColTabBg] = ThemeActiveTabBackgroundColor();
    gColsTab[kColTabInactiveBg] = ThemeInactiveTabBackgroundColor();

    gColsWin[kColWinText] = text;
    gColsWin[kColWinBg] = ctlBg;
    gColsEdit[kColEditBottomBorder] = edge;
}

void ThemeFinishPlatformColors() {
    DarkModeRememberTreeViewStyle();
}

void DarkModeApplyToWindow(HWND hwnd) {
    ApplyCheckboxColorsWithoutDarkModeLib(hwnd);
    if (!gUseDarkModeLib) {
        return;
    }
    DarkMode::setDarkWndSafe(hwnd);
}

void DarkModeApplyToWindowAndEraseBg(HWND hwnd) {
    ApplyCheckboxColorsWithoutDarkModeLib(hwnd);
    if (!gUseDarkModeLib) {
        return;
    }
    DarkMode::setDarkWndSafe(hwnd);
    DarkMode::setWindowEraseBgSubclass(hwnd);
}

void DarkModeApplyToTitleBar(HWND hwnd) {
    if (!gUseDarkModeLib) {
        return;
    }
    DarkMode::setDarkTitleBarEx(hwnd, true);
}

// Some of our popup windows create their children after the window itself, and
// darkmodelib only themes the children that exist when it is called - so they
// call this once the children are there (issues #5894, #5895).
void DarkModeApplyToPopupWindow(HWND hwnd) {
    ApplyCheckboxColorsWithoutDarkModeLib(hwnd);
    if (!gUseDarkModeLib) {
        return;
    }
    DarkMode::setDarkTitleBarEx(hwnd, true);
    if (IsCurrentThemeDefault()) {
        return;
    }
    // darkmodelib answers WM_CTLCOLORLISTBOX for a combo's drop-down here (the
    // combo forwards it to us); without this subclass the list keeps the
    // system colors and is white in a dark theme (issue #6083)
    DarkMode::setWindowCtlColorSubclass(hwnd);
    DarkMode::setChildCtrlsSubclassAndTheme(hwnd);
    DarkMode::setWindowNotifyCustomDrawSubclass(hwnd);
}

void DarkModeApplyToMenuWindow(HWND hwnd) {
    if (!DarkModeIsActive() || !hwnd) {
        return;
    }
    DarkMode::setDarkTitleBarEx(hwnd, false);
}

void DarkModeApplyToMenuBar(HWND hwndRebar) {
    if (!gUseDarkModeLib) {
        return;
    }
    DarkMode::setWindowNotifyCustomDrawSubclass(hwndRebar);
    DarkMode::setChildCtrlsSubclassAndTheme(hwndRebar);
}

void DarkModeApplyToChildControls(HWND hwnd) {
    ApplyCheckboxColorsWithoutDarkModeLib(hwnd);
    if (!gUseDarkModeLib || IsCurrentThemeDefault()) {
        return;
    }
    DarkMode::setChildCtrlsSubclassAndTheme(hwnd);
}

// Infotip colors come from TooltipApplyColors (unthemed TTM_SETTIP*).
// DarkMode_Explorer would ignore those colors and, with Windows in light
// mode, leave a white bubble (issue #6000).
static void ApplyToInfotip(MainWindow* win) {
    if (!win || !win->infotip || !win->infotip->hwnd) {
        return;
    }
    win->infotip->SetFont(GetAppFont());
}

void DarkModeApplyToNewFrame(MainWindow* win) {
    if (!gUseDarkModeLib || IsCurrentThemeDefault()) {
        return;
    }
    DarkMode::setDarkTitleBarEx(win->hwndFrame, true);
    DarkMode::setChildCtrlsSubclassAndTheme(win->hwndFrame);
    DarkMode::removeTabCtrlSubclass(win->tabsCtrl->hwnd);
    DarkMode::setDarkScrollBar(win->hwndCanvas);
    DarkMode::setWindowMenuBarSubclass(win->hwndFrame);
    ApplyToInfotip(win);
}

// ChooseColorW with darkmodelib's hook so the system color dialog follows the
// current theme (darkmodelib 0.76).
bool DarkModeChooseColor(tagCHOOSECOLORW* cc) {
    if (!cc) {
        return false;
    }
    if (gUseDarkModeLib) {
        return DarkMode::darkChooseColorW(cc);
    }
    return ChooseColorW(cc);
}

void DarkModeApplyToFrameAfterThemeChange(MainWindow* win) {
    if (!gUseDarkModeLib) {
        return;
    }
    DarkMode::setDarkTitleBarEx(win->hwndFrame, true);
    DarkMode::setChildCtrlsTheme(win->hwndFrame);
    if (win->tabsCtrl) {
        DarkMode::removeTabCtrlSubclass(win->tabsCtrl->hwnd);
    }
    DarkMode::setDarkScrollBar(win->hwndCanvas);
    DarkMode::setWindowMenuBarSubclass(win->hwndFrame);
    ApplyToInfotip(win);
}
