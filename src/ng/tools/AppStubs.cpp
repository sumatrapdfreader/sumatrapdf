/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: what the engines and the application model expect from the layers above
// them, for test_util and test_engines, which link them without the app.

#include "base/Base.h"
#include "base/SettingsUtil.h"
#include "base/GuessFileType.h"
#include "base/Archive.h"

#include "DocProperties.h"
#include "Settings.h"
#include "AppSettings.h"
#include "Commands.h"
#include "DisplayMode.h"
#include "Translations.h"
#include "EmbeddedResources.h"
#include "Installer.h"
#include "SumatraPDF.h"
#include "Cli.h"
#include "SplitView.h"
#include "ComparePdf.h"
#include "TextViewWnd.h"

// The tools link CommandAvailability and DisplayModel without a viewer
// window. Split and comparison commands are unavailable, and no comparison
// can be active when the display model closes.
bool CanSplitCommand(MainWindow*, int, bool) {
    return false;
}

bool CanCompareCommand(MainWindow*, int) {
    return false;
}

void EndComparison(DisplayModel*) {}

// The engine test tools link MarkdownModel without the CLI or a reader UI.
void ExtractReadPage(EngineBase*, int, ReadModePage&, StrVec&, bool) {}
void QueueReadTranslation(u64) {}
void PostReadModeJump(u64, EngineBase*, int, RectF) {}
Str RenderReadFigure(EngineBase*, int, RectF) {
    return {};
}

// EngineMupdf asks the app how the user configured ebook rendering
struct EBookUI;
struct FileEBookUI;

EBookUI* GetEBookUI() {
    return nullptr;
}

FileEBookUI* GetFileEBookUI(Str) {
    return nullptr;
}

TempStr GetSumatraDataDirTemp() {
    return {};
}

TempStr GetConverterDataDirTemp() {
    return {};
}

bool IsStressTesting() {
    return false;
}

// SumatraPDF.cpp (step 6)
void InitializePolicies(bool) {}

bool HasPermission(Perm) {
    return true;
}

bool CanAccessDisk() {
    return true;
}

#if OS_WIN
bool CanInstallPortable() {
    return false;
}
#endif

#if OS_DARWIN
// FileAssociations_mac.mm, which the tools don't link
bool CanConfigureFileAssociations() {
    return false;
}
#endif

bool AnnotationsAreDisabled() {
    return false;
}

bool IsUIRtl() {
    return false;
}

bool SettingsUseTabs() {
    return true;
}

bool SettingsRememberOpenedFiles() {
    return true;
}

void SetCurrentLang(Str langCode) {
    trans::SetCurrentLangByCode(langCode);
}

void SetCurrentLanguageAndRefreshUI(Str langCode) {
    SetCurrentLang(langCode);
}

void RefreshUIForLanguage() {}

#if !OS_WIN
// AppShell.cpp (gpui) asks the OS; the tools go by $LANG alone
void GetSystemPreferredLocales(StrVec&) {}
#endif

void UpdateDocumentColors() {}

void UpdateFixedPageScrollbarsVisibility() {}

void ApplySettingsToWindowsUi() {}

void ApplyLineWeightSettings() {}

void ReloadSettingsUpdateWindows() {}

void MaybeRedrawHomePage() {}

SettingsApplyState GetSettingsApplyState() {
    return {};
}

void ApplyChangedSettingsAndRelayout(const SettingsApplyState&) {}

SeqStrings gScrollbarModeNames = "windows\0smart\0overlay\0hidden\0";
void SetToolbarMode(int) {}
void MigrateReadAloudToolbar(bool) {}
void SetFullscreenToolbarMode(int) {}
void SyncLegacyToolbarSettings() {}
SeqStrings gToolbarPositionNames = "top\0bottom\0";

// ng: bodies copied from orig SumatraPDF.cpp; the model asks for them, the
// window that owns the render cache and the scrollbars comes in step 6
RenderCache* gRenderCache;

