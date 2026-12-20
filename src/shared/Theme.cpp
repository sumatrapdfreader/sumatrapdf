/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
License: GPLv3 */

#include "base/Base.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "Commands.h"
#include "Translations.h"
#include "PdfDarkMode.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "Theme.h"

// The installer and uninstaller do not load theme settings.
static bool HasCurrentTheme();

// the built-in themes with the Windows 11 look, see ThemeIsWin11()
static const Str kThemeModernLight = StrL("Modern Light");
static const Str kThemeModernDark = StrL("Modern Dark");

/*
preserve those translations:
TrN("Dark")
TrN("Light")
TrN("Charcoal")
TrN("Modern Light")
TrN("Modern Dark")
*/

// Optional colors (DisabledTextColor … NotificationHighlightTextColor) fix
// muddy derived hues when TextColor is not neutral gray (e.g. Dracula #f8f8f2).
// Empty optional fields still fall back to AccentColor / blend of the four base colors.
static Str themesTxt = StrL(R"(Themes [
    [
        Name = Light
        TextColor = #000000
        BackgroundColor = #f2f2f2
        ControlBackgroundColor = #ffffff
        ActiveTabBackgroundColor = #ffffff
        InactiveTabBackgroundColor = #e6e6e6
        LinkColor = #0020a0
        DisabledTextColor = #808080
        DarkerTextColor = #404040
        HotBackgroundColor = #e8e8e8
        EdgeColor = #c0c0c0
        HotEdgeColor = #808080
        DisabledEdgeColor = #d0d0d0
        ErrorBackgroundColor = #ffe0e0
        NotificationBackgroundColor = #fafafa
        NotificationHighlightColor = #ffee70
        NotificationHighlightTextColor = #8d0801
        ColorizeControls = false
    ]
    [
        Name = Dark
        TextColor = #F9FAFB
        BackgroundColor = #000000
        ControlBackgroundColor = #000000
        ActiveTabBackgroundColor = #000000
        InactiveTabBackgroundColor = #191919
        LinkColor = #6B7280
        DisabledTextColor = #6B7280
        DarkerTextColor = #9CA3AF
        HotBackgroundColor = #1F2937
        EdgeColor = #374151
        HotEdgeColor = #6B7280
        DisabledEdgeColor = #1F2937
        ErrorBackgroundColor = #7F1D1D
        NotificationBackgroundColor = #111827
        NotificationHighlightColor = #422006
        NotificationHighlightTextColor = #fde68a
        ColorizeControls = true
    ]
    [
        Name = Modern Light
        TextColor = #1a1a1a
        BackgroundColor = #e5e5e5
        ControlBackgroundColor = #f3f3f3
        ActiveTabBackgroundColor = #f9f9f9
        InactiveTabBackgroundColor = #f3f3f3
        LinkColor = #003e92
        DisabledTextColor = #8a8a8a
        DarkerTextColor = #5d5d5d
        HotBackgroundColor = #e9e9e9
        EdgeColor = #d1d1d1
        HotEdgeColor = #005fb8
        DisabledEdgeColor = #ebebeb
        ErrorBackgroundColor = #fde7e9
        NotificationBackgroundColor = #f9f9f9
        NotificationHighlightColor = #fff4ce
        NotificationHighlightTextColor = #1a1a1a
        HoverPreviewBackgroundColor = #f9f9f9
        HoverPreviewEdgeColor = #e5e5e5
        ColorizeControls = true
    ]
    [
        Name = Modern Dark
        TextColor = #ffffff
        BackgroundColor = #161616
        ControlBackgroundColor = #202020
        ActiveTabBackgroundColor = #282828
        InactiveTabBackgroundColor = #202020
        LinkColor = #99ebff
        DisabledTextColor = #7a7a7a
        DarkerTextColor = #cfcfcf
        HotBackgroundColor = #2d2d2d
        EdgeColor = #424242
        HotEdgeColor = #60cdff
        DisabledEdgeColor = #2a2a2a
        ErrorBackgroundColor = #442726
        NotificationBackgroundColor = #2c2c2c
        NotificationHighlightColor = #433519
        NotificationHighlightTextColor = #ffffff
        HoverPreviewBackgroundColor = #2c2c2c
        HoverPreviewEdgeColor = #1c1c1c
        ColorizeControls = true
    ]
    [
        Name = Light Warm
        TextColor = #333333
        BackgroundColor = #ebe6da
        ControlBackgroundColor = #f5f1e8
        ActiveTabBackgroundColor = #f5f1e8
        InactiveTabBackgroundColor = #e6dcc5
        LinkColor = #0020a0
        DisabledTextColor = #8a8578
        DarkerTextColor = #5c574c
        HotBackgroundColor = #e8e2d4
        EdgeColor = #c9c2b0
        HotEdgeColor = #8a8578
        DisabledEdgeColor = #ddd6c6
        ErrorBackgroundColor = #f5d6d0
        NotificationBackgroundColor = #f8f4ea
        NotificationHighlightColor = #e8d48b
        NotificationHighlightTextColor = #5c3a0a
        ColorizeControls = true
    ]
    [
        Name = Dark from 3.5
        TextColor = #bac9d0
        BackgroundColor = #263238
        ControlBackgroundColor = #263238
        ActiveTabBackgroundColor = #263238
        InactiveTabBackgroundColor = #4d3a56
        LinkColor = #8aa3b0
        DisabledTextColor = #6b7c85
        DarkerTextColor = #8aa3b0
        HotBackgroundColor = #324047
        EdgeColor = #37474f
        HotEdgeColor = #546e7a
        DisabledEdgeColor = #1e272c
        ErrorBackgroundColor = #5c2b2b
        NotificationBackgroundColor = #2e3c43
        NotificationHighlightColor = #4a3a12
        NotificationHighlightTextColor = #ffdf9e
        ColorizeControls = true
    ]
    [
        Name = Charcoal
        TextColor = #ffffff
        BackgroundColor = #2d2d30
        ControlBackgroundColor = #2d2d30
        ActiveTabBackgroundColor = #2d2d30
        InactiveTabBackgroundColor = #45454a
        LinkColor = #9999a0
        DisabledTextColor = #808088
        DarkerTextColor = #b0b0b8
        HotBackgroundColor = #3e3e42
        EdgeColor = #505058
        HotEdgeColor = #808088
        DisabledEdgeColor = #252528
        ErrorBackgroundColor = #5a1d1d
        NotificationBackgroundColor = #38383c
        NotificationHighlightColor = #4a3c16
        NotificationHighlightTextColor = #ffe2a0
        ColorizeControls = true
    ]
    [
        Name = Solarized Light
        TextColor = #212323
        BackgroundColor = #fdf6e3
        ControlBackgroundColor = #eee8d5
        ActiveTabBackgroundColor = #eee8d5
        InactiveTabBackgroundColor = #e0d5b1
        LinkColor = #268bd2
        DisabledTextColor = #93a1a1
        DarkerTextColor = #586e75
        HotBackgroundColor = #e6dfc8
        EdgeColor = #93a1a1
        HotEdgeColor = #657b83
        DisabledEdgeColor = #eee8d5
        ErrorBackgroundColor = #f8d0c8
        NotificationBackgroundColor = #f5efdc
        NotificationHighlightColor = #f3e2b3
        NotificationHighlightTextColor = #5c4405
        ColorizeControls = true
    ]
    [
        Name = Solarized Dark
        TextColor = #839496
        BackgroundColor = #002b36
        ControlBackgroundColor = #073642
        ActiveTabBackgroundColor = #073642
        InactiveTabBackgroundColor = #5b0c6f
        LinkColor = #268bd2
        DisabledTextColor = #586e75
        DarkerTextColor = #657b83
        HotBackgroundColor = #0a4a58
        EdgeColor = #586e75
        HotEdgeColor = #839496
        DisabledEdgeColor = #002b36
        ErrorBackgroundColor = #5c1a1a
        NotificationBackgroundColor = #003543
        NotificationHighlightColor = #3d3208
        NotificationHighlightTextColor = #eec97a
        ColorizeControls = true
    ]
    [
        Name = Dracula
        TextColor = #f8f8f2
        BackgroundColor = #282a36
        ControlBackgroundColor = #44475a
        ActiveTabBackgroundColor = #44475a
        InactiveTabBackgroundColor = #5d5a76
        LinkColor = #8be9fd
        DisabledTextColor = #6272a4
        DarkerTextColor = #6272a4
        HotBackgroundColor = #565a73
        EdgeColor = #6272a4
        HotEdgeColor = #bd93f9
        DisabledEdgeColor = #343746
        ErrorBackgroundColor = #ff5555
        NotificationBackgroundColor = #343746
        NotificationHighlightColor = #4a3c14
        NotificationHighlightTextColor = #f1fa8c
        ColorizeControls = true
    ]
    [
        Name = Nebula
        TextColor = #CBE3E7
        BackgroundColor = #100E23
        ControlBackgroundColor = #1E1C31
        ActiveTabBackgroundColor = #1E1C31
        InactiveTabBackgroundColor = #312e51
        LinkColor = #91DDFF
        DisabledTextColor = #6b6b8a
        DarkerTextColor = #a0a0c0
        HotBackgroundColor = #2a2745
        EdgeColor = #3e3a5c
        HotEdgeColor = #91DDFF
        DisabledEdgeColor = #15132a
        ErrorBackgroundColor = #5c1a2e
        NotificationBackgroundColor = #1a1830
        NotificationHighlightColor = #3d2f12
        NotificationHighlightTextColor = #f0d9a0
        ColorizeControls = true
    ]
    [
        Name = Greeny
        TextColor = #FDD085
        BackgroundColor = #4F6232
        ControlBackgroundColor = #1E3304
        ActiveTabBackgroundColor = #1E3304
        InactiveTabBackgroundColor = #086139
        LinkColor = #A2E53B
        DisabledTextColor = #8a9a60
        DarkerTextColor = #c0c878
        HotBackgroundColor = #2a4210
        EdgeColor = #6a7a40
        HotEdgeColor = #A2E53B
        DisabledEdgeColor = #152808
        ErrorBackgroundColor = #5c2810
        NotificationBackgroundColor = #3a4a28
        NotificationHighlightColor = #5c4a18
        NotificationHighlightTextColor = #fde7b0
        ColorizeControls = true
    ]
    [
        Name = Choco
        TextColor = #D7AD62
        BackgroundColor = #2A1104
        ControlBackgroundColor = #172736
        ActiveTabBackgroundColor = #172736
        InactiveTabBackgroundColor = #402659
        LinkColor = #E8CD12
        DisabledTextColor = #8a7040
        DarkerTextColor = #b09050
        HotBackgroundColor = #243848
        EdgeColor = #3a4a58
        HotEdgeColor = #E8CD12
        DisabledEdgeColor = #0e1820
        ErrorBackgroundColor = #5c2010
        NotificationBackgroundColor = #1e2e3c
        NotificationHighlightColor = #4a3208
        NotificationHighlightTextColor = #f5d89b
        ColorizeControls = true
    ]
    [
        Name = Purpy
        TextColor = #E2C3C3
        BackgroundColor = #20222A
        ControlBackgroundColor = #1E0126
        ActiveTabBackgroundColor = #1E0126
        InactiveTabBackgroundColor = #440257
        LinkColor = #EFF0B8
        DisabledTextColor = #8a7088
        DarkerTextColor = #b0a0b0
        HotBackgroundColor = #2e1838
        EdgeColor = #4a3060
        HotEdgeColor = #EFF0B8
        DisabledEdgeColor = #140018
        ErrorBackgroundColor = #5c1a2a
        NotificationBackgroundColor = #28203a
        NotificationHighlightColor = #46360f
        NotificationHighlightTextColor = #f0d9a8
        ColorizeControls = true
    ]
    [
        Name = One Dark
        TextColor = #abb2bf
        BackgroundColor = #282c34
        ControlBackgroundColor = #21252b
        ActiveTabBackgroundColor = #21252b
        InactiveTabBackgroundColor = #3d3747
        LinkColor = #61afef
        DisabledTextColor = #5c6370
        DarkerTextColor = #7f848e
        HotBackgroundColor = #2c313c
        EdgeColor = #181a1f
        HotEdgeColor = #528bff
        DisabledEdgeColor = #1b1d23
        ErrorBackgroundColor = #be5046
        NotificationBackgroundColor = #2c313a
        NotificationHighlightColor = #40351a
        NotificationHighlightTextColor = #e5c07b
        ColorizeControls = true
    ]
    [
        Name = Monokai
        TextColor = #f8f8f2
        BackgroundColor = #272822
        ControlBackgroundColor = #3e3d32
        ActiveTabBackgroundColor = #3e3d32
        InactiveTabBackgroundColor = #5a5848
        LinkColor = #66d9ef
        DisabledTextColor = #75715e
        DarkerTextColor = #a6a68a
        HotBackgroundColor = #49483e
        EdgeColor = #75715e
        HotEdgeColor = #a6e22e
        DisabledEdgeColor = #1e1f1c
        ErrorBackgroundColor = #f92672
        NotificationBackgroundColor = #34352f
        NotificationHighlightColor = #46411c
        NotificationHighlightTextColor = #e6db74
        ColorizeControls = true
    ]
    [
        Name = Nord
        TextColor = #d8dee9
        BackgroundColor = #2e3440
        ControlBackgroundColor = #3b4252
        ActiveTabBackgroundColor = #3b4252
        InactiveTabBackgroundColor = #59506f
        LinkColor = #88c0d0
        DisabledTextColor = #4c566a
        DarkerTextColor = #81a1c1
        HotBackgroundColor = #434c5e
        EdgeColor = #4c566a
        HotEdgeColor = #88c0d0
        DisabledEdgeColor = #2e3440
        ErrorBackgroundColor = #bf616a
        NotificationBackgroundColor = #3b4252
        NotificationHighlightColor = #4a3f26
        NotificationHighlightTextColor = #ebcb8b
        ColorizeControls = true
    ]
    [
        Name = GitHub Dark
        TextColor = #e6edf3
        BackgroundColor = #0d1117
        ControlBackgroundColor = #161b22
        ActiveTabBackgroundColor = #161b22
        InactiveTabBackgroundColor = #332a40
        LinkColor = #2f81f7
        DisabledTextColor = #6e7681
        DarkerTextColor = #8b949e
        HotBackgroundColor = #21262d
        EdgeColor = #30363d
        HotEdgeColor = #58a6ff
        DisabledEdgeColor = #21262d
        ErrorBackgroundColor = #da3633
        NotificationBackgroundColor = #161b22
        NotificationHighlightColor = #3d2a04
        NotificationHighlightTextColor = #e3b341
        ColorizeControls = true
    ]
    [
        Name = Catppuccin Mocha
        TextColor = #cdd6f4
        BackgroundColor = #1e1e2e
        ControlBackgroundColor = #181825
        ActiveTabBackgroundColor = #181825
        InactiveTabBackgroundColor = #2c2c43
        LinkColor = #89b4fa
        DisabledTextColor = #6c7086
        DarkerTextColor = #a6adc8
        HotBackgroundColor = #313244
        EdgeColor = #45475a
        HotEdgeColor = #cba6f7
        DisabledEdgeColor = #11111b
        ErrorBackgroundColor = #f38ba8
        NotificationBackgroundColor = #181825
        NotificationHighlightColor = #45391f
        NotificationHighlightTextColor = #f9e2af
        ColorizeControls = true
    ]
    [
        Name = Tokyo Night
        TextColor = #c0caf5
        BackgroundColor = #1a1b26
        ControlBackgroundColor = #16161e
        ActiveTabBackgroundColor = #16161e
        InactiveTabBackgroundColor = #2b2b3b
        LinkColor = #7aa2f7
        DisabledTextColor = #565f89
        DarkerTextColor = #a9b1d6
        HotBackgroundColor = #292e42
        EdgeColor = #3b4261
        HotEdgeColor = #7dcfff
        DisabledEdgeColor = #0f0f14
        ErrorBackgroundColor = #f7768e
        NotificationBackgroundColor = #16161e
        NotificationHighlightColor = #3d3117
        NotificationHighlightTextColor = #e0af68
        ColorizeControls = true
    ]
    [
        Name = Gruvbox
        TextColor = #ebdbb2
        BackgroundColor = #282828
        ControlBackgroundColor = #3c3836
        ActiveTabBackgroundColor = #3c3836
        InactiveTabBackgroundColor = #56514e
        LinkColor = #83a598
        DisabledTextColor = #928374
        DarkerTextColor = #a89984
        HotBackgroundColor = #504945
        EdgeColor = #665c54
        HotEdgeColor = #fabd2f
        DisabledEdgeColor = #1d2021
        ErrorBackgroundColor = #fb4934
        NotificationBackgroundColor = #3c3836
        NotificationHighlightColor = #4a3a1a
        NotificationHighlightTextColor = #fabd2f
        ColorizeControls = true
    ]
    [
        Name = Night Owl
        TextColor = #d6deeb
        BackgroundColor = #011627
        ControlBackgroundColor = #0b2942
        ActiveTabBackgroundColor = #0b2942
        InactiveTabBackgroundColor = #44126d
        LinkColor = #82aaff
        DisabledTextColor = #5f7e97
        DarkerTextColor = #7fdbca
        HotBackgroundColor = #1d3b53
        EdgeColor = #122d42
        HotEdgeColor = #c792ea
        DisabledEdgeColor = #01111d
        ErrorBackgroundColor = #ef5350
        NotificationBackgroundColor = #0b2942
        NotificationHighlightColor = #3a2d16
        NotificationHighlightTextColor = #ecc48d
        ColorizeControls = true
    ]
    [
        Name = Ayu
        TextColor = #bfbdb6
        BackgroundColor = #0b0e14
        ControlBackgroundColor = #0d1017
        ActiveTabBackgroundColor = #0d1017
        InactiveTabBackgroundColor = #261f37
        LinkColor = #59c2ff
        DisabledTextColor = #565b66
        DarkerTextColor = #acb6bf
        HotBackgroundColor = #1b2733
        EdgeColor = #1b2733
        HotEdgeColor = #e6b450
        DisabledEdgeColor = #06070a
        ErrorBackgroundColor = #f07178
        NotificationBackgroundColor = #0d1017
        NotificationHighlightColor = #362a12
        NotificationHighlightTextColor = #e6b450
        ColorizeControls = true
    ]
    [
        Name = Palenight
        TextColor = #a6accd
        BackgroundColor = #292d3e
        ControlBackgroundColor = #1b1e2b
        ActiveTabBackgroundColor = #1b1e2b
        InactiveTabBackgroundColor = #332e4a
        LinkColor = #82aaff
        DisabledTextColor = #676e95
        DarkerTextColor = #8796b0
        HotBackgroundColor = #32374d
        EdgeColor = #3c435e
        HotEdgeColor = #c792ea
        DisabledEdgeColor = #151820
        ErrorBackgroundColor = #ff5370
        NotificationBackgroundColor = #1b1e2b
        NotificationHighlightColor = #3f3520
        NotificationHighlightTextColor = #ffcb6b
        ColorizeControls = true
    ]
]
)");

