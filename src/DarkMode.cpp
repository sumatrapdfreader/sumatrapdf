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

// override darkmodelib's WM_CTLCOLOR* for native controls sitting on a dialog card
constexpr UINT_PTR kCardCtlColorSubclassId = 0x5ca4dc01;

static LRESULT CALLBACK CardCtlColorSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, CardCtlColorSubclass, id);
    } else if (msg == WM_CTLCOLORLISTBOX && ThemeIsWin11()) {
        HWND child = (HWND)lp;
        if (child && (GetWindowLongPtrW(child, GWL_STYLE) & LBS_COMBOBOX)) {
            Color bg = Win11FlyoutBgColor();
            SetBkColor((HDC)wp, bg);
            SetTextColor((HDC)wp, ThemeWindowTextColor());
            static Color cachedBg = kColorUnset;
            static HBRUSH cachedBr = nullptr;
            if (!cachedBr || cachedBg != bg) {
                if (cachedBr) {
                    DeleteObject(cachedBr);
                }
                cachedBg = bg;
                cachedBr = CreateSolidBrush(bg);
            }
            return (LRESULT)cachedBr;
        }
    } else if ((msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN) && ThemeIsWin11()) {
        // the text color and the rest from the usual answer
        LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
        HWND child = (HWND)lp;
        // a WinUI TextBox (Edit::winuiFill) fills itself, on a card or not
        // (read-only / disabled edits send WM_CTLCOLORSTATIC instead of EDIT)
        if (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORSTATIC) {
            if (HBRUSH br = EditWinUIFillBrush(child, (HDC)wp)) {
                return (LRESULT)br;
            }
        }
        ControlBase* c = ControlFromHwnd(child);
        Color card = HwndCardColorUnderChild(child);
        if (c && card != kColorUnset && c->bgColor == card) {
            SetBkColor((HDC)wp, card);
            return (LRESULT)c->BackgroundBrush();
        }
        return res;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// installed after darkmodelib's subclass, so it runs first
static void SetCardCtlColorSubclass(HWND hwnd) {
    if (hwnd && ThemeIsWin11() && WindowBaseFromHwnd(hwnd)) {
        SetWindowSubclass(hwnd, CardCtlColorSubclass, kCardCtlColorSubclassId, 0);
    }
}

bool DarkModeIsActive() {
    return gUseDarkModeLib && DarkMode::isEnabled();
}

void DarkModeInit() {
    // WindowBase::UpdateTheme() re-applies dark mode through this hook, so
    // gui/ never names darkmodelib. Installed even when the lib isn't used:
    // DarkModeApplyToWindow() no-ops then
    gWindowBaseApplyDarkMode = DarkModeApplyToWindow;
    gWindowBaseApplyMenuDarkMode = DarkModeApplyToMenuWindow;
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
    // Windows 11 themes: Mica backdrop in the native title bars of our windows
    // and dialogs (Windows 11 22H2+; darkmodelib skips it on older systems).
    // DWMSBT_AUTO lets other themes keep the system default
    constexpr UINT kSbtAuto = 0;       // DWMSBT_AUTO
    constexpr UINT kSbtMainWindow = 2; // DWMSBT_MAINWINDOW (Mica)
    DarkMode::setMicaConfig(ThemeIsWin11() ? kSbtMainWindow : kSbtAuto);
    // a colorized title bar is a solid DWMWA_CAPTION_COLOR, which covers the
    // Mica; the Windows 11 themes leave the caption (and its text) to DWM
    DarkMode::setColorizeTitleBarConfig(!ThemeIsWin11());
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
    bool win11 = ThemeIsWin11();
    // fonts already handed out keep their face until the next settings reload
    SetPreferredAutoGuiFont(win11 ? StrL("Segoe UI Variable Text") : Str());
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
    gColsTab[kColTabBg] = ThemeActiveTabBackgroundColor();
    gColsTab[kColTabInactiveBg] = ThemeInactiveTabBackgroundColor();

    gColsWin[kColWinText] = text;
    gColsWin[kColWinBg] = ctlBg;
    gColsEdit[kColEditBottomBorder] = edge;
    gGuiRoundedPopups = win11;
    gGfxRoundedRectTakesRadius = win11;
    if (win11) {
        bool lightBg = IsLightColor(ctlBg);
        Color strong = lightBg ? MkGray(0x86) : MkGray(0x9a);
        Color accent = ThemeHotEdgeColor();
        // Match Windows 11 Explorer's clean input boxes: soft uniform border at
        // rest, 2 DIP accent bottom line only while focused.
        gColsEdit[kColEditFrameBottom] = kColorUnset;
        gColsEdit[kColEditFocusLine] = accent;
        gColBtnAccentFill = accent;
        gColBtnAccentText = IsLightColor(accent) ? kColBlack : kColWhite;
        gColBtnControlFill = BlendOver(kColWhite, ctlBg, lightBg ? 0xb3 : 0x0f);
        gColsBtn[kColBtnBg] = gColBtnControlFill;
        gColsBtn[kColBtnBgHover] = lightBg ? BlendOver(MkGray(0xf9), ctlBg, 0x80) : BlendOver(kColWhite, ctlBg, 0x15);
        gColsBtn[kColBtnBorder] =
            lightBg ? BlendOver(kColBlack, gColBtnControlFill, 0x0f) : BlendOver(kColWhite, gColBtnControlFill, 0x12);
        gColsBtnDefault[kColBtnText] = gColBtnAccentText;
        gColsBtnDefault[kColBtnBg] = accent;
        gColsBtnDefault[kColBtnBgHover] = BlendOver(accent, ctlBg, 0xe6);
        gColsBtnDefault[kColBtnBorder] = accent;
        gColsSlider[kColSliderTrack] = strong;
        gColsSlider[kColSliderFill] = accent;
        gColsSlider[kColSliderThumb] = accent;
        gColsSlider[kColSliderThumbHover] = BlendOver(accent, ctlBg, 0xe6);
        Color subtleHover = Win11ListHoverColor(ctlBg);
        Color secondaryText = ThemeWindowDarkerTextColor();
        gColsIconBtn[kColIconBtnBgHover] = subtleHover;
        gColsIconBtn[kColIconBtnBgSelected] = subtleHover;
        gColsIconBtn[kColIconBtnChevron] = secondaryText;
        gColsCloseBtn[kColCloseX] = secondaryText;
        gColsListBox[kColListSel] = Win11ListSelectionColor(ctlBg, false);
        gColsListBox[kColListSelFocused] = Win11ListSelectionColor(ctlBg, true);
        gColsListBox[kColListScrollbar] = strong;
        gColsLine[kColLineFg] = Win11DividerColor(ctlBg);
        gColsEdit[kColEditBottomBorder] = gColsBtn[kColBtnBorder];
    } else {
        gColsEdit[kColEditFrameBottom] = kColorUnset;
        gColsEdit[kColEditFocusLine] = kColorUnset;
        gColBtnAccentFill = kColorUnset;
        gColBtnAccentText = kColorUnset;
        gColBtnControlFill = kColorUnset;
        gColsCloseBtn[kColCloseX] = MkRgb(0xa0, 0xa0, 0xa0);
    }
}

void ThemeFinishPlatformColors() {
    DarkModeRememberTreeViewStyle();
}

void DarkModeApplyToWindow(HWND hwnd) {
    ApplyCheckboxColorsWithoutDarkModeLib(hwnd);
    if (!gUseDarkModeLib) {
        return;
    }
    if (!ThemeIsWin11()) {
        // reset Win11 unthemed edits BEFORE darkmodelib re-applies Classic Dark theme
        EditsRaiseRoundedFrames(hwnd);
    }
    DarkMode::setDarkWndSafe(hwnd);
    SetCardCtlColorSubclass(hwnd);
    DropDownsRaiseRoundedFrames(hwnd);
    if (ThemeIsWin11()) {
        EditsRaiseRoundedFrames(hwnd);
    }
    CheckboxesRaiseWinUIPaint(hwnd);
}

void DarkModeApplyToWindowAndEraseBg(HWND hwnd) {
    ApplyCheckboxColorsWithoutDarkModeLib(hwnd);
    if (!gUseDarkModeLib) {
        return;
    }
    if (!ThemeIsWin11()) {
        EditsRaiseRoundedFrames(hwnd);
    }
    DarkMode::setDarkWndSafe(hwnd);
    DarkMode::setWindowEraseBgSubclass(hwnd);
    // after darkmodelib's: the controls on a card take its fill (Windows 11)
    SetCardCtlColorSubclass(hwnd);
    DropDownsRaiseRoundedFrames(hwnd);
    if (ThemeIsWin11()) {
        EditsRaiseRoundedFrames(hwnd);
    }
    CheckboxesRaiseWinUIPaint(hwnd);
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
        // still clear any stale Win11 margins / DWM corners / unthemed edits
        DropDownsRaiseRoundedFrames(hwnd);
        EditsRaiseRoundedFrames(hwnd);
        CheckboxesRaiseWinUIPaint(hwnd);
        return;
    }
    if (!ThemeIsWin11()) {
        EditsRaiseRoundedFrames(hwnd);
    }
    // darkmodelib answers WM_CTLCOLORLISTBOX for a combo's drop-down here (the
    // combo forwards it to us); without this subclass the list keeps the
    // system colors and is white in a dark theme (issue #6083)
    DarkMode::setWindowCtlColorSubclass(hwnd);
    DarkMode::setChildCtrlsSubclassAndTheme(hwnd);
    DarkMode::setWindowNotifyCustomDrawSubclass(hwnd);
    SetCardCtlColorSubclass(hwnd);
    DropDownsRaiseRoundedFrames(hwnd);
    if (ThemeIsWin11()) {
        EditsRaiseRoundedFrames(hwnd);
    }
    CheckboxesRaiseWinUIPaint(hwnd);
}