bool ScrollbarsAreHidden() {
    return ScrollbarModeFromPrefs() == kScrollbarHidden;
}

bool ScrollbarsUseOverlay() {
    int mode = ScrollbarModeFromPrefs();
    return mode == kScrollbarSmart || mode == kScrollbarOverlay;
}

// Canvas.cpp (step 7)
bool ShowTransparencyGrid() {
    return false;
}

// Print.cpp / TextViewWnd.cpp (step 14 / step 11)
void GetPrintersInfo(str::Builder&) {}

void ShowTextInWindowDialog(Str, Str) {}
void ShowTextInWindow(MainWindow*, Str, Str, const TextWindowOption*, TextViewKind) {}
void SetTextViewWindowText(Str) {}
bool IsTextViewWindowVisible(TextViewKind) {
    return false;
}
void CloseTextViewWindow() {}

// Menu.cpp (step 6)
int CmdIdFromVirtualZoom(float) {
    return CmdZoomCustom;
}

// Favorites.cpp is UI now (step 9a) and lives in the SumatraPDF target;
// CommandAvailability only asks whether there are any
bool HasFavorites() {
    return false;
}

// HomePage.cpp (step 9b); FileThumbnails.cpp is in the app lib now
void HomePageInvalidateLayoutCache() {}

struct FileState;
void HomePageThumbnailChanged(FileState*) {}
void SetThumbnailFromImage(Str, Str) {}

// SumatraPDFCommon.cpp, which only the app builds
void OnThumbnailsTypeChanged() {}

// Theme.cpp asks the UI to repaint; AppSettings owns the UI fonts (step 6/12)
void UpdateAfterThemeChange() {}

void ThemeStartPlatformColors() {}
void ThemeApplyPlatformColors() {}
void ThemeFinishPlatformColors() {}

bool IsMenuFontSizeDefault() {
    return true;
}

// Notifications.cpp (step 6)
void MaybeDelayedWarningNotification(Str msg) {
    logf("warning: %s\n", msg);
}

// gui/DocCanvas.cpp: RenderCache draws through the gpui canvas, which the
// console tools have no window for (step 7)
struct BitmapCacheEntry;
namespace gpui {
struct PaintCtx;
}

bool CanvasDrawTile(gpui::PaintCtx*, BitmapCacheEntry*, Rect, Rect, bool) {
    return false;
}

void CanvasDrawTileOutline(gpui::PaintCtx*, Rect) {}

void CanvasFreeTileImage(BitmapCacheEntry*) {}

// ExternalViewers.cpp is in the SumatraPDF target (it needs WindowTab); the
// command policy asks it whether a viewer is there (step 10b)
struct WindowTab;
struct CustomCommand;

bool IsOpenWithKnownExternalViewerCmd(int) {
    return false;
}

bool IsOpenWithKnownExternalViewerCmd(CustomCommand*) {
    return false;
}

bool HasKnownExternalViewerForCmd(int) {
    return false;
}

bool CanViewWithKnownExternalViewer(WindowTab*, int) {
    return false;
}

bool CanSendAsEmailAttachment(WindowTab*) {
    return false;
}

bool PathMatchFilter(Str, Str) {
    return false;
}

// UpdateCheck.cpp (step 14a) is in the app target only
bool HasPendingPreReleaseUpdate() {
    return false;
}

// GlobalHotkeys.cpp / ExplorerQuickLook.cpp (step 14a) are app-target only
void ReRegisterGlobalHotkeys() {}

void ExplorerQuickLookApplyFromSettings() {}

// ReadAloud.cpp (step 14c) is app-target only; the settings apply the voice
bool ApplyReadAloudVoiceFromSettings() {
    return false;
}

// the MouseMode commands are in SumatraPDFCommon.cpp, app-target only
void CreateMouseModeCommands() {}
void CreateToolbarModeCommands() {}
void CreateColumnMenuCommands() {}