extern void UpdateAfterThemeChange();
extern void ThemeStartPlatformColors();
extern void ThemeApplyPlatformColors();
extern void ThemeFinishPlatformColors();

int gFirstSetThemeCmdId;
int gLastSetThemeCmdId;
int gCurrSetThemeCmdId;

static Vec<Theme*>* gThemes = nullptr;
static int gThemeCount;
static int gCurrThemeIndex = 0;
static Theme gFallbackTheme{};
static Theme* gCurrentTheme = &gFallbackTheme;
static Theme* gThemeLight = nullptr;
static Themes* gParsedThemes = nullptr;

static bool HasCurrentTheme() {
    return gCurrentTheme != &gFallbackTheme;
}

bool IsCurrentThemeDefault() {
    return gCurrThemeIndex == 0;
}

// the built-in Modern Light / Modern Dark themes (the Windows 11 look):
// they take links and focus edges from the user's Windows accent color
bool ThemeIsWin11() {
    if (!HasCurrentTheme() || ThemeUsesHighContrastColors()) {
        return false;
    }
    Str name = gCurrentTheme->name;
    return str::Eq(name, kThemeModernLight) || str::Eq(name, kThemeModernDark);
}

// subtle row fills for windows 11 lists and trees
Color Win11ListSelectionColor(Color listBg, bool hasFocus) {
    bool light = IsLightColor(listBg);
    u8 alpha = light ? (hasFocus ? 0x09 : 0x06) : (hasFocus ? 0x0f : 0x0a);
    return BlendOver(light ? kColBlack : kColWhite, listBg, alpha);
}