void DarkModeApplyToMenuWindow(HWND hwnd) {
    if (!hwnd || GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId()) {
        return;
    }
    if (DarkModeIsActive()) {
        DarkMode::setDarkTitleBarEx(hwnd, false);
    }
    if (ThemeIsWin11()) {
        HwndSetPopupCornersAndBorder(hwnd, true, (COLORREF)Win11FlyoutBorderColor());
    } else {
        HwndSetPopupCornersAndBorder(hwnd, false, 0);
    }
}

static BOOL CALLBACK ApplyMenuDarkModeProc(HWND hwnd, LPARAM) {
    WCHAR cls[32]{};
    if (GetClassNameW(hwnd, cls, dimof(cls)) > 0 && wcscmp(cls, L"#32768") == 0) {
        DarkModeApplyToMenuWindow(hwnd);
    }
    return TRUE;
}

void DarkModeApplyToThreadMenus() {
    EnumThreadWindows(GetCurrentThreadId(), ApplyMenuDarkModeProc, 0);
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
        DropDownsRaiseRoundedFrames(hwnd);
        EditsRaiseRoundedFrames(hwnd);
        CheckboxesRaiseWinUIPaint(hwnd);
        return;
    }
    if (!ThemeIsWin11()) {
        EditsRaiseRoundedFrames(hwnd);
    }
    // darkmodelib answers WM_CTLCOLORLISTBOX for a combo's drop-down on the
    // parent window (see DarkModeApplyToPopupWindow, issue #6083). Only in the
    // Windows 11 themes: the classic ones stay as they were
    if (ThemeIsWin11()) {
        DarkMode::setWindowCtlColorSubclass(hwnd);
    }
    DarkMode::setChildCtrlsSubclassAndTheme(hwnd);
    SetCardCtlColorSubclass(hwnd);
    DropDownsRaiseRoundedFrames(hwnd);
    if (ThemeIsWin11()) {
        EditsRaiseRoundedFrames(hwnd);
    }
    CheckboxesRaiseWinUIPaint(hwnd);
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

