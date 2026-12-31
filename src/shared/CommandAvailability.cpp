/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "TextSelection.h"
#include "Annotation.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Commands.h"
#include "ExternalViewers.h"
#include "FileHistory.h"
#include "Favorites.h"
#include "UpdateCheck.h"
#if OS_WIN
#include "Installer.h"
#endif
#include "CommandAvailability.h"
#include "SplitView.h"
#include "ComparePdf.h"
#if OS_DARWIN && defined(SUMATRA_NG)
#include "FileAssociations.h"
#endif

// clang-format off

static const i32 gNoDocWhitelist[] = {
    CmdAllTools,
    CmdFindInFiles,
    CmdOpenFile,
    CmdOpenFileNoHistory,
    CmdOpenFileWithOSFilePicker,
    CmdOpenFileWithSumatraFilePicker,
    CmdToggleFilePicker,
    CmdToggleBoolSetting,
    CmdNavigateFilesInFolder,
    CmdNavigateTabs,
    CmdTabOverview,
    CmdExit,
    CmdDefaultEsc,
    CmdNewWindow,
    CmdContributeTranslation,
    CmdOptions,
    CmdInstallPortable,
    CmdFileAssociations,
    CmdSetInverseSearch,
    CmdAdvancedSettings,
    CmdOpenSettingsFile,
    CmdConfigureRestrictedUse,
    CmdConfigureEnforcedSettings,
    CmdChangeLanguage,
    CmdCustomizeToolbar,
    CmdManageStamps,
    CmdChooseOcrEngine,
    CmdOcrLanguageSetup,
    CmdChangeTheme,
    CmdSetMouseMode,
    CmdCheckUpdate,
    CmdHelpOpenManual,
    CmdHelpOpenManualOnWebsite,
    CmdHelpOpenKeyboardShortcuts,
    CmdToggleKeyboardHelp,
    CmdHelpVisitWebsite,
    CmdHelpAbout,
    CmdReportBug,
    CmdRequestFeature,
    CmdDebugShowNotif,
    CmdDebugStartStressTest,
    CmdDebugTogglePredictiveRender,
    CmdDebugToggleRenderInfo,
    CmdDebugToggleCacheInfo,
    CmdDebugToggleRtl,
    CmdDebugToggleDpiOverride,
    CmdChangeScrollbar,
    CmdToggleFullscreen,
    CmdToggleMenuBar,
    CmdToggleToolbar,
    CmdSetToolbarMode,
    CmdToggleCaption,
    CmdToggleInverseSearch,
    CmdToggleDisableLinks,
    CmdToggleHoverPreview,
    CmdToggleWindowsPreviewer,
    CmdToggleWindowsSearchFilter,
    CmdInvertColors,
    CmdToggleGrayscale,
    CmdToggleNightLight,
    CmdToggleLineWeights,
    CmdIncreaseLineWeight,
    CmdDecreaseLineWeight,
    CmdFavoriteToggle,
    CmdFavoriteShowInTab,
    CmdEditFavorites,
    CmdGoToHomePage,
    CmdNewTab,
    CmdToggleVerticalTabs,
    CmdShowLog,
    CmdDebugShowCrashMiniDumps,
    CmdDebugSaveSettings,
    CmdClearHistory,
    CmdRemoveDeletedFilesFromHistory,
    CmdDeleteCachedFiles,
    CmdReopenLastClosedFile,
    CmdListPrinters,
    CmdDebugCrashMe,
    CmdDebugCorruptMemory,
    CmdScreenshot,
    CmdPasteClipboardImage,
    CmdTabGroupRestore,
    CmdSetScreenshotHotkey,
    CmdStopReadAloud,
    CmdSumatraPDFWeb,
    CmdUploadToServer,
    CmdDeleteFromServer,
    CmdImagesToPdf,
    CmdLocateFile,
    0,
};

#if OS_WASM
// No meaning in a browser tab: hidden from menus and the palette rather than
// showing "not supported" (docs/wasm-browser-plan.md).
static const i32 gHiddenOnWasm[] = {
    CmdFindInFiles,
    CmdRunPDFScript,
    CmdLocateFile,
    CmdImagesToPdf,
    // a browser tab can't be minimized
    CmdMinimizeWindow,
    // a browser tab has one canvas, so one window
    CmdNewWindow,
    CmdDuplicateInNewWindow,
    // the web app is always the latest version
    CmdCheckUpdate,
    CmdInstallPrereleaseUpdate,
    // this is SumatraPDF Web already
    CmdSumatraPDFWeb,
    // a page can't register a global hotkey, start programs or list printers
    CmdSetScreenshotHotkey,
    CmdSetInverseSearch,
    CmdInvokeInverseSearch,
    CmdToggleInverseSearch,
    CmdExec,
    CmdViewWithExternalViewer,
    CmdListPrinters,
    CmdFixDefaultApp,
    CmdCreateShortcutToFile,
    CmdOpenSettingsFile,
    CmdChooseOcrEngine,
    CmdOcrLanguageSetup,
    CmdDebugShowCrashMiniDumps,
    CmdConfigureRestrictedUse,
    CmdConfigureEnforcedSettings,
    // there's one file picker here, the browser's
    CmdToggleFilePicker,
    CmdOpenFileWithSumatraFilePicker,
    CmdOpenFileWithOSFilePicker,
    // the path is internal to the page (/uploads)
    CmdShowInFolder,
    CmdCopyFilePath,
    0,
};

static bool IsHiddenOnWasm(int cmdId) {
    for (int i = 0; gHiddenOnWasm[i]; i++) {
        if (gHiddenOnWasm[i] == cmdId) {
            return true;
        }
    }
    return false;
}
#endif

uintptr_t disableIfNoSelection[] = {
    CmdCopySelection,
    CmdShowSelectedText,
    CmdZoomToSelection,
    CmdTrimPagesToSelection,
    CmdFindNextSel,
    CmdFindPrevSel,
    CmdTranslateSelection,
    CmdTranslateSelectionTooltip,
    CmdTranslateSelectionWithDeepL,
    CmdTranslateSelectionWithGoogle,
    CmdTranslateSelectionWithGrokBuild,
    CmdTranslateSelectionWithClaudeCode,
    CmdTranslateSelectionWithOpenAICodex,
    CmdTranslateSelectionWithAntiGravity,
    CmdSearchSelectionWithWikipedia,
    CmdSearchSelectionWithGoogleScholar,
    CmdSearchSelectionWithBing,
    CmdSearchSelectionWithGoogle,
    0,
};