Color Win11ListHoverColor(Color listBg) {
    bool light = IsLightColor(listBg);
    return BlendOver(light ? kColBlack : kColWhite, listBg, light ? 0x09 : 0x0f);
}

Color Win11ListSelectedHoverColor(Color listBg) {
    // WinUI 3 ListViewItemBackgroundSelectedPointerOver / TreeViewItem: SubtleFillColorTertiary
    bool light = IsLightColor(listBg);
    return BlendOver(light ? kColBlack : kColWhite, listBg, light ? 0x06 : 0x0a);
}

Color Win11ListPressedColor(Color listBg) {
    bool light = IsLightColor(listBg);
    return BlendOver(light ? kColBlack : kColWhite, listBg, light ? 0x06 : 0x0a);
}

Color Win11FlyoutBgColor() {
    bool light = IsLightColor(ThemeWindowControlBackgroundColor());
    return light ? MkGray(0xf9) : MkGray(0x2c);
}

Color Win11FlyoutBorderColor() {
    Color bg = Win11FlyoutBgColor();
    bool light = IsLightColor(bg);
    return BlendOver(light ? kColBlack : kColWhite, bg, light ? 0x20 : 0x1c);
}

Color Win11DividerColor(Color surface) {
    bool light = IsLightColor(surface);
    return BlendOver(light ? kColBlack : kColWhite, surface, light ? 0x0f : 0x15);
}

