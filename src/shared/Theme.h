/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
License: GPLv3 */

void SetTheme(Str name);
void SetCurrentThemeFromSettings();
void SetThemeByIndex(int themeIdx);
int ThemeGetCount();
Str ThemeGetNameAt(int idx);
int ThemeGetCurrentIndex();
void ToggleLightDarkTheme();
Str ToggleLightDarkThemeTargetName();
void SumatraUpdateTheme();
void UpdateThemeAfterSystemColorChange();
#if !OS_WIN
// ng: how the System theme learns whether the system is in dark mode
void ThemeSetSystemDarkModeQuery(bool (*fn)());
#endif
void UpdateThemeAfterHighContrastChange();
bool ThemeUsesHighContrastColors();
void CreateThemeCommands();
void TranslateThemeCommandNames();

Color ThemeDocumentColors(Color&);
Color ThemePageRenderColors(Color&);
Color ThemePageLinkColor(Color pageBg);
Color ThemeMainWindowBackgroundColor();
Color ThemeControlBackgroundColor();
Color ThemeWindowBackgroundColor();
Color ThemeWindowTextColor();
Color ThemeWindowTextDisabledColor();
// the colors the OS draws its own UI in (Theme.cpp); the default theme and
// high contrast mode defer to them
Color SysWindowBgColor();
Color SysWindowTextColor();
Color SysControlTextColor();
Color SysDisabledTextColor();
Color SysLinkColor();
Color SysHighlightBgColor();
Color SysHighlightTextColor();
Color ThemeWindowDarkerTextColor();
Color ThemeWindowControlBackgroundColor();
Color ThemeActiveTabBackgroundColor();
Color ThemeInactiveTabBackgroundColor();
Color ThemeWindowLinkColor();
Color ThemeHotBackgroundColor();
Color ThemeEdgeColor();
Color ThemeAccentColor();
Color ThemeHotEdgeColor();
Color ThemeDisabledEdgeColor();
Color ThemeErrorBackgroundColor();
Color ThemeNotificationsBackgroundColor();
Color ThemeNotificationsTextColor();
Color ThemeNotificationsHighlightColor();
Color ThemeNotificationsHighlightTextColor();
Color ThemeHoverPreviewBackgroundColor();
Color ThemeHoverPreviewEdgeColor();
Color ThemeNotificationsHighlightLinkColor();
Color ThemeNotificationsProgressColor();
Color ThemeNotificationsProgressTrackColor(Color bg);
bool ThemeColorizeControls();
bool IsCurrentThemeDefault();
bool ThemeIsWin11();
Color Win11ListSelectionColor(Color listBg, bool hasFocus);
Color Win11ListHoverColor(Color listBg);
Color Win11ListSelectedHoverColor(Color listBg);
Color Win11ListPressedColor(Color listBg);
Color Win11FlyoutBgColor();
Color Win11FlyoutBorderColor();
Color Win11DividerColor(Color surface);
Color Win11CardStrokeColor(Color surface);
void FreeThemes();
bool MigrateRenamedThemeNames();
bool GetInvertPageColors();
void SetInvertPageColors(bool);

struct VirtButton;
struct PlatformFont;

VirtButton* NewThemedButton(HWND hwndForDpi, Str text, PlatformFont*, bool isDefault);

extern int gFirstSetThemeCmdId;
extern int gLastSetThemeCmdId;
extern int gCurrSetThemeCmdId;