// Needs extracted text. Hide these for images whose text has not been recognized.
static const i32 removeIfNoExtractedText[] = {
    CmdSelectCurrentPage,
    CmdShowSelectedText,
    CmdFindNextSel,
    CmdFindPrevSel,
    CmdTranslateSelection,
    CmdTranslateSelectionTooltip,
    CmdTranslateSelectionWithGoogle,
    CmdTranslateSelectionWithDeepL,
    CmdTranslateSelectionWithGrokBuild,
    CmdTranslateSelectionWithClaudeCode,
    CmdTranslateSelectionWithOpenAICodex,
    CmdTranslateSelectionWithAntiGravity,
    CmdSearchSelectionWithWikipedia,
    CmdSearchSelectionWithGoogleScholar,
    CmdSearchSelectionWithBing,
    CmdSearchSelectionWithGoogle,
    0,
};

// annotations created from a text selection; only Highlight can also fill a
// drawn rectangle. checked after !supportsAnnots already hid them for non-PDF
static const i32 createAnnotFromSelection[] = {
    CmdCreateAnnotHighlight,
    CmdCreateAnnotSquiggly,
    CmdCreateAnnotStrikeOut,
    CmdCreateAnnotUnderline,
    0,
};

static const i32 removeIfNoInternetPerms[] = {
    CmdCheckUpdate,
    CmdReportBug,
    CmdRequestFeature,
    CmdTranslateSelectionWithGoogle,
    CmdTranslateSelectionWithDeepL,
    CmdSearchSelectionWithGoogle,
    CmdSearchGoogleLens,
    CmdSearchGoogleLensPage,
    CmdSearchGoogleLensImage,
    CmdSearchSelectionWithBing,
    CmdSearchSelectionWithWikipedia,
    CmdSearchSelectionWithGoogleScholar,
    CmdHelpVisitWebsite,
    CmdHelpOpenManualOnWebsite,
    CmdHelpOpenKeyboardShortcuts,
    CmdContributeTranslation,
    CmdSumatraPDFWeb,
    CmdOpenFromURL,
    CmdDebugShowDownloadedFonts,
    CmdUploadToServer,
    CmdDeleteFromServer,
    0,
};

static const i32 removeIfNoFullscreenPerms[] = {
    CmdTogglePresentationMode,
    CmdStartSlideshow,
    CmdToggleFullscreen,
    0,
};

static const i32 removeIfNoPrefsPerms[] = {
    CmdOptions,
    CmdCustomizeToolbar,
    CmdManageStamps,
    CmdChooseOcrEngine,
    CmdSetInverseSearch,
    CmdAdvancedSettings,
    CmdOpenSettingsFile,
    CmdPinSelectedDocument,
    CmdForgetSelectedDocument,
    CmdFavoriteAdd,
    CmdFavoriteDel,
    CmdFavoriteToggle,
    CmdFavoriteShowInTab,
    CmdEditFavorites,
    CmdToggleFavoritesSort,
    CmdGoToNextFavorite,
    CmdGoToPrevFavorite,
    CmdSumatraPDFWeb,
    CmdDebugSaveSettings,
    0,
};

static const i32 removeIfNoCopyPerms[] = {
    CmdFindInFiles,
    CmdTranslateSelection,
    CmdTranslateSelectionTooltip,
    CmdShowSelectedText,
    CmdShowScannedRegionText,
    CmdTranslateSelectionWithGoogle,
    CmdTranslateSelectionWithDeepL,
    CmdSearchSelectionWithGoogle,
    CmdSearchSelectionWithBing,
    CmdSearchSelectionWithWikipedia,
    CmdSearchSelectionWithGoogleScholar,
    CmdSelectAll,
    CmdSelectCurrentPage,
    CmdCopySelection,
    CmdCopyLinkTarget,
    CmdCopyComment,
    CmdCopyImage,
    CmdCopySelectionAsImage,
    CmdCopyTextFromScannedRegion,
    CmdToggleAutoOcr,
    CmdRecognizeTextOnPage,
    CmdRedoPageOcr,
    CmdRecognizeTextRange,
    CmdShowOcrResults,
    CmdSearchScannedPages,
    CmdSaveSelectionAsImage,
    CmdSearchGoogleLens,
    CmdSearchGoogleLensPage,
    CmdSearchGoogleLensImage,
    CmdCutAnnotation,
    CmdCopyAnnotation,
    CmdPasteAnnotation,
    0,
};

static const i32 removeIfNoDiskAccessPerm[] = {
    CmdFindInFiles,
    CmdRunPDFScript,
    CmdLocateFile,
    CmdImagesToPdf,
    CmdNewWindow,
    CmdOpenFile,
    CmdOpenFileNoHistory,
    CmdOpenFileWithOSFilePicker,
    CmdOpenFileWithSumatraFilePicker,
    CmdOpenFromURL,
    CmdToggleFilePicker,
    CmdOpenNextFileInFolder,
    CmdOpenPrevFileInFolder,
    CmdNavigateFilesInFolder,
    CmdClose,
    CmdShowInFolder,
    CmdSaveAs,
    CmdSaveSelectionAsImage,
    CmdRenameFile,
    CmdDeleteFile,
    CmdDeleteFileAndOpenNext,
    CmdSendByEmail,
    CmdContributeTranslation,
    CmdAdvancedSettings,
    CmdOpenSettingsFile,
    CmdFavoriteAdd,
    CmdFavoriteDel,
    CmdFavoriteToggle,
    CmdFavoriteShowInTab,
    CmdEditFavorites,
    CmdToggleFavoritesSort,
    CmdOpenSelectedDocument,
    CmdOpenSelectedDocumentNewCopy,
    CmdPinSelectedDocument,
    CmdForgetSelectedDocument,
    CmdInvokeInverseSearch,
    CmdSetInverseSearch,
    CmdPasteClipboardImage,
    CmdCreateShortcutToFile,
    CmdSaveEmbeddedFile,
    CmdShowLog,
    CmdDebugShowCrashMiniDumps,
    CmdCopyTemporaryFileToNonTemporary,
    CmdShowGeneratedHTML,
    0,
};

static const i32 removeIfAnnotsNotSupported[] = {
    CmdSaveAnnotations,
    CmdSaveAnnotationsNewFile,
    CmdDiscardChanges,
    CmdApplyRedactions,
    // signing writes a signature widget into the PDF, so it needs the same
    // "this engine can be edited and re-saved" support annotations do
    CmdSignDocument,
    CmdDeleteAnnotation,
    CmdEditAnnotationText,
    CmdShowAnnotations,
    CmdHideAnnotations,
    CmdToggleShowAnnotations,
    CmdToggleEditPDF,
    CmdToggleEditContent,
    // added past the CmdCreateAnnotFirst..CmdCreateAnnotLast range, so the
    // range check doesn't catch it
    CmdCreateAnnotImageFromClipboard,
    CmdInsertImage,
    CmdSignWithImage,
    CmdAnnotationHighlightBrush,
    CmdInkHighlighter,
    CmdToggleInkHighlight,
    CmdInkEraser,
    CmdInsertBlankPage,
    CmdRotatePdfPageLeft,
    CmdRotatePdfPageRight,
    CmdInsertPdfPages,
    CmdFindAnnotation,
    CmdGoToNextAnnotation,
    CmdGoToPrevAnnotation,
    CmdCutAnnotation,
    CmdCopyAnnotation,
    CmdPasteAnnotation,
    CmdUndo,
    CmdRedo,
    CmdAddComment,
    0,
};