Color Win11CardStrokeColor(Color surface) {
    bool light = IsLightColor(surface);
    return BlendOver(kColBlack, surface, light ? 0x0f : 0x19);
}

// Windows' accent palette, light to dark: Light3, Light2, Light1, Accent,
// Dark1, Dark2, Dark3. Cached to avoid hitting the registry inside WM_PAINT;
// a theme or system color change clears gAccentPaletteLoaded to read it again
static bool gAccentPaletteLoaded = false;
#if OS_WIN
static u8 gAccentPalette[32]{};
static bool gAccentPaletteValid = false;

static void LoadSystemAccentPalette() {
    gAccentPaletteLoaded = true;
    DWORD cb = sizeof(gAccentPalette);
    LSTATUS res = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                               L"AccentPalette", RRF_RT_REG_BINARY, nullptr, gAccentPalette, &cb);
    gAccentPaletteValid = (res == ERROR_SUCCESS && cb >= 28);
}
#endif

static bool GetSystemAccentShade(int idx, Color& col) {
#if OS_WIN
    if (!gAccentPaletteLoaded) {
        LoadSystemAccentPalette();
    }
    if (!gAccentPaletteValid || idx < 0 || idx > 6) {
        return false;
    }
    u8* p = gAccentPalette + idx * 4;
    col = MkRgb(p[0], p[1], p[2]);
    return true;
#else
    (void)idx;
    (void)col;
    return false;
#endif
}

// accent for text / edges drawn on the theme's background, following WinUI:
// a darker shade on light backgrounds, a lighter one on dark backgrounds
static Color Win11AccentColor(bool forText, Color fallback) {
    bool light = IsLightColor(ThemeWindowControlBackgroundColor());
    int idx = light ? (forText ? 5 : 4) : (forText ? 0 : 1);
    Color col;
    if (GetSystemAccentShade(idx, col)) {
        return col;
    }
    return fallback;
}

// Windows high contrast mode. The user picked a system-wide palette because
// they need it to read the screen, so an app is expected to use those colors
// instead of its own. We only do that for the default theme: choosing any
// other theme is an explicit decision about colors and it wins (issue #2124).
static bool gIsHighContrast = false;

// true when the UI colors have to come from the system palette instead of the
// theme. Every color accessor tests this, so it's computed once by
// RecalcUseHighContrast() instead of on every call. Page rendering deliberately
// does not consult it: recoloring the document is not part of high contrast
// mode and inverting images was the original complaint in #2124.
static bool gUseHighContrast = false;

static void DetectHighContrastMode() {
#if OS_WIN
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
        gIsHighContrast = false;
        return;
    }
    gIsHighContrast = (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
#else
    // ng: no system-wide high contrast palette off Windows
    gIsHighContrast = false;
#endif
}

// call whenever the OS high contrast setting or the current theme changes
static void RecalcUseHighContrast() {
    gUseHighContrast = gIsHighContrast && HasCurrentTheme() && IsCurrentThemeDefault();
}

// exported so the few places that hardcode a color for the default theme (a
// white page box on the toolbar, say) can defer to the palette instead
bool ThemeUsesHighContrastColors() {
    return gUseHighContrast;
}

void FreeThemes() {
    gCurrentTheme = &gFallbackTheme;
    gThemeLight = nullptr;
    gUseHighContrast = false;
    delete gThemes; // no need to free members, they are owned by gParsedThemes
    gThemes = nullptr;
    FreeParsedThemes(gParsedThemes);
    gParsedThemes = nullptr;
    gThemeCount = 0;
    gCurrThemeIndex = 0;
    gFirstSetThemeCmdId = gLastSetThemeCmdId = gCurrSetThemeCmdId = 0;
}

static TempStr ThemeCommandNameTemp(Str themeName) {
    return fmt(Tr("Set Theme '%s'").s, themeName);
}

// the UI language changed
void TranslateThemeCommandNames() {
    if (gFirstSetThemeCmdId == 0) {
        return;
    }
    for (int id = gFirstSetThemeCmdId; id <= gLastSetThemeCmdId; id++) {
        // null while the settings are being reloaded: the commands are re-created after
        if (CustomCommand* cmd = FindCustomCommand(id)) {
            SetCustomCommandName(cmd, ThemeCommandNameTemp(GetCommandStringArg(cmd, kCmdArgTheme, {})));
        }
    }
}

static bool gForceThemeUpdate = false;