bool DarkModeMicaAvailable() {
    if (!gUseDarkModeLib) {
        return false;
    }
    constexpr DWORD kWin11Build22H2 = 22621;
    return DarkMode::getWindowsBuildNumber() >= kWin11Build22H2;
}

void DarkModeApplyToNewFrame(MainWindow* win) {
    if (!gUseDarkModeLib || IsCurrentThemeDefault()) {
        return;
    }
    if (!ThemeIsWin11()) {
        EditsRaiseRoundedFrames(win->hwndFrame);
    }
    DarkMode::setDarkTitleBarEx(win->hwndFrame, true);
    DarkMode::setChildCtrlsSubclassAndTheme(win->hwndFrame);
    DarkMode::removeTabCtrlSubclass(win->tabsCtrl->hwnd);
    DarkMode::setDarkScrollBar(win->hwndCanvas);
    DarkMode::setWindowMenuBarSubclass(win->hwndFrame);
    DropDownsRaiseRoundedFrames(win->hwndFrame);
    if (ThemeIsWin11()) {
        EditsRaiseRoundedFrames(win->hwndFrame);
    }
    CheckboxesRaiseWinUIPaint(win->hwndFrame);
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
    if (!ThemeIsWin11()) {
        EditsRaiseRoundedFrames(win->hwndFrame);
        if (win->hwndAiChatBox) {
            EditsRaiseRoundedFrames(win->hwndAiChatBox);
        }
    }
    DarkMode::setDarkTitleBarEx(win->hwndFrame, true);
    DarkMode::setChildCtrlsTheme(win->hwndFrame);
    if (win->tabsCtrl) {
        DarkMode::removeTabCtrlSubclass(win->tabsCtrl->hwnd);
    }
    DarkMode::setDarkScrollBar(win->hwndCanvas);
    DarkMode::setWindowMenuBarSubclass(win->hwndFrame);
    if (win->hwndAiChatBox && ThemeIsWin11()) {
        DarkMode::setWindowCtlColorSubclass(win->hwndAiChatBox);
        DarkMode::setChildCtrlsSubclassAndTheme(win->hwndAiChatBox);
    }
    DropDownsRaiseRoundedFrames(win->hwndFrame);
    if (ThemeIsWin11()) {
        EditsRaiseRoundedFrames(win->hwndFrame);
    }
    CheckboxesRaiseWinUIPaint(win->hwndFrame);
    ApplyToInfotip(win);
}