static const i32 removeIfChm[] = {
    CmdSinglePageView,
    CmdFacingView,
    CmdToggleAutomaticColumns,
    CmdConfigureView,
    CmdSetColumns,
    CmdBookView,
    CmdToggleContinuousView,
    CmdRotateLeft,
    CmdRotateRight,
    CmdTogglePresentationMode,
    CmdStartSlideshow,
    CmdZoomFitPage,
    CmdZoomActualSize,
    CmdZoomFitWidth,
    CmdZoomFitHeight,
    CmdZoomFitContent,
    CmdZoomFitVisible,
    CmdZoomFitByOrientation,
    CmdDebugShowFitContentArea,
    CmdZoomShrinkToFit,
    CmdZoom6400,
    CmdZoom3200,
    CmdZoom1600,
    CmdZoom800,
    CmdZoom12_5,
    CmdZoom8_33,
    CmdInvokeInverseSearch,
    0,
};

static const i32 gBlacklistCommandsFromPalette[] = {
    CmdNone,
    CmdCommandPalette,
    CmdNavigateTableOfContents,
    CmdNavigateFavorites,
    CmdNavigateTabs,
    CmdNavigateHistory,
    CmdNavigateAnnotations,
    CmdQuickEditSettings,
    CmdNextTabSmart,
    CmdPrevTabSmart,
    CmdSetTheme,
    CmdSetToolbarMode,
    CmdOpenSelectedDocument,
    CmdOpenSelectedDocumentNewCopy,
    CmdPinSelectedDocument,
    CmdForgetSelectedDocument,
    CmdExpandAll,
    CmdCollapseAll,
    CmdTocExpandToLevel1,
    CmdTocExpandToLevel2,
    CmdTocExpandToLevel3,
    CmdTocCollapseSameLevel,
    CmdTocExpandChapter,
    CmdTocCollapseChapter,
    CmdMoveFrameFocus,
    CmdFavoriteDel,
    CmdPresentationWhiteBackground,
    CmdPresentationBlackBackground,
    CmdSaveEmbeddedFile,
    CmdOpenEmbeddedPDF,
    CmdSaveAttachment,
    CmdOpenAttachment,
    CmdCreateShortcutToFile,
    CmdSetDocumentColorsFollowTheme,
    CmdFileHistory,
    CmdFavorite,
    CmdUploadToServer,
    CmdDeleteFromServer,
    0,
};

static const i32 gCommandsDebugOnly[] = {
    CmdDebugCorruptMemory,
    CmdDebugCrashMe,
    CmdDebugShowNotif,
    CmdDebugStartStressTest,
    CmdDebugToggleDpiOverride,
    0,
};

// clang-format on

template <typename T>
static bool CmdIdInList(int cmdId, const T* ids) {
    for (int i = 0; ids[i]; i++) {
        if ((int)ids[i] == cmdId) {
            return true;
        }
    }
    return false;
}

// Graph paper and the transparency checkerboard are drawn on a paginated
// page. Comics, image folders and single images skip both.
static bool UsesPageOverlay(const AppCommandCtx& ctx) {
    return ctx.isFixedPage && !ctx.isImageCollection;
}

static CommandVisibility MapForSurface(CommandVisibility v, CommandSurface surface) {
    if (surface == CommandSurface::Palette && v == CommandVisibility::Disable) {
        return CommandVisibility::Hide;
    }
    return v;
}

bool CmdWorksWithoutDocument(int cmdId) {
    return CmdIdInList(cmdId, gNoDocWhitelist);
}

// Shared by menu/palette filtering and dispatch (including shortcuts).
bool CommandChangesEnforcedSetting(int cmdId) {
    if (!gSettings) {
        return false;
    }
    switch (cmdId) {
        case CmdToggleVerticalTabs:
            return IsSettingEnforced(&gSettings->verticalTabs);
        case CmdToggleMenuBar:
            return IsSettingEnforced(&gSettings->showMenubar);
        case CmdIncreaseLineWeight:
        case CmdDecreaseLineWeight:
            return IsSettingEnforced(&gSettings->lineWeightLevel) ||
                   (IsSettingEnforced(&gSettings->showLineWeights) &&
                    (!gSettings->showLineWeights ||
                     (cmdId == CmdDecreaseLineWeight && gSettings->lineWeightLevel <= 2)));
        case CmdToggleLineWeights:
            return IsSettingEnforced(&gSettings->showLineWeights) ||
                   (gSettings->lineWeightLevel == 1 && IsSettingEnforced(&gSettings->lineWeightLevel));
        case CmdSetMouseMode:
            return IsSettingEnforced(&gSettings->mouseMode);
        case CmdChangeLanguage:
            return IsSettingEnforced(&gSettings->uiLanguage);
        case CmdSetDocumentColorsFollowTheme:
            return IsSettingEnforced(&gSettings->documentColorsFollowTheme);
        case CmdToggleLinks:
            return IsSettingEnforced(&gSettings->showLinks);
        case CmdToggleDisableLinks:
            return IsSettingEnforced(&gSettings->disableLinks);
        case CmdToggleHighlightFormFields:
            return IsSettingEnforced(&gSettings->highlightFormFields);
        case CmdToggleHoverPreview:
            return IsSettingEnforced(&gSettings->citationHoverDelay);
        case CmdSetInverseSearch:
            return IsSettingEnforced(&gSettings->inverseSearchCmdLine);
        case CmdChangeTheme:
        case CmdSetTheme:
        case CmdToggleLightDarkTheme:
            return IsSettingEnforced(&gSettings->theme);
        case CmdToggleToolbar:
        case CmdSetToolbarMode:
            return IsSettingEnforced(&gSettings->toolbar);
        default:
            return false;
    }
}