void CreateThemeCommands() {
    // reloading the settings resets gCurrThemeIndex to 0: leaving a Windows 11
    // theme for Light then looks like no change, so force the update
    bool wasWin11 = gThemes != nullptr && ThemeIsWin11();
    FreeThemes();
    if (wasWin11) {
        gForceThemeUpdate = true;
    }
    DetectHighContrastMode();

    gThemes = new Vec<Theme*>();
    gParsedThemes = ParseThemes(themesTxt);
    if (!gParsedThemes || !gParsedThemes->themes || !gSettings) {
        return;
    }
    for (Theme* theme : *gParsedThemes->themes) {
        if (str::Eq(theme->name, StrL("Light"))) {
            gThemeLight = theme;
            break;
        }
    }
    if (!gThemeLight || !VecAppend(*gThemes, gThemeLight)) {
        gThemeLight = nullptr;
        return;
    }
    for (Theme* theme : *gParsedThemes->themes) {
        if (theme != gThemeLight) {
            VecAppend(*gThemes, theme);
        }
    }

    for (Theme* theme : *gSettings->themes) {
        VecAppend(*gThemes, theme);
    }

    gThemeCount = len(*gThemes);
    if (gCurrThemeIndex >= gThemeCount) {
        gCurrThemeIndex = 0;
    }
    gCurrentTheme = (*gThemes)[gCurrThemeIndex];
    RecalcUseHighContrast();

    CustomCommand* cmd;
    for (int i = 0; i < gThemeCount; i++) {
        Theme* theme = (*gThemes)[i];
        Str themeName = theme->name;
        auto* args = NewStringArg(kCmdArgTheme, themeName);
        cmd = CreateCustomCommand(themeName, CmdSetTheme, args, ThemeCommandNameTemp(themeName));
        if (i == 0) {
            gFirstSetThemeCmdId = cmd->id;
        }
        if (i == gThemeCount - 1) {
            gLastSetThemeCmdId = cmd->id;
        }
    }
    gCurrSetThemeCmdId = gFirstSetThemeCmdId + gCurrThemeIndex;
}

// when true, the user picked "System" as the theme: we resolve it to the
// preferred light/dark theme from the OS setting and re-resolve when Windows
// switches modes; gSettings->theme stays "System"
static bool gThemeFollowsSystem = false;

// remember the last explicitly used light and dark theme so the light/dark
// toggle and the System theme know what to switch to
static void RememberLastLightDarkTheme() {
    if (!gSettings || !gCurrentTheme) {
        return;
    }
    if (gUseHighContrast) {
        // the theme's own colors are not in use, so they say nothing about
        // whether the user's light or dark preference is this theme
        return;
    }
    if (IsLightColor(ThemeWindowBackgroundColor())) {
        str::ReplaceWithCopy(&gSettings->lastLightTheme, gCurrentTheme->name);
    } else {
        str::ReplaceWithCopy(&gSettings->lastDarkTheme, gCurrentTheme->name);
    }
}

int ThemeGetCount() {
    return gThemeCount;
}

Str ThemeGetNameAt(int idx) {
    if (idx < 0 || idx >= gThemeCount) {
        return {};
    }
    return (*gThemes)[idx]->name;
}

int ThemeGetCurrentIndex() {
    return gCurrThemeIndex;
}

void SetThemeByIndex(int themeIdx) {
    if (!gSettings || gThemeCount == 0) {
        return;
    }
    ReportIf((themeIdx < 0) || (themeIdx >= gThemeCount));
    if (themeIdx < 0 || themeIdx >= gThemeCount) {
        themeIdx = 0;
    }
    gThemeFollowsSystem = false;
    bool themeChanged = (gCurrThemeIndex != themeIdx) || gForceThemeUpdate;
    gForceThemeUpdate = false;
    gCurrThemeIndex = themeIdx;
    gCurrSetThemeCmdId = gFirstSetThemeCmdId + themeIdx;
    gCurrentTheme = (*gThemes)[gCurrThemeIndex];
    RecalcUseHighContrast(); // it depends on which theme is current
    str::ReplaceWithCopy(&gSettings->theme, gCurrentTheme->name);
    RememberLastLightDarkTheme();
    gAccentPaletteLoaded = false;
    ThemeStartPlatformColors();
    // always, not only when the theme changed: the same theme can resolve to
    // different colors (the System theme, high contrast, a settings edit)
    ThemeApplyPlatformColors();
    if (themeChanged) {
        UpdateAfterThemeChange();
    }
    ThemeFinishPlatformColors();
};

// Map removed / renamed themes so existing settings keep working.
static Str ResolveThemeAlias(Str name) {
    if (str::EqI(name, StrL("Darker")) || str::EqI(name, StrL("Dark background Bright text"))) {
        return StrL("Charcoal");
    }
    return name;
}

// a Themes[] entry the user wrote themselves; that theme does exist, whatever
// we once shipped under the same name, so it must not be migrated away
static bool HasCustomThemeNamed(Str name) {
    if (!gSettings || !gSettings->themes) {
        return false;
    }
    for (Theme* theme : *gSettings->themes) {
        if (str::EqI(theme->name, name)) {
            return true;
        }
    }
    return false;
}

// Rewrite the theme names dropped in 971623174 to what replaced them.
// ResolveThemeAlias() already makes them work, but only in memory: the settings
// file keeps naming a theme that no longer exists, is saved back that way every
// time, and shows a stale name to anyone who looks (#5887). Returns true if
// anything changed, so the caller can save.
bool MigrateRenamedThemeNames() {
    if (!gSettings) {
        return false;
    }
    Str* names[] = {&gSettings->theme, &gSettings->lastLightTheme, &gSettings->lastDarkTheme};
    bool changed = false;
    for (Str* name : names) {
        if (str::IsEmptyOrWhiteSpace(*name)) {
            continue;
        }
        Str newName = ResolveThemeAlias(*name);
        if (str::EqI(*name, newName) || HasCustomThemeNamed(*name)) {
            continue;
        }
        logf("MigrateRenamedThemeNames: '%s' -> '%s'\n", *name, newName);
        str::ReplaceWithCopy(name, newName);
        changed = true;
    }
    return changed;
}

// not case sensitive
static int GetThemeByName(Str name) {
    name = ResolveThemeAlias(name);
    for (int i = 0; i < gThemeCount; i++) {
        Theme* theme = (*gThemes)[i];
        if (str::EqI(theme->name, name)) {
            return i;
        }
    }
    return -1;
}

// this is the default aggressive yellow that we suppress
constexpr Color kMainWinBgColDefault = (MkRgb(0xff, 0xf2, 0) - 0x80000000);

static bool IsDefaultMainWinColor(ParsedColor* col) {
    return col->parsedOk && col->col == kMainWinBgColDefault;
}

#if !OS_WIN
static bool (*gSystemUsesDarkMode)() = nullptr;

// ng: the port asks gpui, which Theme.cpp doesn't include
void ThemeSetSystemDarkModeQuery(bool (*fn)()) {
    gSystemUsesDarkMode = fn;
}
#endif

// true if Windows "choose your default app mode" is set to dark
static bool OsAppsUseDarkMode() {
#if OS_WIN
    DWORD val = 1; // AppsUseLightTheme defaults to 1 (light)
    DWORD cb = sizeof(val);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &cb);
    return val == 0;
#else
    return gSystemUsesDarkMode && gSystemUsesDarkMode();
#endif
}

static int GetPreferredLightThemeIndex() {
    int idx = GetThemeByName(gSettings->lastLightTheme);
    if (idx >= 0) {
        return idx;
    }
    return 0; // gThemeLight
}

static int GetPreferredDarkThemeIndex() {
    int idx = GetThemeByName(gSettings->lastDarkTheme);
    if (idx >= 0) {
        return idx;
    }
    idx = GetThemeByName(StrL("Dark"));
    return idx >= 0 ? idx : 0;
}

void SetTheme(Str name) {
    if (!gSettings || !gThemeLight) {
        return;
    }
    if (str::EqI(name, StrL("System"))) {
        // resolve to the preferred light/dark theme from the OS setting; keep
        // "System" in prefs so it persists and keeps following the OS
        int idx = OsAppsUseDarkMode() ? GetPreferredDarkThemeIndex() : GetPreferredLightThemeIndex();
        SetThemeByIndex(idx);
        gThemeFollowsSystem = true;
        str::ReplaceWithCopy(&gSettings->theme, StrL("System"));
        return;
    }
    name = ResolveThemeAlias(name);
    int idx = GetThemeByName(name);
    if (idx < 0) {
        // invalid name, reset to light theme
        str::ReplaceWithCopy(&gSettings->theme, gThemeLight->name);
        idx = 0;
    }
    SetThemeByIndex(idx);
}

// switch between the last used light and dark theme (CmdToggleLightDarkTheme)
void ToggleLightDarkTheme() {
    if (!gSettings || !HasCurrentTheme()) {
        return;
    }
    bool isDark = !IsLightColor(ThemeWindowBackgroundColor());
    int idx = isDark ? GetPreferredLightThemeIndex() : GetPreferredDarkThemeIndex();
    SetThemeByIndex(idx);
}

// name of the theme ToggleLightDarkTheme() would switch to, for the command
// palette: ": set to true" says nothing useful when a toggle picks a theme
Str ToggleLightDarkThemeTargetName() {
    if (!gSettings || !HasCurrentTheme()) {
        return {};
    }
    bool isDark = !IsLightColor(ThemeWindowBackgroundColor());
    int idx = isDark ? GetPreferredLightThemeIndex() : GetPreferredDarkThemeIndex();
    return ThemeGetNameAt(idx);
}

// Spreads the current theme over gui/'s per-control color defaults. This is the
// whole of the app -> gui coupling: the controls never ask us for a color, they
// paint in the defaults, and an individual control that wants something else
// (the toolbar's palette, a notification's) overrides its own slots.
static void UpdatePlatformColors() {
    if (!HasCurrentTheme()) {
        return;
    }
    ThemeApplyPlatformColors();
}

// The app's theme, or the system palette it follows, changed: push our colors
// into gui/'s defaults, then rebuild and repaint everything that shows them.
void SumatraUpdateTheme() {
    UpdatePlatformColors();
    UpdateAfterThemeChange();
}

// call on WM_SETTINGCHANGE "ImmersiveColorSet" (ng off Windows: when gpui says
// the system appearance changed): re-resolves the System theme when the user
// switches between light and dark mode
void UpdateThemeAfterSystemColorChange() {
    // the accent color may have changed too
    gAccentPaletteLoaded = false;
    if (gThemeFollowsSystem) {
        int prevIdx = gCurrThemeIndex;
        SetTheme(StrL("System")); // no-op unless the resolved theme changed
        if (gCurrThemeIndex != prevIdx) {
            return;
        }
    }
    // the Windows 11 themes follow the accent color, which SetTheme() doesn't
    // see as a change
    if (ThemeIsWin11()) {
        ThemeStartPlatformColors();
        SumatraUpdateTheme();
        ThemeFinishPlatformColors();
    }
}

// call on WM_SETTINGCHANGE: the user can turn high contrast on and off at any
// time (Alt+Shift+PrtScr), which swaps the whole palette out from under us
void UpdateThemeAfterHighContrastChange() {
    bool wasUsingHighContrast = gUseHighContrast;
    DetectHighContrastMode();
    RecalcUseHighContrast();
    if (wasUsingHighContrast == gUseHighContrast) {
        // also the common case of toggling it while a custom theme is current,
        // which changes nothing we draw
        return;
    }
    logf("UpdateThemeAfterHighContrastChange: using high contrast colors: %d\n", (int)gUseHighContrast);
    ThemeStartPlatformColors();
    SumatraUpdateTheme();
    ThemeFinishPlatformColors();
}

// call after loading settings
void SetCurrentThemeFromSettings() {
    if (!gSettings || !gThemeLight) {
        return;
    }
    SetTheme(gSettings->theme);
    ParsedColor* bgParsed = GetPrefsColor(gSettings->mainWindowBackground);
    bool isDefault = IsDefaultMainWinColor(bgParsed);
    if (isDefault) {
        gThemeLight->colorizeControls = false;
        gThemeLight->controlBackgroundColor.wasParsed = true;
        gThemeLight->controlBackgroundColor.parsedOk = true;
        gThemeLight->controlBackgroundColor.col = kColWhite;
    } else if (bgParsed->parsedOk) {
        gThemeLight->colorizeControls = true;
        gThemeLight->controlBackgroundColor.wasParsed = true;
        gThemeLight->controlBackgroundColor.parsedOk = true;
        gThemeLight->controlBackgroundColor.col = bgParsed->col;
    }
    // SetTheme() above ran before we adjusted the Light theme, so re-push
    UpdatePlatformColors();
}

#define GetThemeCol(name, def) GetParsedColor(name, def)

// canvas/window background color around the document pages
// not affected by FixedPageUI.TextColor/BackgroundColor (those affect page rendering)
Color ThemeDocumentColors(Color& bg) {
    bg = ThemeMainWindowBackgroundColor();

    if (!gSettings || !DocumentColorsFollowThemeEnabled()) {
        return ThemeWindowTextColor();
    }

    Color text = ThemeWindowTextColor();
    bg = ThemeMainWindowBackgroundColor();

    // the system palette is exact: tinting it away from COLOR_WINDOW is the
    // kind of "close enough" color high contrast mode exists to avoid. 0..4:
    // Light, Dark, Modern Light, Modern Dark, Light Warm
    if (gCurrThemeIndex < 5 && !gUseHighContrast) {
        bg = AccentColor(bg, 8);
    }
    return text;
}

// CmdInvertColors: session-only, not a setting. Before 3.7 it swapped the page
// colors outright and had nothing to do with theming; 37f920ff0 reduced it to a
// DocumentColorsFollowTheme toggle, which does nothing at all when the page
// colors don't come from the theme - custom FixedPageUI colors, for instance,
// are used as-is in every mode, so pressing it only repainted the same pixels
// (issue #5887). Swapping the effective page colors works whatever they are.
static bool gInvertPageColors = false;

bool GetInvertPageColors() {
    return gInvertPageColors;
}

void SetInvertPageColors(bool invert) {
    gInvertPageColors = invert;
}