CommandVisibility GetCommandVisibility(int cmdId, const AppCommandCtx& ctx, CommandSurface surface) {
    if (CommandChangesEnforcedSetting(cmdId)) {
        return CommandVisibility::Hide;
    }
#if !OS_WIN
    if (cmdId == CmdToggleCaption) {
        return CommandVisibility::Hide;
    }
#endif
#if OS_WASM
    if (IsHiddenOnWasm(cmdId)) {
        return CommandVisibility::Hide;
    }
#endif
    if (cmdId <= CmdFirst) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdConfigureEnforcedSettings) {
#if OS_WIN && !defined(SUMATRA_NG)
        if (!IsProcessAdmin() || !CanAccessDisk() || !HasPermission(Perm::SavePreferences)) {
            return CommandVisibility::Hide;
        }
#else
        return CommandVisibility::Hide;
#endif
    }
    if (cmdId == CmdInstallPortable) {
#if OS_WIN
        if (!CanInstallPortable()) {
            return CommandVisibility::Hide;
        }
#else
        return CommandVisibility::Hide;
#endif
    }
    if (cmdId == CmdFileAssociations) {
#if (OS_WIN && !defined(SUMATRA_NG)) || (OS_DARWIN && defined(SUMATRA_NG))
        if (!CanConfigureFileAssociations()) {
            return CommandVisibility::Hide;
        }
#else
        return CommandVisibility::Hide;
#endif
    }
    if ((cmdId == CmdReportBug || cmdId == CmdRequestFeature) &&
        (OS_WASM || !HasPermission(Perm::CrashReports | Perm::DiskAccess))) {
        return CommandVisibility::Hide;
    }

    // sumatrapdfrestrict.ini wins over every rule below (e.g. the no-document whitelist)
    if (!HasPermission(Perm::InternetAccess) && CmdIdInList(cmdId, removeIfNoInternetPerms)) {
        return CommandVisibility::Hide;
    }
    if (!HasPermission(Perm::FullscreenAccess) && CmdIdInList(cmdId, removeIfNoFullscreenPerms)) {
        return CommandVisibility::Hide;
    }
    if (!HasPermission(Perm::SavePreferences) && CmdIdInList(cmdId, removeIfNoPrefsPerms)) {
        return CommandVisibility::Hide;
    }
    if (!HasPermission(Perm::PrinterAccess) && (cmdId == CmdPrint || cmdId == CmdPrintSelection)) {
        return CommandVisibility::Hide;
    }
    if (!CanAccessDisk()) {
        if (CmdIdInList(cmdId, removeIfNoDiskAccessPerm)) {
            return CommandVisibility::Hide;
        }
        if (CmdIdInList(cmdId, removeIfAnnotsNotSupported)) {
            return CommandVisibility::Hide;
        }
        if (IsOpenWithKnownExternalViewerCmd(cmdId)) {
            return CommandVisibility::Hide;
        }
    }
    if (!HasPermission(Perm::CopySelection) && CmdIdInList(cmdId, removeIfNoCopyPerms)) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdDebugToggleDpiOverride && !ctx.debugDpiOverrideAvailable) {
        return CommandVisibility::Hide;
    }
#if !OS_WIN && !OS_DARWIN && !defined(SUMATRA_HAVE_OPENSSL)
    if (cmdId == CmdSignDocument) {
        return CommandVisibility::Hide;
    }
#endif

    CustomCommand* cmd = FindCustomCommand(cmdId);
    int origCmdId = cmd ? cmd->origId : 0;
    if (origCmdId == CmdSetTheme) {
        if (surface == CommandSurface::Palette) {
            return CommandVisibility::Hide;
        }
        return CommandVisibility::Show;
    }

    if (cmdId == CmdInsertTextSnippet || cmdId == CmdInsertTextStamp) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdToggleLayers && !ctx.hasLayers) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdShowSignatures && !ctx.hasSignatures) {
        return CommandVisibility::Hide;
    }
    // only a document from a temporary folder has somewhere to be copied (#6437)
    if (cmdId == CmdCopyTemporaryFileToNonTemporary) {
#if OS_WASM
        return CommandVisibility::Hide;
#else
        if (!ctx.isDocLoaded || !IsTemporaryFile(ctx.filePath)) {
            return CommandVisibility::Hide;
        }
#endif
    }
    if ((origCmdId == CmdInsertTextSnippet || origCmdId == CmdInsertTextStamp) && !ctx.supportsAnnots) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdAIChatWithClaudeCode || cmdId == CmdAIChatWithGrokBuild || cmdId == CmdAIChatWithOpenAICodex ||
        cmdId == CmdAIChatWithAntiGravity || cmdId == CmdAIChatWithCustomAPI) {
        if (!ctx.aiChatAvailable) {
            return CommandVisibility::Hide;
        }
        // Hide (not disable) so the "AI chat with document" context submenu is
        // empty and dropped for unsupported types (images, comics, DjVu, …).
        if (!ctx.aiChatSupported) {
            return CommandVisibility::Hide;
        }
    }
    // the toolbar button: greyed out, not removed, where chat is not supported
    if (cmdId == CmdToggleAIChat) {
        if (!ctx.aiChatAvailable) {
            return CommandVisibility::Hide;
        }
        if (!ctx.aiChatSupported) {
            return MapForSurface(CommandVisibility::Disable, surface);
        }
    }
    if (cmdId == CmdTranslateSelectionWithGrokBuild && !ctx.grokInstalled) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdTranslateSelectionWithClaudeCode && !ctx.claudeInstalled) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdTranslateSelectionWithOpenAICodex && !ctx.codexInstalled) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdTranslateSelectionWithAntiGravity && !ctx.antiGravityInstalled) {
        return CommandVisibility::Hide;
    }

    if (surface == CommandSurface::Palette) {
        if (CmdIdInList(cmdId, gCommandsDebugOnly)) {
            if (!gIsDebugBuild) {
                return CommandVisibility::Hide;
            }
        }
        if (CmdIdInList(cmdId, gBlacklistCommandsFromPalette)) {
            return CommandVisibility::Hide;
        }
        // context menu keeps the page element under the cursor; palette dispatch
        // has none, so these would no-op
        if (cmdId == CmdCopyImage || cmdId == CmdCopyLinkTarget || cmdId == CmdCopyComment ||
            cmdId == CmdShowAnnotationText) {
            return CommandVisibility::Hide;
        }
        if (cmdId == CmdFixDefaultApp) {
            return CommandVisibility::Hide;
        }
        if (origCmdId == CmdFixDefaultApp) {
            Str ext = GetCommandStringArg(cmd, kCmdArgExt, {});
            if (len(ext) == 0) {
                return CommandVisibility::Hide;
            }
        }
        if (cmdId == CmdInstallPrereleaseUpdate && !HasPendingPreReleaseUpdate()) {
            return CommandVisibility::Hide;
        }
    }

    if (CmdCloseMissingTabs == cmdId) {
        // checking the files here would stat them on every menu build (#6369)
        return ctx.hasDocTabs ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (CmdCloseOtherTabs == cmdId) {
        return ctx.canCloseOtherTabs ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (CmdCloseTabsToTheRight == cmdId) {
        return ctx.canCloseTabsToRight ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (CmdCloseTabsToTheLeft == cmdId) {
        return ctx.canCloseTabsToLeft ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    int groupCmdId = origCmdId ? origCmdId : cmdId;
    if (groupCmdId == CmdStripGroupNew) {
        return ctx.tabCanGroup ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (groupCmdId == CmdStripGroupAddTab) {
        // the bare command has no group to add to: menus make one per group
        bool ok = origCmdId && ctx.tabCanGroup && ctx.nOtherStripGroups > 0;
        return ok ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (groupCmdId == CmdStripGroupRemoveTab || groupCmdId == CmdStripGroupToggle ||
        groupCmdId == CmdStripGroupRename || groupCmdId == CmdStripGroupColor || groupCmdId == CmdStripGroupUngroup ||
        groupCmdId == CmdStripGroupClose) {
        return ctx.tabInGroup ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (CmdReopenLastClosedFile == cmdId) {
        return RecentlyClosedDocumentsCount() > 0 ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdTabGroupSave || origCmdId == CmdTabGroupSave) {
        if (surface == CommandSurface::Palette) {
            return ctx.hasDocTabs ? CommandVisibility::Show : CommandVisibility::Hide;
        }
        return ctx.hasOpenDocuments ? CommandVisibility::Show : CommandVisibility::Disable;
    }
    if (cmdId == CmdTabOverview) {
        return SettingsUseTabs() && ctx.hasDocTabs ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdRenameTab) {
        return SettingsUseTabs() && len(ctx.filePath) > 0 ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdGoToHomePage || cmdId == CmdNewTab || cmdId == CmdToggleVerticalTabs) {
        return SettingsUseTabs() ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdNextTab || cmdId == CmdPrevTab || cmdId == CmdNextTabSmart || cmdId == CmdPrevTabSmart ||
        cmdId == CmdMoveTabLeft || cmdId == CmdMoveTabRight) {
        return ctx.nTabs >= 2 ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if ((cmdId == CmdToggleWindowsPreviewer || cmdId == CmdToggleWindowsSearchFilter ||
         cmdId == CmdTogglePdfPreviewLogging) &&
        !ctx.shellIntegrationInstalled) {
        return CommandVisibility::Hide;
    }

    bool imageWithoutText = ctx.isImageCollection && !ctx.hasRecognizedImageText;
    if (cmdId == CmdStopReadAloud) {
        if (!ctx.ttsAvailable) {
            return CommandVisibility::Hide;
        }
        if (imageWithoutText) {
            return CommandVisibility::Hide;
        }
        // listed while a session is active (speaking or paused) so speech can be
        // stopped when the playback bar is gone; grayed otherwise
        if (ctx.isSpeaking || ctx.canContinueReadAloud) {
            return CommandVisibility::Show;
        }
        return MapForSurface(CommandVisibility::Disable, surface);
    }

    // on the whitelist too, so checked before it
    if ((cmdId == CmdCheckUpdate) && gIsStoreBuild) {
        return CommandVisibility::Hide;
    }

    if (cmdId >= CmdComparePdfs && cmdId <= CmdCloseComparison) {
        return CanCompareCommand(ctx.win, cmdId) ? CommandVisibility::Show
                                                 : MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId >= CmdToggleSplitView && cmdId <= CmdCloseSplitView) {
        return CanSplitCommand(ctx.win, cmdId) ? CommandVisibility::Show
                                               : MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdStartSlideshow && !ctx.isFixedPage) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdReadModeSentenceLines) {
        return ctx.isReadMode ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId >= CmdReadModeOriginal && cmdId <= CmdReadModeBilingual) {
        bool allowed = cmdId == CmdReadModeOriginal ||
                       HasPermission(Perm::CopySelection | Perm::AIChat | Perm::InternetAccess | Perm::DiskAccess);
        return ctx.isReadMode && allowed ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdToggleReadMode) {
        return ctx.canToggleReadMode ? CommandVisibility::Show : CommandVisibility::Hide;
    }

    // works on a failed load too: that is when looking at the bytes helps
    if (cmdId == CmdViewAsHex) {
        bool canView = !ctx.isHexTab && len(ctx.filePath) > 0 && CanAccessDisk();
        return canView ? MapForSurface(CommandVisibility::Show, surface) : CommandVisibility::Hide;
    }

    if (CmdWorksWithoutDocument(cmdId)) {
        return MapForSurface(CommandVisibility::Show, surface);
    }

    if (!ctx.isDocLoaded) {
        // a Shortcuts / toolbar entry is a clone with its own id: the command
        // it stands for decides, with all its checks (#6495)
        if (origCmdId && CmdWorksWithoutDocument(origCmdId)) {
            return GetCommandVisibility(origCmdId, ctx, surface);
        }
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdTogglePageGrid || cmdId == CmdConfigurePageGrid || cmdId == CmdToggleTransparencyGrid ||
        cmdId == CmdToggleLinks) {
        if (!UsesPageOverlay(ctx)) {
            return CommandVisibility::Hide;
        }
    }
    // outlines image elements on the page canvas
    if (cmdId == CmdToggleImages && !ctx.isFixedPage) {
        return CommandVisibility::Hide;
    }
    // empty widget tint; only a PDF has form fields
    if (cmdId == CmdToggleHighlightFormFields && !ctx.isPdf) {
        return CommandVisibility::Hide;
    }
    if (imageWithoutText && (CmdIdInList(cmdId, removeIfNoExtractedText) || cmdId == CmdSelectionHandler ||
                             origCmdId == CmdSelectionHandler)) {
        return CommandVisibility::Hide;
    }
    // selects the page's text; CHM / markdown use their own select-all
    if (!ctx.isFixedPage && cmdId == CmdSelectCurrentPage) {
        return CommandVisibility::Hide;
    }
    // search has nothing to scan; the item stays, greyed, as in the Go To menu
    if ((cmdId == CmdFindFirst || cmdId == CmdFindSidebar || cmdId == CmdFindHistory) && imageWithoutText &&
        !ctx.ocrSearchEnabled) {
        return MapForSurface(CommandVisibility::Disable, surface);
    }

    if ((cmdId == CmdNavigateThumbnail || cmdId == CmdToggleThumbnails) && !ctx.isFixedPage) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdShowGeneratedHTML && !ctx.isMarkdown) {
        return CommandVisibility::Hide;
    }

    // a Shortcuts / toolbar entry is a clone with its own id, so it's the
    // command it stands for that decides
    int knownEVCmdId = 0;
    if (IsOpenWithKnownExternalViewerCmd(cmdId)) {
        knownEVCmdId = cmdId;
    } else if (IsOpenWithKnownExternalViewerCmd(cmd)) {
        knownEVCmdId = origCmdId;
    }

    if (ctx.tab && knownEVCmdId) {
        bool canView = CanViewWithKnownExternalViewer(ctx.tab, knownEVCmdId);
        return canView ? CommandVisibility::Show : CommandVisibility::Hide;
    }

    if (origCmdId == CmdViewWithExternalViewer || knownEVCmdId) {
        if (knownEVCmdId) {
            bool canView = HasKnownExternalViewerForCmd(knownEVCmdId);
            return canView ? CommandVisibility::Show : CommandVisibility::Hide;
        }
        Str filter = GetCommandStringArg(cmd, kCmdArgFilter, {});
        // ctx.filePath can be null for an in-memory doc (loaded but no file on
        // disk); such a doc can't match an external-viewer file filter
        bool matches = ctx.filePath && PathMatchFilter(ctx.filePath, filter);
        return matches ? CommandVisibility::Show : CommandVisibility::Hide;
    }

    if ((cmdId == CmdSelectionHandler) || (origCmdId == CmdSelectionHandler) ||
        CmdIdInList(cmdId, disableIfNoSelection)) {
        return ctx.hasSelection ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }

    if (cmdId == CmdToggleMenuBar) {
        return ctx.allowToggleMenuBar ? CommandVisibility::Show : CommandVisibility::Hide;
    }

    if (!ctx.supportsAnnots) {
        if ((cmdId >= (int)CmdCreateAnnotFirst) && (cmdId <= (int)CmdCreateAnnotLast)) {
            return CommandVisibility::Hide;
        }
        if (CmdIdInList(cmdId, removeIfAnnotsNotSupported)) {
            return CommandVisibility::Hide;
        }
    }

    bool canFillRect = cmdId == CmdCreateAnnotHighlight && ctx.hasDrawnRectSelection;
    if (!ctx.hasTextSelection && !canFillRect && CmdIdInList(cmdId, createAnnotFromSelection)) {
        return MapForSurface(CommandVisibility::Disable, surface);
    }

    if (ctx.isChm && CmdIdInList(cmdId, removeIfChm)) {
        return CommandVisibility::Hide;
    }

    // checked here, not in the ctx: it stats the file, slow on network drives (#6369)
    if (cmdId == CmdSendByEmail && !(ctx.tab && CanSendAsEmailAttachment(ctx.tab))) {
        return CommandVisibility::Hide;
    }

    if (!ctx.isReflowable && cmdId == CmdChangeEbookSettings) {
        // font, line spacing and CSS only mean something for a reflowed document
        return CommandVisibility::Hide;
    }

    // any document with rendered pages converts to images; an ebook as laid out (#6505)
    if (cmdId == CmdConvertPdfToImages && !ctx.isFixedPage) {
        return CommandVisibility::Hide;
    }
    if (!ctx.isPdf) {
        if (cmdId == CmdPdfShowInfo || cmdId == CmdPdfBake || cmdId == CmdPdfCompress || cmdId == CmdPdfDecompress ||
            cmdId == CmdPdfEncrypt || cmdId == CmdPdfDecrypt || cmdId == CmdPdfDeletePages ||
            cmdId == CmdTogglePageBoxes || cmdId == CmdToggleEditPDF || cmdId == CmdToggleEditContent ||
            cmdId == CmdMergePDF || cmdId == CmdRunPDFScript || cmdId == CmdSaveTrimmedPagesAs ||
            cmdId == CmdPdfWatermark || cmdId == CmdPdfAddPageNumbers || cmdId == CmdInsertBlankPage ||
            cmdId == CmdRotatePdfPageLeft || cmdId == CmdRotatePdfPageRight || cmdId == CmdInsertPdfPages) {
            return CommandVisibility::Hide;
        }
        // XPS, EPUB, ... (anything MuPDF opened) extract to a new PDF (#6509)
        if (cmdId == CmdPdfExtractPages && ctx.engineKind != kindEngineMupdf) {
            return CommandVisibility::Hide;
        }
    }
    if (ctx.pageCount < 2) {
        if (cmdId == CmdPdfDeletePages || cmdId == CmdPdfExtractPages) {
            return CommandVisibility::Hide;
        }
    }
    if (ctx.isPdf && ctx.isPdfEncrypted && cmdId == CmdPdfEncrypt) {
        return CommandVisibility::Hide;
    }
    if (ctx.isPdf && !ctx.isPdfEncrypted && cmdId == CmdPdfDecrypt) {
        return CommandVisibility::Hide;
    }
    if (!ctx.isPdfRestricted && cmdId == CmdPdfRemovePermissions) {
        return CommandVisibility::Hide;
    }

    if (!ctx.hasToc && (cmdId == CmdDocumentShowOutline || cmdId == CmdExpandToCurrentPage ||
                        cmdId == CmdGoToPrevChapter || cmdId == CmdGoToNextChapter)) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdAutoGenerateTOC && ctx.engineKind != kindEngineMupdf) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdShowErrors && !ctx.engineHasErrors) {
        return CommandVisibility::Hide;
    }

    if ((cmdId == CmdGoToNextFavorite || cmdId == CmdGoToPrevFavorite) && !HasFavorites()) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdDocumentExtractText) {
        bool canExtract = ctx.engineKind == kindEngineMupdf || ctx.engineKind == kindEngineDjVu;
        if (ctx.isImageCollection ? !ctx.canRecognizePages : !canExtract) {
            return CommandVisibility::Hide;
        }
    }

    // a PDF's annotations as Markdown or CSV; wasm has no files to write them to
    if (cmdId == CmdExportAnnotations && (OS_WASM || !ctx.isPdf || !ctx.supportsAnnots)) {
        return CommandVisibility::Hide;
    }

    if ((cmdId == CmdExportWord || cmdId == CmdExportExcel || cmdId == CmdExportJson ||
         cmdId == CmdExportMarkdownArchive) &&
        !ctx.canExportOffice) {
        return CommandVisibility::Hide;
    }

    // the Markdown export of `cli markdown`; wasm has no files to write it to
    if (cmdId == CmdExportMarkdown) {
#if OS_WASM
        return CommandVisibility::Hide;
#else
        bool canExtract = ctx.engineKind == kindEngineMupdf || ctx.engineKind == kindEngineDjVu;
        if (!canExtract || ctx.isImageCollection) {
            return CommandVisibility::Hide;
        }
#endif
    }

    bool isTextSelectCmd = cmdId == CmdSelectTextViaKeyboard || cmdId == CmdToggleTextSelecting ||
                           cmdId == CmdExtendSelectionCharLeft || cmdId == CmdExtendSelectionCharRight ||
                           cmdId == CmdExtendSelectionWordLeft || cmdId == CmdExtendSelectionWordRight;
    if (isTextSelectCmd) {
        // CHM and Markdown do their own selection (#4684, #4116).
        if (imageWithoutText || ctx.isChm || !ctx.engineKind) {
            return CommandVisibility::Hide;
        }
    }

    if (cmdId == CmdToggleKeyboardLinkFollowing) {
        // pages of image collections (comic books, image folders, single
        // images) can't carry links; CHM / markdown handle their own (#2629)
        if (ctx.isImageCollection || ctx.isChm || !ctx.engineKind) {
            return CommandVisibility::Hide;
        }
    }

    if (cmdId == CmdToggleMangaMode) {
        if (!ctx.isFixedPage) {
            return CommandVisibility::Hide;
        }
        // available in single page view too: right-to-left also decides which
        // way the page turns and which side of the canvas advances (#1264)
    }

    if (cmdId == CmdToggleAutoRotateWidePages && ctx.engineKind != kindEngineComicBooks) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdToggleUniformPageWidth && !ctx.isFixedPage) {
        return CommandVisibility::Hide;
    }

    if ((cmdId == CmdToggleTrimEmptyMargins || cmdId == CmdToggleTrimTopBottom ||
         cmdId == CmdToggleTrimHeadersFooters || cmdId == CmdTrimHeadersFootersDialog ||
         cmdId == CmdTrimPagesToSelection || cmdId == CmdShowWholePages || cmdId == CmdToggleReadColumns ||
         cmdId == CmdToggleColumnsWholePage) &&
        !ctx.isFixedPage) {
        return CommandVisibility::Hide;
    }

    if ((cmdId == CmdToggleFreePan || cmdId == CmdToggleFacingStepOne || cmdId == CmdToggleMirror ||
         cmdId == CmdToggleAutomaticColumns || cmdId == CmdSetColumns || origCmdId == CmdSetColumns ||
         cmdId == CmdConfigureView) &&
        !ctx.isFixedPage) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdSetColumns && surface == CommandSurface::Palette) {
        // takes an argument, e.g. [CmdSetColumns 4] in Shortcuts
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdCountWords && (!ctx.isFixedPage || ctx.isImageCollection)) {
        return CommandVisibility::Hide;
    }

    if ((cmdId == CmdAdjustBrightness || cmdId == CmdAdjustContrast) && !ctx.isFixedPage) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdConvertEpubToPdf && !ctx.isEpub) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdConvertCajToPDF && ctx.engineKind != kindEngineCaj) {
        return CommandVisibility::Hide;
    }

    if (cmdId == CmdConvertToPDF) {
        // comic books, image folders, single images (issue #4118), OFD
        if (!ctx.isDocLoaded || !(ctx.isImageCollection || ctx.isOfd)) {
            return CommandVisibility::Hide;
        }
    }

    if (cmdId == CmdReplaceImage || cmdId == CmdEditImageExternally) {
#if defined(SUMATRA_NG) && OS_WASM
        // a browser has no other app to edit in, and no file path to replace from
        return CommandVisibility::Hide;
#endif
        if (surface == CommandSurface::Palette || !ctx.isPdf) {
            return CommandVisibility::Hide;
        }
    }

    if (surface == CommandSurface::Palette && ctx.engineKind != kindEngineImage) {
        // The context menu can edit an image embedded in another document because it
        // retains the page element under the cursor. Palette commands only receive the
        // current tab, so these operations are available for standalone images only.
        if (cmdId == CmdSaveImage || cmdId == CmdCropImage || cmdId == CmdResizeImage ||
            cmdId == CmdConvertImageToPdf) {
            return CommandVisibility::Hide;
        }
    }

    if (cmdId == CmdToggleInkHighlight) {
        auto* a = ctx.annotationUnderCursor ? ctx.annotationUnderCursor : ctx.selectedAnnotation;
        if (!AnnotationIsLive(a) || a->type != AnnotationType::Ink) {
            return MapForSurface(CommandVisibility::Disable, surface);
        }
    }
    if (cmdId == CmdDeleteAnnotation && !ctx.annotationUnderCursor && !ctx.selectedAnnotation) {
        return MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdEditAnnotationText) {
        // a form field's value is typed into the field itself
        Annotation* annot = ctx.annotationUnderCursor ? ctx.annotationUnderCursor : ctx.selectedAnnotation;
        bool can = AnnotationIsLive(annot) && annot->type != AnnotationType::Widget;
        return can ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }

    if (cmdId == CmdUndo || cmdId == CmdRedo) {
        bool can = (cmdId == CmdUndo) ? ctx.canUndo : ctx.canRedo;
        return can ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }

    if (cmdId == CmdCopyAnnotation || cmdId == CmdCutAnnotation) {
        Annotation* annot = ctx.annotationUnderCursor;
        if (!annot || !AnnotationCanBeCopied(annot->type)) {
            annot = ctx.selectedAnnotation;
        }
        bool can = AnnotationIsLive(annot) && AnnotationCanBeCopied(annot->type);
        return can ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdPasteAnnotation) {
        return HasCopiedAnnotation() ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }

    if (cmdId == CmdSaveTrimmedPagesAs) {
        return ctx.hasTrimmedPages ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdInsertPdfPages && !HasPermission(Perm::DiskAccess)) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdSaveAnnotationPreset && (!ctx.selectedAnnotation || !HasPermission(Perm::SavePreferences))) {
        return MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdPdfPoster && ctx.isPdf && (!ctx.allowsPrinting || !HasPermission(Perm::PrinterAccess))) {
        return MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdPdfHeadersFooters || cmdId == CmdPdfPoster || cmdId == CmdPdfNup || cmdId == CmdPdfBooklet ||
        cmdId == CmdPdfResizePages || cmdId == CmdPdfAddMargins || cmdId == CmdPdfReplacePages ||
        cmdId == CmdPdfEditPageLabels || cmdId == CmdPdfInterleave || cmdId == CmdFindReplace ||
        cmdId == CmdFindRedact || cmdId == CmdReviewAnnotations || cmdId == CmdSaveAnnotationPreset ||
        cmdId == CmdUseAnnotationPreset) {
        return ctx.isPdf && HasPermission(Perm::DiskAccess) && !OS_WASM ? CommandVisibility::Show
                                                                        : CommandVisibility::Hide;
    }
    if (cmdId == CmdAdjustPdfPages) {
        return ctx.isPdf && HasPermission(Perm::DiskAccess) ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdSaveSearchablePdf) {
        bool supported = ctx.isPdf || (ctx.isImageCollection && ctx.canRecognizePages);
        bool available = supported && HasPermission(Perm::DiskAccess) && !OS_WASM;
        return available ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdToggleCropPreview) {
        return ctx.isPdf && ctx.hasManualCrop ? CommandVisibility::Show
                                              : MapForSurface(CommandVisibility::Disable, surface);
    }
    if ((cmdId >= CmdAddPdfBookmark && cmdId <= CmdMovePdfBookmarkDown) || cmdId == CmdIndentPdfBookmark ||
        cmdId == CmdOutdentPdfBookmark || cmdId == CmdDeleteSelectedPdfBookmarks || cmdId == CmdDeleteAllPdfBookmarks) {
        return cmdId == CmdAddPdfBookmark && ctx.isPdf && HasPermission(Perm::DiskAccess) ? CommandVisibility::Show
                                                                                          : CommandVisibility::Hide;
    }
    if (cmdId == CmdBatchCropPages || cmdId == CmdCropCurrentPage || cmdId == CmdLockSelectionRatio) {
        if (!ctx.isPdf) {
            return CommandVisibility::Hide;
        }
        bool can = ctx.hasSelection && !ctx.hasTextSelection;
        return can ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }

    if ((cmdId == CmdSaveAnnotations) || (cmdId == CmdSaveAnnotationsNewFile) || (cmdId == CmdDiscardChanges)) {
        return ctx.hasUnsavedAnnotations ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }

    if (cmdId == CmdShowAnnotations) {
        return ctx.hideAnnotations ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdHideAnnotations) {
        return ctx.hideAnnotations ? MapForSurface(CommandVisibility::Disable, surface) : CommandVisibility::Show;
    }

    if (cmdId == CmdCreateAnnotImageFromClipboard && !ctx.clipboardReadAsync &&
        (!ctx.clipboardHasImage || !ctx.clipboardHasImage(ctx.win))) {
        return MapForSurface(CommandVisibility::Disable, surface);
    }

    if (cmdId == CmdApplyRedactions) {
        // the toolbar button is for marks made in this session: marks that came
        // with the file only surface as their page gets loaded, so the button
        // would pop up out of nowhere (e.g. when an annotation is selected).
        // The menu and the palette still offer to apply those
        bool marks = (surface == CommandSurface::Toolbar) ? ctx.hasUserRedactMarks : ctx.hasRedactMarks;
        if (marks) {
            return CommandVisibility::Show;
        }
        // the annotation toolbar omits a greyed button; the menu keeps the
        // item disabled, like Save / Discard with nothing to write
        if (surface == CommandSurface::Toolbar || surface == CommandSurface::Palette) {
            return CommandVisibility::Hide;
        }
        return CommandVisibility::Disable;
    }

    // orig's MenuUpdatePrintItem also relabels the row "&Print... (denied)"
    if (!ctx.allowsPrinting && cmdId == CmdPrint) {
        return MapForSurface(CommandVisibility::Disable, surface);
    }

    if (!ctx.cursorOnLinkTarget && cmdId == CmdCopyLinkTarget) {
        return CommandVisibility::Hide;
    }
    if (!ctx.cursorOnComment && (cmdId == CmdCopyComment || cmdId == CmdShowAnnotationText)) {
        return CommandVisibility::Hide;
    }
    // highlights the text selection and comments it, or comments the
    // annotation under the cursor (the selected one from the palette)
    if (cmdId == CmdAddComment) {
        Annotation* annot = ctx.annotationUnderCursor ? ctx.annotationUnderCursor : ctx.selectedAnnotation;
        bool canComment = AnnotationIsLive(annot) && annot->type != AnnotationType::Widget;
        if (!ctx.hasTextSelection && !canComment) {
            return CommandVisibility::Hide;
        }
    }
    if (!ctx.cursorOnImage && cmdId == CmdCopyImage) {
        return CommandVisibility::Hide;
    }
    if (cmdId == CmdPrintSelection) {
        bool isRect = ctx.hasSelection && !ctx.hasTextSelection;
        if (!isRect) {
            return CommandVisibility::Hide;
        }
        return ctx.allowsPrinting ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdCopySelectionAsImage || cmdId == CmdSaveSelectionAsImage) {
        bool isRect = ctx.hasSelection && !ctx.hasTextSelection;
        return isRect ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdCopyTextFromScannedRegion) {
        return !OS_WASM && ctx.isFixedPage && ctx.hasDrawnRectSelection ? CommandVisibility::Show
                                                                        : CommandVisibility::Hide;
    }
    if (cmdId == CmdToggleAutoOcr || cmdId == CmdRecognizeTextOnPage || cmdId == CmdRedoPageOcr ||
        cmdId == CmdRecognizeTextRange || cmdId == CmdSearchScannedPages) {
        bool supported = ctx.isPdf || ctx.isImageCollection;
        return !OS_WASM && supported && ctx.isFixedPage ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdChooseOcrLanguage) {
        return !OS_WASM && ctx.isFixedPage ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdCancelPageOcr) {
        return ctx.pageOcrRunning ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdShowOcrResults) {
        return ctx.hasOcrReport ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdShowScannedRegionText) {
        return ctx.hasScannedRegionText ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdSearchGoogleLens) {
        bool can = ctx.isFixedPage && ctx.hasSelection;
        return can ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }
    if (cmdId == CmdSearchGoogleLensPage) {
        if (surface == CommandSurface::Palette) {
            return ctx.isFixedPage ? CommandVisibility::Show : CommandVisibility::Hide;
        }
        return ctx.isCursorOnPage ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdSearchGoogleLensImage) {
        bool onImage = ctx.cursorOnImage || ctx.engineKind == kindEngineImage;
        return onImage ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (groupCmdId == CmdToggleBookmarks || groupCmdId == CmdToggleTableOfContents) {
        return ctx.hasSidebarToc ? CommandVisibility::Show : MapForSurface(CommandVisibility::Disable, surface);
    }
    if (groupCmdId == CmdToggleSidebar) {
        return (ctx.hasSidebarToc || ctx.isFixedPage) ? CommandVisibility::Show
                                                      : MapForSurface(CommandVisibility::Disable, surface);
    }

    if (cmdId == CmdToggleReadAloud || cmdId == CmdReadAloudFromTopPage || cmdId == CmdReadAloudSelection ||
        cmdId == CmdReadAloudFromCursorPosition || cmdId == CmdPauseReadAloud || cmdId == CmdContinueReadAloud) {
        if (!ctx.ttsAvailable) {
            return CommandVisibility::Hide;
        }
        if (imageWithoutText) {
            return CommandVisibility::Hide;
        }
    }
    if (cmdId == CmdPauseReadAloud) {
        return ctx.isSpeaking ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdContinueReadAloud) {
        return (ctx.canContinueReadAloud && !ctx.isSpeaking) ? CommandVisibility::Show : CommandVisibility::Hide;
    }
    if (cmdId == CmdReadAloudSelection) {
        return ctx.hasSelection ? CommandVisibility::Show : CommandVisibility::Hide;
    }

    if (cmdId == CmdToggleAutomaticallyScroll || cmdId == CmdAutomaticallyScrollFaster ||
        cmdId == CmdAutomaticallyScrollSlower) {
        if (!ctx.isFixedPage) {
            return CommandVisibility::Hide;
        }
        if (cmdId != CmdToggleAutomaticallyScroll && !ctx.autoScrollOn) {
            return CommandVisibility::Hide;
        }
    }
    if (cmdId == CmdToggleParagraphFocus || cmdId == CmdToggleReadingBar || cmdId == CmdToggleReadingBarInvert) {
        if (!ctx.isFixedPage) {
            return CommandVisibility::Hide;
        }
        if (cmdId == CmdToggleReadingBarInvert && !ctx.readingBarOn) {
            return CommandVisibility::Hide;
        }
    }

    if (cmdId == CmdMeasure) {
#if defined(SUMATRA_NG) && OS_WASM
        // ng: the Measure window needs a window of its own, which wasm has not
        return CommandVisibility::Hide;
#else
        if (!ctx.isFixedPage) {
            return CommandVisibility::Hide;
        }
#endif
    }

    return MapForSurface(CommandVisibility::Show, surface);
}

void GetCommandIdState(AppCommandCtx* ctx, int cmdId, bool* removeOut, bool* disableOut) {
    AppCommandCtx empty;
    CommandVisibility v = GetCommandVisibility(cmdId, ctx ? *ctx : empty, CommandSurface::Menu);
    *removeOut = CommandShouldRemove(v);
    *disableOut = CommandShouldDisable(v);
}