// colors for page bitmap recoloring (render cache)
// TextColor substitutes black, BackgroundColor substitutes white in rendered pages
static Color ThemePageRenderColorsNoInvert(Color& bg) {
    Color text = kColBlack;
    bg = kColWhite;

    // Headless harnesses such as -extract-text run before LoadSettings.
    if (!gSettings) {
        return text;
    }

    ParsedColor* parsedCol;
    parsedCol = GetPrefsColor(gSettings->fixedPageUI.textColor);
    if (parsedCol->parsedOk) {
        text = parsedCol->col;
    }

    parsedCol = GetPrefsColor(gSettings->fixedPageUI.backgroundColor);
    if (parsedCol->parsedOk) {
        bg = parsedCol->col;
    }

    if (!DocumentColorsFollowThemeEnabled()) {
        return text;
    }

    // Custom FixedPageUI colors: use them as recolor targets (no invert).
    // DocumentColorsFollowTheme means "match the UI theme", not "swap black/white"
    // — the old InvertColors path swapped here and forced white-on-black for the
    // Light theme (#5821).
    bool userDidChange = text != kColBlack || bg != kColWhite;
    if (userDidChange) {
        return text;
    }

    if (gUseHighContrast) {
        // High contrast mode is about the app's own UI. Recoloring the document
        // is not part of it - that's what made images come out inverted for no
        // reason (#2124) - so the page keeps its black-on-white default.
        return text;
    }

    // Defaults: page colors follow the window theme (light theme → dark text on
    // light paper; dark theme → light text on dark paper).
    text = ThemeWindowTextColor();
    bg = ThemeMainWindowBackgroundColor();

    if (gCurrThemeIndex < 5) {
        bg = AccentColor(bg, 8);
    }
    return text;
}

Color ThemePageRenderColors(Color& bg) {
    Color text = ThemePageRenderColorsNoInvert(bg);
    if (!gInvertPageColors) {
        return text;
    }
    std::swap(text, bg);
    return text;
}

// What recolored pages paint link-blue ink with: the theme's link color on
// dark pages, when it reads there. The Light theme's dark blue doesn't on
// pages inverted to black (Shift+I): those links were left dark blue with a
// pale fringe. 0 recolors them like the rest of the ink, so inverting turns
// blue links yellow, as before 3.7 (#6679).
Color ThemePageLinkColor(Color pageBg) {
    if (IsLightColor(pageBg)) {
        return 0;
    }
    Color link = ThemeWindowLinkColor();
    if (IsSpecialColor(link) || ContrastRatio(link, pageBg) < 3.f) {
        return 0;
    }
    return link;
}

Color ThemeControlBackgroundColor() {
    return gUseHighContrast || !HasCurrentTheme() ? SysWindowBgColor()
                                                  : GetThemeCol(gCurrentTheme->controlBackgroundColor, kColRed);
}

Color ThemeMainWindowBackgroundColor() {
    if (gUseHighContrast || !HasCurrentTheme()) {
        return SysWindowBgColor();
    }
    Color bgColor = GetThemeCol(gCurrentTheme->backgroundColor, kColRed);
    if (gCurrThemeIndex == 0 && gSettings) {
        // Special behavior for light theme.
        ParsedColor* bgParsed = GetPrefsColor(gSettings->mainWindowBackground);
        if (bgParsed->parsedOk && !IsDefaultMainWinColor(bgParsed)) {
            bgColor = bgParsed->col;
        }
    }
    return bgColor;
}

Color ThemeWindowBackgroundColor() {
    return gUseHighContrast || !HasCurrentTheme() ? SysWindowBgColor()
                                                  : GetThemeCol(gCurrentTheme->backgroundColor, kColRed);
}

Color ThemeWindowTextColor() {
    return gUseHighContrast || !HasCurrentTheme() ? SysWindowTextColor()
                                                  : GetThemeCol(gCurrentTheme->textColor, kColRed);
}

static Color BlendTextAndBgHalfway() {
    // fallback when DisabledTextColor is unset: mute text toward background
    Color txt = ThemeWindowTextColor();
    Color bg = ThemeMainWindowBackgroundColor();
    u8 r = (u8)((GetRed(txt) + GetRed(bg)) / 2);
    u8 g = (u8)((GetGreen(txt) + GetGreen(bg)) / 2);
    u8 b = (u8)((GetBlue(txt) + GetBlue(bg)) / 2);
    return MkRgb(r, g, b);
}

// WCAG minimums: 4.5 for text, 3 for disabled (WCAG exempts it, users don't)
constexpr float kMinSecondaryTextContrast = 4.5f;
constexpr float kMinDisabledTextContrast = 3.f;

// a theme's muted color lifted to `minRatio` against the dialog background, but
// never past the theme's own text (Solarized Dark's text is only 4.1)
static Color WithMinContrast(Color col, float minRatio) {
    Color bg = ThemeWindowControlBackgroundColor();
    float textRatio = ContrastRatio(ThemeWindowTextColor(), bg);
    return EnsureContrastRatio(col, bg, std::min(minRatio, textRatio));
}

Color ThemeWindowTextDisabledColor() {
    if (gUseHighContrast) {
        return SysDisabledTextColor();
    }
    Color col = GetThemeCol(gCurrentTheme->disabledTextColor, BlendTextAndBgHalfway());
    return WithMinContrast(col, kMinDisabledTextContrast);
}

Color ThemeWindowDarkerTextColor() {
    if (gUseHighContrast) {
        // high contrast has no muted text: muting it is the opposite of the point
        return SysWindowTextColor();
    }
    // fallback: slightly muted primary text (not as flat as disabled)
    Color fallback = AccentColor(ThemeWindowTextColor(), 40);
    Color col = GetThemeCol(gCurrentTheme->darkerTextColor, fallback);
    return WithMinContrast(col, kMinSecondaryTextContrast);
}

Color ThemeWindowControlBackgroundColor() {
    return ThemeControlBackgroundColor();
}

Color ThemeActiveTabBackgroundColor() {
    return gUseHighContrast ? SysWindowBgColor()
                            : GetThemeCol(gCurrentTheme->activeTabBackgroundColor, ThemeWindowControlBackgroundColor());
}

Color ThemeInactiveTabBackgroundColor() {
    if (gUseHighContrast) {
        return SysWindowBgColor();
    }
    Color fallback = AccentColor(ThemeWindowControlBackgroundColor(), 25);
    return GetThemeCol(gCurrentTheme->inactiveTabBackgroundColor, fallback);
}

Color ThemeWindowLinkColor() {
    if (gUseHighContrast || !HasCurrentTheme()) {
        return SysLinkColor();
    }
    Color col = GetThemeCol(gCurrentTheme->linkColor, kColRed);
    return ThemeIsWin11() ? Win11AccentColor(true, col) : col;
}

Color ThemeHotBackgroundColor() {
    if (gUseHighContrast) {
        return SysHighlightBgColor();
    }
    Color fallback = AccentColor(ThemeWindowControlBackgroundColor(), 20);
    return GetThemeCol(gCurrentTheme->hotBackgroundColor, fallback);
}

Color ThemeEdgeColor() {
    if (gUseHighContrast) {
        // borders have to stay visible, so they take the text color
        return SysWindowTextColor();
    }
    Color fallback = AccentColor(ThemeWindowControlBackgroundColor(), 40);
    return GetThemeCol(gCurrentTheme->edgeColor, fallback);
}

// the app icon's yellow, lighter on a dark page: reading progress, the build note
Color ThemeAccentColor() {
    bool light = IsLightColor(ThemeMainWindowBackgroundColor());
    return light ? MkRgb(0xe9, 0xb4, 0x00) : MkRgb(0xf2, 0xc5, 0x3d);
}

Color ThemeHotEdgeColor() {
    if (gUseHighContrast) {
        return SysHighlightBgColor();
    }
    Color fallback = AccentColor(ThemeEdgeColor(), 30);
    Color col = GetThemeCol(gCurrentTheme->hotEdgeColor, fallback);
    return ThemeIsWin11() ? Win11AccentColor(false, col) : col;
}

Color ThemeDisabledEdgeColor() {
    if (gUseHighContrast) {
        return SysDisabledTextColor();
    }
    Color fallback = AccentColor(ThemeWindowControlBackgroundColor(), 15);
    return GetThemeCol(gCurrentTheme->disabledEdgeColor, fallback);
}

Color ThemeErrorBackgroundColor() {
    if (gUseHighContrast) {
        // no error color in the system palette; the text carries the message
        return SysWindowBgColor();
    }
    // soft red tint of control background when unset
    Color fallback = RgbToColor(0x5c1a1a);
    if (IsLightColor(ThemeWindowControlBackgroundColor())) {
        fallback = RgbToColor(0xffe0e0);
    }
    return GetThemeCol(gCurrentTheme->errorBackgroundColor, fallback);
}

Color ThemeNotificationsBackgroundColor() {
    if (gUseHighContrast) {
        return SysWindowBgColor();
    }
    Color fallback = AdjustLightness2(ThemeWindowBackgroundColor(), 10);
    return GetThemeCol(gCurrentTheme->notificationBackgroundColor, fallback);
}

Color ThemeNotificationsTextColor() {
    return ThemeWindowTextColor();
}

// Warning notifications are meant to read as warnings, so the fallback is amber
// in both directions: light themes get the classic yellow, dark themes a muted
// dark amber. Deriving it from the theme's own accent (as we used to) produced
// saturated, unrelated hues -- Dracula's warnings came out bright purple.
Color ThemeNotificationsHighlightColor() {
    if (gUseHighContrast) {
        return SysHighlightBgColor();
    }
    Color fallback;
    if (IsLightColor(ThemeNotificationsBackgroundColor())) {
        fallback = RgbToColor(0xFFEE70); // yellowish
    } else {
        fallback = RgbToColor(0x422006); // dark amber
    }
    return GetThemeCol(gCurrentTheme->notificationHighlightColor, fallback);
}

Color ThemeNotificationsHighlightTextColor() {
    if (gUseHighContrast) {
        return SysHighlightTextColor();
    }
    Color fallback;
    if (IsLightColor(ThemeNotificationsBackgroundColor())) {
        fallback = RgbToColor(0x8d0801); // reddish
    } else {
        fallback = RgbToColor(0xFDE68A); // light amber
    }
    return GetThemeCol(gCurrentTheme->notificationHighlightTextColor, fallback);
}

// the padding around the citation hover preview's page snippet: the classic
// tooltip yellow in a light theme, which glares in a dark one (#6328)
Color ThemeHoverPreviewBackgroundColor() {
    if (gUseHighContrast) {
        return SysWindowBgColor();
    }
    Color fallback = ThemeHotBackgroundColor();
    if (IsLightColor(ThemeWindowControlBackgroundColor())) {
        fallback = MkRgb(255, 252, 200);
    }
    return GetThemeCol(gCurrentTheme->hoverPreviewBackgroundColor, fallback);
}

Color ThemeHoverPreviewEdgeColor() {
    if (gUseHighContrast) {
        return SysWindowTextColor();
    }
    return GetThemeCol(gCurrentTheme->hoverPreviewEdgeColor, ThemeHotEdgeColor());
}

// Links inside a warning notification. The theme's link color is picked to sit on
// the window background and can vanish on the amber warning background (Dracula's
// cyan, Choco's yellow). Links are underlined, so reusing the warning text color
// stays legible and still reads as a link.
Color ThemeNotificationsHighlightLinkColor() {
    return ThemeNotificationsHighlightTextColor();
}

Color ThemeNotificationsProgressColor() {
    if (ThemeIsWin11()) {
        return ThemeHotEdgeColor();
    }
    return ThemeWindowLinkColor();
}

// the unfilled part of a notification's progress bar: the progress color,
// faded into the background (a very light blue in a light theme)
Color ThemeNotificationsProgressTrackColor(Color bg) {
    if (ThemeIsWin11()) {
        bool light = IsLightColor(bg);
        return BlendOver(light ? kColBlack : kColWhite, bg, light ? 0x72 : 0x8b);
    }
    constexpr int kTrackAlpha = 50; // of 255
    u8 r, g, b, br, bgG, bb;
    UnpackColor(ThemeNotificationsProgressColor(), r, g, b);
    UnpackColor(bg, br, bgG, bb);
    auto mix = [](u8 fg, u8 back) { return (u8)((fg * kTrackAlpha + back * (255 - kTrackAlpha)) / 255); };
    return MkRgb(mix(r, br), mix(g, bgG), mix(b, bb));
}

bool ThemeColorizeControls() {
    if (gCurrentTheme->colorizeControls) {
        return true;
    }
    return gSettings && !IsMenuFontSizeDefault();
}

#if OS_WIN

// The colors Windows draws its own UI in. The default theme defers to them so
// the app follows the system appearance, and every theme defers to them in high
// contrast mode, where the user's palette is the whole point. The rest of the
// file asks for them by name so it doesn't have to know the OS palette itself.

Color SysWindowBgColor() {
    return GetSysColor(COLOR_WINDOW);
}

Color SysWindowTextColor() {
    return GetSysColor(COLOR_WINDOWTEXT);
}

Color SysControlTextColor() {
    return GetSysColor(COLOR_BTNTEXT);
}

Color SysDisabledTextColor() {
    return GetSysColor(COLOR_GRAYTEXT);
}

Color SysLinkColor() {
    return GetSysColor(COLOR_HOTLIGHT);
}

Color SysHighlightBgColor() {
    return GetSysColor(COLOR_HIGHLIGHT);
}

Color SysHighlightTextColor() {
    return GetSysColor(COLOR_HIGHLIGHTTEXT);
}

#else

// ng: no system palette off Windows. These are the Windows light-mode defaults;
// step 12 takes them from gpui's theme tokens.
Color SysWindowBgColor() {
    return kColWhite;
}

Color SysWindowTextColor() {
    return kColBlack;
}

Color SysControlTextColor() {
    return kColBlack;
}

Color SysDisabledTextColor() {
    return MkGray(0x6d);
}

Color SysLinkColor() {
    return MkRgb(0, 0x66, 0xcc);
}

Color SysHighlightBgColor() {
    return MkRgb(0, 0x78, 0xd7);
}

Color SysHighlightTextColor() {
    return kColWhite;
}

#endif
