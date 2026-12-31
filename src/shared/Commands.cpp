/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "ShortcutParse.h"
#include "Accelerators.h"
#include "AppSettings.h"
#include "Commands.h"
#include "Translations.h"

void MaybeDelayedWarningNotification(Str msg);

// @gen-start cmd-c
// clang-format off
const CommandInfo gCommands[] = {
    {CmdOpenFile, "CmdOpenFile\0", StrL("Open File...")},
    {CmdClose, "CmdClose\0", StrL("Close Document")},
    {CmdCloseCurrentDocument, "CmdCloseCurrentDocument\0", StrL("Close Current Document")},
    {CmdCloseOtherTabs, "CmdCloseOtherTabs\0", StrL("Close Other Tabs")},
    {CmdCloseTabsToTheRight, "CmdCloseTabsToTheRight\0", StrL("Close Tabs to the Right")},
    {CmdCloseTabsToTheLeft, "CmdCloseTabsToTheLeft\0", StrL("Close Tabs to the Left")},
    {CmdCloseAllTabs, "CmdCloseAllTabs\0", StrL("Close All Tabs")},
    {CmdSaveAs, "CmdSaveAs\0", StrL("Save File As...")},
    {CmdPrint, "CmdPrint\0", StrL("Print Document...")},
    {CmdShowInFolder, "CmdShowInFolder\0", StrL("Show File in Folder...")},
    {CmdRenameFile, "CmdRenameFile\0", StrL("Rename File...")},
    {CmdDeleteFile, "CmdDeleteFile\0", StrL("Delete File")},
    {CmdExit, "CmdExit\0", StrL("Exit Application")},
    {CmdReloadDocument, "CmdReloadDocument\0", StrL("Reload Document")},
    {CmdCreateShortcutToFile, "CmdCreateShortcutToFile\0", StrL("Create .lnk Shortcut")},
    {CmdSendByEmail, "CmdSendByEmail\0", StrL("Send Document by Email...")},
    {CmdProperties, "CmdProperties\0", StrL("Document Properties...")},
    {CmdSinglePageView, "CmdSinglePageView\0", StrL("Single Page View")},
    {CmdFacingView, "CmdFacingView\0", StrL("Facing View")},
    {CmdBookView, "CmdBookView\0", StrL("Book View")},
    {CmdToggleContinuousView, "CmdToggleContinuousView\0", StrL("Toggle Continuous View")},
    {CmdToggleMangaMode, "CmdToggleMangaMode\0", StrL("Toggle Manga Mode")},
    {CmdRotateLeft, "CmdRotateLeft\0", StrL("Rotate Left")},
    {CmdRotateRight, "CmdRotateRight\0", StrL("Rotate Right")},
    {CmdToggleBookmarks, "CmdToggleBookmarks\0", StrL("Toggle Bookmarks")},
    {CmdToggleTableOfContents, "CmdToggleTableOfContents\0", StrL("Toggle Table of Contents")},
    {CmdToggleFullscreen, "CmdToggleFullscreen\0", StrL("Toggle Fullscreen")},
    {CmdPresentationWhiteBackground, "CmdPresentationWhiteBackground\0", StrL("Presentation White Background")},
    {CmdPresentationBlackBackground, "CmdPresentationBlackBackground\0", StrL("Presentation Black Background")},
    {CmdTogglePresentationMode, "CmdTogglePresentationMode\0", StrL("View: Presentation Mode")},
    {CmdToggleToolbar, "CmdToggleToolbar\0", StrL("Toggle Toolbar")},
    {CmdChangeScrollbar, "CmdChangeScrollbar\0", StrL("Change Scrollbar...")},
    {CmdToggleMenuBar, "CmdToggleMenuBar\0", StrL("Toggle Menu Bar")},
    {CmdCopySelection, "CmdCopySelection\0", StrL("Copy Selection")},
    {CmdTranslateSelectionWithGoogle, "CmdTranslateSelectionWithGoogle\0", StrL("Translate Selection with Google")},
    {CmdTranslateSelectionWithDeepL, "CmdTranslateSelectionWithDeepL\0", StrL("Translate Selection with DeepL")},
    {CmdSearchSelectionWithGoogle, "CmdSearchSelectionWithGoogle\0", StrL("Search Selection with Google")},
    {CmdSearchSelectionWithBing, "CmdSearchSelectionWithBing\0", StrL("Search Selection with Bing")},
    {CmdSearchSelectionWithWikipedia, "CmdSearchSelectionWithWikipedia\0", StrL("Search Selection with Wikipedia")},
    {CmdSearchSelectionWithGoogleScholar, "CmdSearchSelectionWithGoogleScholar\0", StrL("Search Selection with Google Scholar")},
    {CmdSelectAll, "CmdSelectAll\0", StrL("Select All")},
    {CmdNewWindow, "CmdNewWindow\0", StrL("New Window")},
    {CmdDuplicateInNewWindow, "CmdDuplicateInNewWindow\0", StrL("Open Current Document in New Window")},
    {CmdDuplicateInNewTab, "CmdDuplicateInNewTab\0", StrL("Open Current Document in New Tab")},
    {CmdCopyImage, "CmdCopyImage\0", StrL("Copy Image")},
    {CmdCopyLinkTarget, "CmdCopyLinkTarget\0", StrL("Copy Link Target")},
    {CmdCopyComment, "CmdCopyComment\0", StrL("Copy Comment")},
    {CmdCopyFilePath, "CmdCopyFilePath\0", StrL("Copy File Path")},
    {CmdScrollUp, "CmdScrollUp\0", StrL("Scroll Up")},
    {CmdScrollDown, "CmdScrollDown\0", StrL("Scroll Down")},
    {CmdScrollLeft, "CmdScrollLeft\0", StrL("Scroll Left")},
    {CmdScrollRight, "CmdScrollRight\0", StrL("Scroll Right")},
    {CmdScrollLeftPage, "CmdScrollLeftPage\0", StrL("Scroll Left by Page")},
    {CmdScrollRightPage, "CmdScrollRightPage\0", StrL("Scroll Right by Page")},
    {CmdScrollUpPage, "CmdScrollUpPage\0", StrL("Scroll Up by Page")},
    {CmdScrollDownPage, "CmdScrollDownPage\0", StrL("Scroll Down by Page")},
    {CmdScrollDownHalfPage, "CmdScrollDownHalfPage\0", StrL("Scroll Down by Half Page")},
    {CmdScrollUpHalfPage, "CmdScrollUpHalfPage\0", StrL("Scroll Up by Half Page")},
    {CmdGoToNextPage, "CmdGoToNextPage\0", StrL("Next Page")},
    {CmdGoToPrevPage, "CmdGoToPrevPage\0", StrL("Previous Page")},
    {CmdGoToFirstPage, "CmdGoToFirstPage\0", StrL("First Page")},
    {CmdGoToLastPage, "CmdGoToLastPage\0", StrL("Last Page")},
    {CmdGoToPage, "CmdGoToPage\0", StrL("Go to Page...")},
    {CmdFindFirst, "CmdFindFirst\0", StrL("Find...")},
    {CmdFindNext, "CmdFindNext\0", StrL("Find Next")},
    {CmdFindPrev, "CmdFindPrev\0", StrL("Find Previous")},
    {CmdFindNextSel, "CmdFindNextSel\0", StrL("Find Next Selection")},
    {CmdFindPrevSel, "CmdFindPrevSel\0", StrL("Find Previous Selection")},
    {CmdFindToggleMatchCase, "CmdFindToggleMatchCase\0", StrL("Find: Toggle Match Case")},
    {CmdSaveAnnotations, "CmdSaveAnnotations\0", StrL("Save Annotations to Existing PDF")},
    {CmdSaveAnnotationsNewFile, "CmdSaveAnnotationsNewFile\0", StrL("Save Annotations to a New PDF...")},
    {CmdDiscardChanges, "CmdDiscardChanges\0", StrL("Discard Changes")},
    {CmdDeleteAnnotation, "CmdDeleteAnnotation\0", StrL("Delete Annotation")},
    {CmdZoomFitPage, "CmdZoomFitPage\0", StrL("Zoom: Fit Page")},
    {CmdZoomActualSize, "CmdZoomActualSize\0", StrL("Zoom: Actual Size")},
    {CmdZoomFitWidth, "CmdZoomFitWidth\0", StrL("Zoom: Fit Width")},
    {CmdZoomFitByOrientation, "CmdZoomFitByOrientation\0", StrL("Zoom: Fit Page or Width by Orientation")},
    {CmdZoom6400, "CmdZoom6400\0", StrL("Zoom: 6400%")},
    {CmdZoom3200, "CmdZoom3200\0", StrL("Zoom: 3200%")},
    {CmdZoom1600, "CmdZoom1600\0", StrL("Zoom: 1600%")},
    {CmdZoom800, "CmdZoom800\0", StrL("Zoom: 800%")},
    {CmdZoom400, "CmdZoom400\0", StrL("Zoom: 400%")},
    {CmdZoom200, "CmdZoom200\0", StrL("Zoom: 200%")},
    {CmdZoom150, "CmdZoom150\0", StrL("Zoom: 150%")},
    {CmdZoom125, "CmdZoom125\0", StrL("Zoom: 125%")},
    {CmdZoom100, "CmdZoom100\0", StrL("Zoom: 100%")},
    {CmdZoom50, "CmdZoom50\0", StrL("Zoom: 50%")},
    {CmdZoom25, "CmdZoom25\0", StrL("Zoom: 25%")},
    {CmdZoom12_5, "CmdZoom12_5\0", StrL("Zoom: 12.5%")},
    {CmdZoom8_33, "CmdZoom8_33\0", StrL("Zoom: 8.33%")},
    {CmdZoomFitContent, "CmdZoomFitContent\0", StrL("Zoom: Fit Content")},
    {CmdZoomShrinkToFit, "CmdZoomShrinkToFit\0", StrL("Zoom: Shrink to Fit")},
    {CmdZoomCustom, "CmdZoomCustom\0", StrL("Zoom: Custom...")},
    {CmdZoomIn, "CmdZoomIn\0", StrL("Zoom In")},
    {CmdZoomOut, "CmdZoomOut\0", StrL("Zoom Out")},
    {CmdZoomFitWidthAndContinuous, "CmdZoomFitWidthAndContinuous\0", StrL("Zoom: Fit Width and Continuous")},
    {CmdZoomFitPageAndSinglePage, "CmdZoomFitPageAndSinglePage\0", StrL("Zoom: Fit Page and Single Page")},
    {CmdContributeTranslation, "CmdContributeTranslation\0", StrL("Contribute Translation")},
    {CmdOpenWithExplorer, "CmdOpenWithExplorer\0", StrL("Open Directory in Explorer")},
    {CmdOpenWithDirectoryOpus, "CmdOpenWithDirectoryOpus\0", StrL("Open Directory in Directory Opus")},
    {CmdOpenWithTotalCommander, "CmdOpenWithTotalCommander\0", StrL("Open Directory in Total Commander")},
    {CmdOpenWithDoubleCommander, "CmdOpenWithDoubleCommander\0", StrL("Open Directory in Double Commander")},
    {CmdOpenWithAcrobat, "CmdOpenWithAcrobat\0", StrL("Open in Adobe Acrobat")},
    {CmdOpenWithFoxit, "CmdOpenWithFoxit\0", StrL("Open in Foxit Reader")},
    {CmdOpenWithFoxitPhantom, "CmdOpenWithFoxitPhantom\0", StrL("Open in Foxit PhantomPDF")},
    {CmdOpenWithPdfXchange, "CmdOpenWithPdfXchange\0", StrL("Open in PDF-XChange")},
    {CmdOpenWithXpsViewer, "CmdOpenWithXpsViewer\0", StrL("Open in Microsoft XPS Viewer")},
    {CmdOpenWithHtmlHelp, "CmdOpenWithHtmlHelp\0", StrL("Open in Microsoft HTML Help")},
    {CmdOpenWithPdfDjvuBookmarker, "CmdOpenWithPdfDjvuBookmarker\0", StrL("Open with Pdf&Djvu Bookmarker")},
    {CmdOpenSelectedDocument, "CmdOpenSelectedDocument\0", StrL("Open Selected Document")},
    {CmdPinSelectedDocument, "CmdPinSelectedDocument\0", StrL("Pin Selected Document")},
    {CmdForgetSelectedDocument, "CmdForgetSelectedDocument\0", StrL("Remove Selected Document from History")},
    {CmdExpandAll, "CmdExpandAll\0", StrL("Expand All")},
    {CmdCollapseAll, "CmdCollapseAll\0", StrL("Collapse All")},
    {CmdSaveEmbeddedFile, "CmdSaveEmbeddedFile\0", StrL("Save Embedded File...")},
    {CmdOpenEmbeddedPDF, "CmdOpenEmbeddedPDF\0", StrL("Open Embedded PDF")},
    {CmdSaveAttachment, "CmdSaveAttachment\0", StrL("Save Attachment...")},
    {CmdOpenAttachment, "CmdOpenAttachment\0", StrL("Open Attachment")},
    {CmdOptions, "CmdOptions\0", StrL("Settings...")},
    {CmdAdvancedSettings, "CmdAdvancedSettings\0", StrL("Advanced Settings...")},
    {CmdChangeLanguage, "CmdChangeLanguage\0", StrL("Change Language...")},
    {CmdCheckUpdate, "CmdCheckUpdate\0", StrL("Check for Updates")},
    {CmdInstallPrereleaseUpdate, "CmdInstallPrereleaseUpdate\0", StrL("Install Pre-Release Update")},
    {CmdTogglePdfPreviewLogging, "CmdTogglePdfPreviewLogging\0", StrL("Toggle PDF Preview Logging")},
    {CmdHelpOpenManual, "CmdHelpOpenManual\0", StrL("Help: Manual")},
    {CmdHelpOpenManualOnWebsite, "CmdHelpOpenManualOnWebsite\0", StrL("Help: Manual on Website")},
    {CmdHelpOpenKeyboardShortcuts, "CmdHelpOpenKeyboardShortcuts\0", StrL("Help: Keyboard Shortcuts")},
    {CmdToggleKeyboardHelp, "CmdToggleKeyboardHelp\0", StrL("Show Keyboard Shortcuts")},
    {CmdHelpVisitWebsite, "CmdHelpVisitWebsite\0", StrL("Help: SumatraPDF Website")},
    {CmdHelpAbout, "CmdHelpAbout\0", StrL("Help: About SumatraPDF...")},
    {CmdMoveFrameFocus, "CmdMoveFrameFocus\0", StrL("Move Frame Focus")},
    {CmdFavoriteAdd, "CmdFavoriteAdd\0", StrL("Add Favorite")},
    {CmdFavoriteDel, "CmdFavoriteDel\0", StrL("Delete Favorite")},
    {CmdFavoriteToggle, "CmdFavoriteToggle\0", StrL("Toggle Favorites")},
    {CmdToggleLinks, "CmdToggleLinks\0", StrL("Toggle Show Links")},
    {CmdToggleShowAnnotations, "CmdToggleShowAnnotations\0", StrL("Toggle Show Annotations")},
    {CmdShowAnnotations, "CmdShowAnnotations\0", StrL("Show Annotations")},
    {CmdHideAnnotations, "CmdHideAnnotations\0", StrL("Hide Annotations")},
    {CmdCreateAnnotText, "CmdCreateAnnotText\0", StrL("Create Text Annotation")},
    {CmdCreateAnnotLink, "CmdCreateAnnotLink\0", StrL("Create Link Annotation")},
    {CmdCreateAnnotFreeText, "CmdCreateAnnotFreeText\0", StrL("Create Free Text Annotation")},
    {CmdCreateAnnotLine, "CmdCreateAnnotLine\0", StrL("Create Line Annotation")},
    {CmdCreateAnnotSquare, "CmdCreateAnnotSquare\0", StrL("Create Square Annotation")},
    {CmdCreateAnnotCircle, "CmdCreateAnnotCircle\0", StrL("Create Circle Annotation")},
    {CmdCreateAnnotPolygon, "CmdCreateAnnotPolygon\0", StrL("Create Polygon Annotation")},
    {CmdCreateAnnotPolyLine, "CmdCreateAnnotPolyLine\0", StrL("Create Polyline Annotation")},
    {CmdCreateAnnotHighlight, "CmdCreateAnnotHighlight\0", StrL("Create Highlight Annotation")},
    {CmdCreateAnnotUnderline, "CmdCreateAnnotUnderline\0", StrL("Create Underline Annotation")},
    {CmdCreateAnnotSquiggly, "CmdCreateAnnotSquiggly\0", StrL("Create Squiggly Annotation")},
    {CmdCreateAnnotStrikeOut, "CmdCreateAnnotStrikeOut\0", StrL("Create Strike Out Annotation")},
    {CmdCreateAnnotRedact, "CmdCreateAnnotRedact\0", StrL("Create Redact Annotation")},
    {CmdCreateAnnotStamp, "CmdCreateAnnotStamp\0", StrL("Create Stamp Annotation")},
    {CmdCreateAnnotCaret, "CmdCreateAnnotCaret\0", StrL("Create Caret Annotation")},
    {CmdCreateAnnotInk, "CmdCreateAnnotInk\0", StrL("Create Ink Annotation")},
    {CmdCreateAnnotPopup, "CmdCreateAnnotPopup\0", StrL("Create Popup Annotation")},
    {CmdCreateAnnotFileAttachment, "CmdCreateAnnotFileAttachment\0", StrL("Create File Attachment Annotation")},
    {CmdInvertColors, "CmdInvertColors\0", StrL("Invert Colors")},
    {CmdTogglePageInfo, "CmdTogglePageInfo\0", StrL("Toggle Page Info")},
    {CmdToggleZoom, "CmdToggleZoom\0", StrL("Toggle Zoom")},
    {CmdNavigateBack, "CmdNavigateBack\0", StrL("Navigate Back")},
    {CmdNavigateForward, "CmdNavigateForward\0", StrL("Navigate Forward")},
    {CmdToggleCursorPosition, "CmdToggleCursorPosition\0", StrL("Toggle Cursor Position")},
    {CmdOpenNextFileInFolder, "CmdOpenNextFileInFolder\0", StrL("Open Next File in Folder")},
    {CmdOpenPrevFileInFolder, "CmdOpenPrevFileInFolder\0", StrL("Open Previous File in Folder")},
    {CmdCommandPalette, "CmdCommandPalette\0", StrL("Command Palette")},
    {CmdShowLog, "CmdShowLog\0", StrL("Show Logs")},
    {CmdShowErrors, "CmdShowErrors\0", StrL("Show Errors...")},
    {CmdClearHistory, "CmdClearHistory\0", StrL("Clear History")},
    {CmdReopenLastClosedFile, "CmdReopenLastClosedFile\0", StrL("Reopen Last Closed")},
    {CmdNextTab, "CmdNextTab\0", StrL("Next Tab")},
    {CmdPrevTab, "CmdPrevTab\0", StrL("Previous Tab")},
    {CmdNextTabSmart, "CmdNextTabSmart\0", StrL("Smart Next Tab")},
    {CmdPrevTabSmart, "CmdPrevTabSmart\0", StrL("Smart Previous Tab")},
    {CmdMoveTabLeft, "CmdMoveTabLeft\0", StrL("Move Tab Left")},
    {CmdMoveTabRight, "CmdMoveTabRight\0", StrL("Move Tab Right")},
    {CmdInvokeInverseSearch, "CmdInvokeInverseSearch\0", StrL("Invoke Inverse Search")},
    {CmdExec, "CmdExec\0", StrL("Execute a Program")},
    {CmdViewWithExternalViewer, "CmdViewWithExternalViewer\0", StrL("View with Custom External Viewer")},
    {CmdSelectionHandler, "CmdSelectionHandler\0", StrL("Launch a Browser or Run Command with Selection")},
    {CmdSetTheme, "CmdSetTheme\0", StrL("Set Theme")},
    {CmdToggleInverseSearch, "CmdToggleInverseSearch\0", StrL("Toggle Inverse Search")},
    {CmdDebugCorruptMemory, "CmdDebugCorruptMemory\0", StrL("Debug: Corrupt Memory")},
    {CmdDebugCrashMe, "CmdDebugCrashMe\0", StrL("Debug: Crash Me")},
    {CmdDebugShowNotif, "CmdDebugShowNotif\0", StrL("Debug: Show Notification")},
    {CmdDebugStartStressTest, "CmdDebugStartStressTest\0", StrL("Debug: Start Stress Test")},
    {CmdDebugTogglePredictiveRender, "CmdDebugTogglePredictiveRender\0", StrL("Debug: Toggle Predictive Rendering")},
    {CmdDebugToggleRtl, "CmdDebugToggleRtl\0", StrL("Debug: Toggle RTL")},
    {CmdListPrinters, "CmdListPrinters\0", StrL("List Printers...")},
    {CmdToggleWindowsPreviewer, "CmdToggleWindowsPreviewer\0", StrL("Toggle Windows Previewer")},
    {CmdToggleWindowsSearchFilter, "CmdToggleWindowsSearchFilter\0", StrL("Toggle Windows Search Filter")},
    {CmdScreenshot, "CmdScreenshot\0", StrL("Take Screenshot...")},
    {CmdCropImage, "CmdCropImage\0", StrL("Crop Image...")},
    {CmdResizeImage, "CmdResizeImage\0", StrL("Resize Image...")},
    {CmdSaveImage, "CmdSaveImage\0", StrL("Save Image...")},
    {CmdPasteClipboardImage, "CmdPasteClipboardImage\0", StrL("Paste Image from Clipboard")},
    {CmdTabGroupSave, "CmdTabGroupSave\0", StrL("Save Tab Group...")},
    {CmdTabGroupRestore, "CmdTabGroupRestore\0", StrL("Restore Tab Group...")},
    {CmdChangeBackgroundColor, "CmdChangeBackgroundColor\0", StrL("Change Background Color...")},
    {CmdChangeEbookSettings, "CmdChangeEbookSettings\0", StrL("Change eBook Settings...")},
    {CmdSetTabColor, "CmdSetTabColor\0", StrL("Change Tab Color...")},
    {CmdPdfCompress, "CmdPdfCompress\0", StrL("Compress PDF...")},
    {CmdPdfDecompress, "CmdPdfDecompress\0", StrL("Decompress PDF...")},
    {CmdPdfDeletePages, "CmdPdfDeletePages\0", StrL("Delete Pages from PDF...")},
    {CmdPdfExtractPages, "CmdPdfExtractPages\0", StrL("Extract Pages...")},
    {CmdPdfEncrypt, "CmdPdfEncrypt\0", StrL("Encrypt PDF...")},
    {CmdPdfDecrypt, "CmdPdfDecrypt\0", StrL("Decrypt PDF...")},
    {CmdPdfBake, "CmdPdfBake\0", StrL("Bake PDF File...")},
    {CmdPdfShowInfo, "CmdPdfShowInfo\0", StrL("Show PDF Info...")},
    {CmdDocumentExtractText, "CmdDocumentExtractText\0", StrL("Extract Text from Document...")},
    {CmdDocumentShowOutline, "CmdDocumentShowOutline\0", StrL("Show Document Bookmarks...")},
    {CmdSetScreenshotHotkey, "CmdSetScreenshotHotkey\0", StrL("Set Screenshot Hotkey...")},
    {CmdToggleReadAloud, "CmdToggleReadAloud\0", StrL("Toggle Read Aloud")},
    {CmdPauseReadAloud, "CmdPauseReadAloud\0", StrL("Pause Reading")},
    {CmdContinueReadAloud, "CmdContinueReadAloud\0", StrL("Continue Reading")},
    {CmdStopReadAloud, "CmdStopReadAloud\0", StrL("Stop Reading")},
    {CmdReadAloudFromTopPage, "CmdReadAloudFromTopPage\0", StrL("Start Reading from Top")},
    {CmdReadAloudSelection, "CmdReadAloudSelection\0", StrL("Start Reading Selection")},
    {CmdRemoveDeletedFilesFromHistory, "CmdRemoveDeletedFilesFromHistory\0", StrL("Remove Deleted Files from History")},
    {CmdNavigateTableOfContents, "CmdNavigateTableOfContents\0", StrL("Navigate Table of Contents")},
    {CmdDebugToggleRenderInfo, "CmdDebugToggleRenderInfo\0", StrL("Render Queue Info")},
    {CmdConvertImageToPdf, "CmdConvertImageToPdf\0", StrL("Convert Image to PDF...")},
    {CmdExpandToCurrentPage, "CmdExpandToCurrentPage\0", StrL("Expand TOC to Current Page")},
    {CmdStartAutoScroll, "CmdStartAutoScroll\0", StrL("Start Auto-Scroll")},
    {CmdAIChatWithClaudeCode, "CmdAIChatWithClaudeCode\0", StrL("Claude Chat...")},
    {CmdAIChatWithGrokBuild, "CmdAIChatWithGrokBuild\0", StrL("Grok Chat...")},
    {CmdAIChatWithOpenAICodex, "CmdAIChatWithOpenAICodex\0", StrL("Codex Chat...")},
    {CmdTranslateSelectionWithGrokBuild, "CmdTranslateSelectionWithGrokBuild\0", StrL("Translate Selection with Grok Build...")},
    {CmdTranslateSelectionWithClaudeCode, "CmdTranslateSelectionWithClaudeCode\0", StrL("Translate Selection with Claude Code...")},
    {CmdTranslateSelectionWithOpenAICodex, "CmdTranslateSelectionWithOpenAICodex\0", StrL("Translate Selection with OpenAI Codex...")},
    {CmdFindToggleMatchWholeWord, "CmdFindToggleMatchWholeWord\0", StrL("Find: Toggle Match Whole Word")},
    {CmdGoToNextFavorite, "CmdGoToNextFavorite\0", StrL("Go to Next Favorite")},
    {CmdGoToPrevFavorite, "CmdGoToPrevFavorite\0", StrL("Go to Previous Favorite")},
    {CmdCreateAnnotImageFromClipboard, "CmdCreateAnnotImageFromClipboard\0", StrL("Create Image Annotation from Clipboard")},
    {CmdSetInverseSearch, "CmdSetInverseSearch\0", StrL("Set Inverse Search Command Line...")},
    {CmdNavigateFavorites, "CmdNavigateFavorites\0", StrL("Navigate Favorites")},
    {CmdNavigateFilesInFolder, "CmdNavigateFilesInFolder\0", StrL("Navigate Files in Folder...")},
    {CmdDebugToggleCacheInfo, "CmdDebugToggleCacheInfo\0", StrL("Cache Info")},
    {CmdToggleEngineeringDrawingEnhance, "CmdToggleEngineeringDrawingEnhance\0", StrL("Toggle Engineering Drawing Enhancement")},
    {CmdSetDocumentColorsFollowTheme, "CmdSetDocumentColorsFollowTheme\0", StrL("Make Document Colors Follow Theme...")},
    {CmdTogglePreservePdfImages, "CmdTogglePreservePdfImages\0", StrL("Toggle Preserve PDF Image Colors in Dark Mode")},
    {CmdToggleLightDarkTheme, "CmdToggleLightDarkTheme\0", StrL("Toggle Light/Dark Theme")},
    {CmdChangeTheme, "CmdChangeTheme\0", StrL("Change Theme...")},
    {CmdTranslateSelection, "CmdTranslateSelection\0", StrL("Translate Selection...")},
    {CmdFavoriteShowInTab, "CmdFavoriteShowInTab\0", StrL("Show Favorites in Tab")},
    {CmdTocExpandToLevel1, "CmdTocExpandToLevel1\0", StrL("Bookmarks: Expand to Level 1")},
    {CmdTocExpandToLevel2, "CmdTocExpandToLevel2\0", StrL("Bookmarks: Expand to Level 2")},
    {CmdTocExpandToLevel3, "CmdTocExpandToLevel3\0", StrL("Bookmarks: Expand to Level 3")},
    {CmdTocCollapseSameLevel, "CmdTocCollapseSameLevel\0", StrL("Bookmarks: Collapse Same Level")},
    {CmdToggleFavoritesSort, "CmdToggleFavoritesSort\0", StrL("Sort Favorites by Name")},
    {CmdZoomFitHeight, "CmdZoomFitHeight\0", StrL("Zoom: Fit Height")},
    {CmdDeleteFileAndOpenNext, "CmdDeleteFileAndOpenNext\0", StrL("Delete File and Open Next")},
    {CmdShowGeneratedHTML, "CmdShowGeneratedHTML\0", StrL("Show Generated HTML")},
    {CmdDeleteCachedFiles, "CmdDeleteCachedFiles\0", StrL("Delete Cached Files")},
    {CmdToggleKeyboardLinkFollowing, "CmdToggleKeyboardLinkFollowing\0", StrL("Follow Link with Keyboard")},
    {CmdDebugToggleDpiOverride, "CmdDebugToggleDpiOverride\0", StrL("Debug: Toggle DPI Override")},
    {CmdToggleImages, "CmdToggleImages\0", StrL("Toggle Show Images")},
    {CmdSelectTextViaKeyboard, "CmdSelectTextViaKeyboard\0", StrL("Select Text with Keyboard")},
    {CmdOpenFileWithOSFilePicker, "CmdOpenFileWithOSFilePicker\0", StrL("Open File with Windows File Picker...")},
    {CmdToggleFilePicker, "CmdToggleFilePicker\0", StrL("SumatraPDF File Picker")},
    {CmdToggleBoolSetting, "CmdToggleBoolSetting\0", StrL("Toggle Boolean Setting")},
    {CmdFixDefaultApp, "CmdFixDefaultApp\0", StrL("Fix Default App for Extension")},
    {CmdAIChatWithAntiGravity, "CmdAIChatWithAntiGravity\0", StrL("Antigravity Chat...")},
    {CmdTranslateSelectionWithAntiGravity, "CmdTranslateSelectionWithAntiGravity\0", StrL("Translate Selection with Antigravity...")},
    {CmdConvertToPDF, "CmdConvertToPDF\0", StrL("Convert to PDF...")},
    {CmdDebugShowFitContentArea, "CmdDebugShowFitContentArea\0", StrL("Debug: Show Fit Content Area")},
    {CmdExtendSelectionCharLeft, "CmdExtendSelectionCharLeft\0", StrL("Extend Selection One Character Left")},
    {CmdExtendSelectionCharRight, "CmdExtendSelectionCharRight\0", StrL("Extend Selection One Character Right")},
    {CmdExtendSelectionWordLeft, "CmdExtendSelectionWordLeft\0", StrL("Extend Selection One Word Left")},
    {CmdExtendSelectionWordRight, "CmdExtendSelectionWordRight\0", StrL("Extend Selection One Word Right")},
    {CmdToggleLaserPointer, "CmdToggleLaserPointer\0", StrL("Toggle Laser Pointer")},
    {CmdZoomToSelection, "CmdZoomToSelection\0", StrL("Zoom: To Selection")},
    {CmdToggleHoverPreview, "CmdToggleHoverPreview\0", StrL("Toggle Citation Hover Preview")},
    {CmdToggleDisableLinks, "CmdToggleDisableLinks\0", StrL("Toggle Disable Links")},
    {CmdSignDocument, "CmdSignDocument\0", StrL("Sign Document...")},
    {CmdInsertImage, "CmdInsertImage\0", StrL("Insert Image...")},
    {CmdToggleHighlightFormFields, "CmdToggleHighlightFormFields\0", StrL("Toggle Highlight Form Fields")},
    {CmdTogglePageBoxes, "CmdTogglePageBoxes\0", StrL("Toggle Page Boxes")},
    {CmdConvertPdfToImages, "CmdConvertPdfToImages\0", StrL("Convert to Images...")},
    {CmdToggleUniformPageWidth, "CmdToggleUniformPageWidth\0", StrL("Toggle Uniform Page Width")},
    {CmdToggleTransparencyGrid, "CmdToggleTransparencyGrid\0", StrL("Toggle Transparency Grid")},
    {CmdTogglePageGrid, "CmdTogglePageGrid\0", StrL("Toggle Page Grid")},
    {CmdConfigurePageGrid, "CmdConfigurePageGrid\0", StrL("Configure Page Grid...")},
    {CmdToggleEditPDF, "CmdToggleEditPDF\0", StrL("Toggle Edit PDF")},
    {CmdApplyRedactions, "CmdApplyRedactions\0", StrL("Apply Redactions")},
    {CmdUndo, "CmdUndo\0", StrL("Undo")},
    {CmdRedo, "CmdRedo\0", StrL("Redo")},
    {CmdCutAnnotation, "CmdCutAnnotation\0", StrL("Cut Annotation")},
    {CmdCopyAnnotation, "CmdCopyAnnotation\0", StrL("Copy Annotation")},
    {CmdPasteAnnotation, "CmdPasteAnnotation\0", StrL("Paste Annotation")},
    {CmdSearchGoogleLens, "CmdSearchGoogleLens\0", StrL("Search with Google Lens")},
    {CmdNavigateThumbnail, "CmdNavigateThumbnail\0", StrL("Navigate Thumbnails")},
    {CmdShowAnnotationText, "CmdShowAnnotationText\0", StrL("Show Comment")},
    {CmdAnnotationHighlightBrush, "CmdAnnotationHighlightBrush\0", StrL("Highlighter")},
    {CmdFindAnnotation, "CmdFindAnnotation\0", StrL("Find Annotation")},
    {CmdOpenFileNoHistory, "CmdOpenFileNoHistory\0", StrL("Open File Without History...")},
    {CmdCopySelectionAsImage, "CmdCopySelectionAsImage\0", StrL("Copy Selection as Image")},
    {CmdSearchGoogleLensPage, "CmdSearchGoogleLensPage\0", StrL("Search Page with Google Lens")},
    {CmdSearchGoogleLensImage, "CmdSearchGoogleLensImage\0", StrL("Search Image with Google Lens")},
    {CmdSaveSelectionAsImage, "CmdSaveSelectionAsImage\0", StrL("Save as Image...")},
    {CmdToggleTrimEmptyMargins, "CmdToggleTrimEmptyMargins\0", StrL("Toggle Trim Empty Margins")},
    {CmdCopyLocationToClipboard, "CmdCopyLocationToClipboard\0", StrL("Copy Location to Clipboard")},
    {CmdToggleAutomaticallyScroll, "CmdToggleAutomaticallyScroll\0", StrL("Automatically Scroll")},
    {CmdAutomaticallyScrollFaster, "CmdAutomaticallyScrollFaster\0", StrL("Automatically Scroll Faster")},
    {CmdAutomaticallyScrollSlower, "CmdAutomaticallyScrollSlower\0", StrL("Automatically Scroll Slower")},
    {CmdToggleReadingBar, "CmdToggleReadingBar\0", StrL("Reading Bar")},
    {CmdToggleReadingBarInvert, "CmdToggleReadingBarInvert\0", StrL("Reading Bar Invert")},
    {CmdGoToHomePage, "CmdGoToHomePage\0", StrL("Go to Home Page")},
    {CmdToggleFreePan, "CmdToggleFreePan\0", StrL("Toggle Free Pan")},
    {CmdNone, "CmdNone\0", StrL("Do Nothing")},
    {CmdFileHistory, "CmdFileHistory\0", StrL("Open Recent File")},
    {CmdFavorite, "CmdFavorite\0", StrL("Go to Favorite")},
    {CmdReadAloudFromCursorPosition, "CmdReadAloudFromCursorPosition\0", StrL("Start Reading from Cursor Position")},
    {CmdToggleGrayscale, "CmdToggleGrayscale\0", StrL("Toggle Grayscale")},
    {CmdPrintSelection, "CmdPrintSelection\0", StrL("Print Selection...")},
    {CmdAutoGenerateTOC, "CmdAutoGenerateTOC\0", StrL("Generate Table of Contents")},
    {CmdOpenSettingsFile, "CmdOpenSettingsFile\0", StrL("Open Advanced Settings File...")},
    {CmdOpenFileWithSumatraFilePicker, "CmdOpenFileWithSumatraFilePicker\0", StrL("Open File with SumatraPDF File Picker...")},
    {CmdSelectCurrentPage, "CmdSelectCurrentPage\0", StrL("Select Current Page")},
    {CmdZoomFitVisible, "CmdZoomFitVisible\0", StrL("Zoom: Fit Visible")},
    {CmdSignWithImage, "CmdSignWithImage\0", StrL("Sign with Image")},
    {CmdInsertTextSnippet, "CmdInsertTextSnippet\0", StrL("Insert Text Snippet")},
    {CmdToggleThumbnails, "CmdToggleThumbnails\0", StrL("Toggle Thumbnails")},
    {CmdMergePDF, "CmdMergePDF\0", StrL("Merge PDF...")},
    {CmdToggleAutoRotateWidePages, "CmdToggleAutoRotateWidePages\0", StrL("Toggle Auto-Rotate Wide Pages")},
    {CmdNavigateTabs, "CmdNavigateTabs\0", StrL("Navigate Tabs")},
    {CmdNavigateHistory, "CmdNavigateHistory\0", StrL("Navigate History")},
    {CmdQuickEditSettings, "CmdQuickEditSettings\0", StrL("Quick Edit Settings")},
    {CmdConfigureRestrictedUse, "CmdConfigureRestrictedUse\0", StrL("Configure Restricted Use...")},
    {CmdRunPDFScript, "CmdRunPDFScript\0", StrL("Run PDF Script...")},
    {CmdToggleCaption, "CmdToggleCaption\0", StrL("Toggle Caption")},
    {CmdAdjustBrightness, "CmdAdjustBrightness\0", StrL("Adjust Brightness...")},
    {CmdAdjustContrast, "CmdAdjustContrast\0", StrL("Adjust Contrast...")},
    {CmdToggleSidebarAutoHide, "CmdToggleSidebarAutoHide\0", StrL("Toggle Sidebar Auto-Hide")},
    {CmdDebugShowCrashMiniDumps, "CmdDebugShowCrashMiniDumps\0", StrL("Debug: Show Crash Minidumps")},
    {CmdCopyTemporaryFileToNonTemporary, "CmdCopyTemporaryFileToNonTemporary\0", StrL("Copy Temporary File to Permanent Folder")},
    {CmdConvertEpubToPdf, "CmdConvertEpubToPdf\0", StrL("Convert EPUB to PDF...")},
    {CmdConvertCajToPDF, "CmdConvertCajToPDF\0", StrL("Convert CAJ to PDF...")},
    {CmdFindHistory, "CmdFindHistory\0", StrL("Find History")},
    {CmdSumatraPDFWeb, "CmdSumatraPDFWeb\0", StrL("SumatraPDF Web...")},
    {CmdDebugSaveSettings, "CmdDebugSaveSettings\0", StrL("Debug: Save Settings")},
    {CmdNewTab, "CmdNewTab\0", StrL("New Tab")},
    {CmdShowSignatures, "CmdShowSignatures\0", StrL("Show Signatures")},
    {CmdOpenFromURL, "CmdOpenFromURL\0", StrL("Open from URL...")},
    {CmdGoToPrevChapter, "CmdGoToPrevChapter\0", StrL("Previous Chapter")},
    {CmdGoToNextChapter, "CmdGoToNextChapter\0", StrL("Next Chapter")},
    {CmdToggleLayers, "CmdToggleLayers\0", StrL("Toggle Layers")},
    {CmdToggleFacingStepOne, "CmdToggleFacingStepOne\0", StrL("Toggle Facing: Step One Page")},
    {CmdCountWords, "CmdCountWords\0", StrL("Count Words")},
    {CmdMinimizeWindow, "CmdMinimizeWindow\0", StrL("Minimize Window")},
    {CmdShowSelectedText, "CmdShowSelectedText\0", StrL("Show Selected Text")},
    {CmdToggleMirror, "CmdToggleMirror\0", StrL("Mirror Pages")},
    {CmdTrimPagesToSelection, "CmdTrimPagesToSelection\0", StrL("Trim Pages to Selection")},
    {CmdShowWholePages, "CmdShowWholePages\0", StrL("Show Whole Pages")},
    {CmdMeasure, "CmdMeasure\0", StrL("Measure")},
    {CmdReplaceImage, "CmdReplaceImage\0", StrL("Replace Image...")},
    {CmdEditImageExternally, "CmdEditImageExternally\0", StrL("Edit Image in Another App")},
    {CmdToggleReadColumns, "CmdToggleReadColumns\0", StrL("Read Columns")},
    {CmdToggleColumnsWholePage, "CmdToggleColumnsWholePage\0", StrL("Read Columns: Show Whole Page")},
    {CmdDebugShowDownloadedFonts, "CmdDebugShowDownloadedFonts\0", StrL("Debug: Show Downloaded Fonts")},
    {CmdTocExpandChapter, "CmdTocExpandChapter\0", StrL("Bookmarks: Expand Chapter")},
    {CmdTocCollapseChapter, "CmdTocCollapseChapter\0", StrL("Bookmarks: Collapse Chapter")},
    {CmdEditFavorites, "CmdEditFavorites\0", StrL("Edit Favorites...")},
    {CmdCloseMissingTabs, "CmdCloseMissingTabs\0", StrL("Close Tabs of Missing Files")},
    {CmdViewAsHex, "CmdViewAsHex\0", StrL("View as Hex")},
    {CmdAIChatWithCustomAPI, "CmdAIChatWithCustomAPI\0", StrL("Custom AI Chat...")},
    {CmdSaveTrimmedPagesAs, "CmdSaveTrimmedPagesAs\0", StrL("Save Trimmed Pages As...")},
    {CmdCaretUp, "CmdCaretUp\0", StrL("Move Caret Up")},
    {CmdCaretDown, "CmdCaretDown\0", StrL("Move Caret Down")},
    {CmdCaretLeft, "CmdCaretLeft\0", StrL("Move Caret Left")},
    {CmdCaretRight, "CmdCaretRight\0", StrL("Move Caret Right")},
    {CmdCaretWordLeft, "CmdCaretWordLeft\0", StrL("Move Caret One Word Left")},
    {CmdCaretWordRight, "CmdCaretWordRight\0", StrL("Move Caret One Word Right")},
    {CmdCaretLineStart, "CmdCaretLineStart\0", StrL("Move Caret to Line Start")},
    {CmdCaretLineEnd, "CmdCaretLineEnd\0", StrL("Move Caret to Line End")},
    {CmdCaretPageUp, "CmdCaretPageUp\0", StrL("Move Caret Page Up")},
    {CmdCaretPageDown, "CmdCaretPageDown\0", StrL("Move Caret Page Down")},
    {CmdCaretDocStart, "CmdCaretDocStart\0", StrL("Move Caret to Document Start")},
    {CmdCaretDocEnd, "CmdCaretDocEnd\0", StrL("Move Caret to Document End")},
    {CmdEditAnnotationText, "CmdEditAnnotationText\0", StrL("Edit Annotation Text")},
    {CmdStripGroupNew, "CmdStripGroupNew\0", StrL("Add Tab to New Group")},
    {CmdStripGroupAddTab, "CmdStripGroupAddTab\0", StrL("Add Tab to Group")},
    {CmdStripGroupRemoveTab, "CmdStripGroupRemoveTab\0", StrL("Remove Tab from Group")},
    {CmdStripGroupToggle, "CmdStripGroupToggle\0", StrL("Collapse / Expand Group")},
    {CmdStripGroupRename, "CmdStripGroupRename\0", StrL("Rename Group...")},
    {CmdStripGroupColor, "CmdStripGroupColor\0", StrL("Change Group Color")},
    {CmdStripGroupUngroup, "CmdStripGroupUngroup\0", StrL("Ungroup Tabs")},
    {CmdStripGroupClose, "CmdStripGroupClose\0", StrL("Close Group")},
    {CmdToggleLineWeights, "CmdToggleLineWeights\0", StrL("Show Line Weights")},
    {CmdToggleTextSelecting, "CmdToggleTextSelecting\0", StrL("Start / Stop Selecting Text")},
    {CmdPdfWatermark, "CmdPdfWatermark\0", StrL("Add Watermark to PDF...")},
    {CmdPdfAddPageNumbers, "CmdPdfAddPageNumbers\0", StrL("Add Page Numbers to PDF...")},
    {CmdCloseWindow, "CmdCloseWindow\0", StrL("Close Window")},
    {CmdUploadToServer, "CmdUploadToServer\0", StrL("Upload to Server")},
    {CmdDeleteFromServer, "CmdDeleteFromServer\0", StrL("Delete from Server")},
    {CmdExportMarkdown, "CmdExportMarkdown\0", StrL("Export as Markdown...")},
    {CmdImagesToPdf, "CmdImagesToPdf\0", StrL("Make PDF from Images...")},
    {CmdExportAnnotations, "CmdExportAnnotations\0", StrL("Export Annotations...")},
    {CmdLocateFile, "CmdLocateFile\0", StrL("Locate File...")},
    {CmdBatchCropPages, "CmdBatchCropPages\0", StrL("Crop Pages to Selection...")},
    {CmdCropCurrentPage, "CmdCropCurrentPage\0", StrL("Crop This Page to Selection")},
    {CmdLockSelectionRatio, "CmdLockSelectionRatio\0", StrL("Lock Selection Aspect Ratio")},
    {CmdAddPdfBookmark, "CmdAddPdfBookmark\0", StrL("Add PDF Bookmark...")},
    {CmdAddPdfBookmarkChild, "CmdAddPdfBookmarkChild\0", StrL("Add Child Bookmark...")},
    {CmdRenamePdfBookmark, "CmdRenamePdfBookmark\0", StrL("Rename Bookmark...")},
    {CmdDeletePdfBookmark, "CmdDeletePdfBookmark\0", StrL("Delete Bookmark")},
    {CmdSetPdfBookmarkPage, "CmdSetPdfBookmarkPage\0", StrL("Set Bookmark to Current Page")},
    {CmdMovePdfBookmarkUp, "CmdMovePdfBookmarkUp\0", StrL("Move Bookmark Up")},
    {CmdMovePdfBookmarkDown, "CmdMovePdfBookmarkDown\0", StrL("Move Bookmark Down")},
    {CmdToggleCropPreview, "CmdToggleCropPreview\0", StrL("Preview Crops")},
    {CmdAdjustPdfPages, "CmdAdjustPdfPages\0", StrL("Adjust PDF Pages...")},
    {CmdSaveSearchablePdf, "CmdSaveSearchablePdf\0", StrL("Save as Searchable PDF...")},
    {CmdCopyTextFromScannedRegion, "CmdCopyTextFromScannedRegion\0", StrL("Copy Text from Scanned Region")},
    {CmdRecognizeTextOnPage, "CmdRecognizeTextOnPage\0", StrL("Recognize Text on This Page")},
    {CmdRecognizeTextRange, "CmdRecognizeTextRange\0", StrL("Recognize Text on Pages...")},
    {CmdSearchScannedPages, "CmdSearchScannedPages\0", StrL("Search Scanned Pages")},
    {CmdCancelPageOcr, "CmdCancelPageOcr\0", StrL("Cancel Page OCR")},
    {CmdChooseOcrLanguage, "CmdChooseOcrLanguage\0", StrL("Choose OCR Language...")},
    {CmdRedoPageOcr, "CmdRedoPageOcr\0", StrL("Redo OCR on This Page")},
    {CmdShowOcrResults, "CmdShowOcrResults\0", StrL("View OCR Results...")},
    {CmdOcrLanguageSetup, "CmdOcrLanguageSetup\0", StrL("OCR Language Setup...")},
    {CmdChooseOcrEngine, "CmdChooseOcrEngine\0", StrL("Choose OCR Engine...")},
    {CmdToggleAutoOcr, "CmdToggleAutoOcr\0", StrL("Auto OCR")},
    {CmdToggleSidebar, "CmdToggleSidebar\0", StrL("Toggle Sidebar")},
    {CmdReportBug, "CmdReportBug\0", StrL("Report Bug")},
    {CmdRequestFeature, "CmdRequestFeature\0", StrL("Request Feature")},
    {CmdInstallPortable, "CmdInstallPortable\0", StrL("Install...")},
    {CmdFileAssociations, "CmdFileAssociations\0", StrL("File Associations...")},
    {CmdShowScannedRegionText, "CmdShowScannedRegionText\0", StrL("View Recognized Region Text")},
    {CmdInkEraser, "CmdInkEraser\0", StrL("Ink Eraser")},
    {CmdInsertBlankPage, "CmdInsertBlankPage\0", StrL("Insert Blank Page")},
    {CmdRotatePdfPageLeft, "CmdRotatePdfPageLeft\0", StrL("Rotate Page Left in PDF")},
    {CmdRotatePdfPageRight, "CmdRotatePdfPageRight\0", StrL("Rotate Page Right in PDF")},
    {CmdInsertPdfPages, "CmdInsertPdfPages\0", StrL("Insert Pages from PDF...")},
    {CmdIndentPdfBookmark, "CmdIndentPdfBookmark\0", StrL("Indent Bookmark")},
    {CmdOutdentPdfBookmark, "CmdOutdentPdfBookmark\0", StrL("Outdent Bookmark")},
    {CmdCustomizeToolbar, "CmdCustomizeToolbar\0", StrL("Customize Toolbar...")},
    {CmdInsertTextStamp, "CmdInsertTextStamp\0", StrL("Insert Text Stamp")},
    {CmdManageStamps, "CmdManageStamps\0", StrL("Manage Stamps...")},
    {CmdAddComment, "CmdAddComment\0", StrL("Add Comment...")},
    {CmdToggleAIChat, "CmdToggleAIChat\0", StrL("Toggle AI Chat")},
    {CmdTranslateSelectionTooltip, "CmdTranslateSelectionTooltip\0", StrL("Translate Selection in Tooltip")},
    {CmdSetMouseMode, "CmdSetMouseMode\0", StrL("Next Mouse Mode")},
    {CmdSetToolbarMode, "CmdSetToolbarMode\0", StrL("Set Toolbar Mode")},
    {CmdOpenSelectedDocumentNewCopy, "CmdOpenSelectedDocumentNewCopy\0", StrL("Open Another Copy")},
    {CmdToggleNightLight, "CmdToggleNightLight\0", StrL("Toggle Night Light")},
    {CmdToggleTrimTopBottom, "CmdToggleTrimTopBottom\0", StrL("Toggle Trim Top and Bottom")},
    {CmdToggleTrimHeadersFooters, "CmdToggleTrimHeadersFooters\0", StrL("Toggle Trim Headers and Footers")},
    {CmdTrimHeadersFootersDialog, "CmdTrimHeadersFootersDialog\0", StrL("Trim Headers and Footers...")},
    {CmdToggleEditContent, "CmdToggleEditContent\0", StrL("Edit Page Content")},
    {CmdNavigateAnnotations, "CmdNavigateAnnotations\0", StrL("Navigate Annotations")},
    {CmdDefaultEsc, "CmdDefaultEsc\0", StrL("Default Esc Action")},
    {CmdSetColumns, "CmdSetColumns\0", StrL("Set Columns")},
    {CmdToggleAutomaticColumns, "CmdToggleAutomaticColumns\0", StrL("Automatic Columns")},
    {CmdConfigureView, "CmdConfigureView\0", StrL("Configure View...")},
    {CmdGoToNextAnnotation, "CmdGoToNextAnnotation\0", StrL("Next Annotation")},
    {CmdGoToPrevAnnotation, "CmdGoToPrevAnnotation\0", StrL("Previous Annotation")},
    {CmdPdfRemovePermissions, "CmdPdfRemovePermissions\0", StrL("Remove PDF Permissions...")},
    {CmdConfigureEnforcedSettings, "CmdConfigureEnforcedSettings\0", StrL("Configure Enforced Settings...")},
    {CmdDeleteSelectedPdfBookmarks, "CmdDeleteSelectedPdfBookmarks\0", StrL("Delete Selected Bookmarks...")},
    {CmdDeleteAllPdfBookmarks, "CmdDeleteAllPdfBookmarks\0", StrL("Delete All Bookmarks...")},
    {CmdPdfNup, "CmdPdfNup\0", StrL("Multiple PDF Pages per Sheet...")},
    {CmdPdfBooklet, "CmdPdfBooklet\0", StrL("Create PDF Booklet...")},
    {CmdPdfResizePages, "CmdPdfResizePages\0", StrL("Resize PDF Pages...")},
    {CmdPdfAddMargins, "CmdPdfAddMargins\0", StrL("Add PDF Margins...")},
    {CmdPdfReplacePages, "CmdPdfReplacePages\0", StrL("Replace Pages from PDF...")},
    {CmdExportWord, "CmdExportWord\0", StrL("Export to Word...")},
    {CmdExportExcel, "CmdExportExcel\0", StrL("Export to Excel...")},
    {CmdToggleReadMode, "CmdToggleReadMode\0", StrL("Read Mode")},
    {CmdFindInFiles, "CmdFindInFiles\0", StrL("Find in Files...")},
    {CmdToggleSplitView, "CmdToggleSplitView\0", StrL("Split View Side by Side")},
    {CmdToggleStackedSplit, "CmdToggleStackedSplit\0", StrL("Split View Top and Bottom")},
    {CmdSplitWithNextTab, "CmdSplitWithNextTab\0", StrL("Split with Next Tab")},
    {CmdSwitchSplitPane, "CmdSwitchSplitPane\0", StrL("Switch Split Pane")},
    {CmdCloseSplitView, "CmdCloseSplitView\0", StrL("Close Split View")},
    {CmdComparePdfs, "CmdComparePdfs\0", StrL("Compare PDFs")},
    {CmdCompareWithFile, "CmdCompareWithFile\0", StrL("Compare with PDF...")},
    {CmdNextPdfChange, "CmdNextPdfChange\0", StrL("Next Change")},
    {CmdPrevPdfChange, "CmdPrevPdfChange\0", StrL("Previous Change")},
    {CmdRevisionOverlay, "CmdRevisionOverlay\0", StrL("Revision Overlay")},
    {CmdIncreaseOverlayOpacity, "CmdIncreaseOverlayOpacity\0", StrL("Increase Overlay Opacity")},
    {CmdDecreaseOverlayOpacity, "CmdDecreaseOverlayOpacity\0", StrL("Decrease Overlay Opacity")},
    {CmdAlignOverlay, "CmdAlignOverlay\0", StrL("Align Revisions")},
    {CmdResetOverlay, "CmdResetOverlay\0", StrL("Reset Alignment")},
    {CmdSaveOverlay, "CmdSaveOverlay\0", StrL("Save Overlay as PDF...")},
    {CmdCloseComparison, "CmdCloseComparison\0", StrL("Close Comparison")},
    {CmdExportJson, "CmdExportJson\0", StrL("Export as Structured JSON...")},
    {CmdPdfEditPageLabels, "CmdPdfEditPageLabels\0", StrL("Edit Page Labels...")},
    {CmdToggleVerticalTabs, "CmdToggleVerticalTabs\0", StrL("Toggle Vertical Tabs")},
    {CmdFindReplace, "CmdFindReplace\0", StrL("Find and Replace...")},
    {CmdFindRedact, "CmdFindRedact\0", StrL("Find and Redact...")},
    {CmdPdfInterleave, "CmdPdfInterleave\0", StrL("Interleave Pages...")},
    {CmdSaveAnnotationPreset, "CmdSaveAnnotationPreset\0", StrL("Save Annotation Preset...")},
    {CmdUseAnnotationPreset, "CmdUseAnnotationPreset\0", StrL("Use Annotation Preset...")},
    {CmdReviewAnnotations, "CmdReviewAnnotations\0", StrL("Review Annotations...")},
    {CmdAllTools, "CmdAllTools\0", StrL("All Tools...")},
    {CmdIncreaseLineWeight, "CmdIncreaseLineWeight\0", StrL("Increase Line Weight")},
    {CmdDecreaseLineWeight, "CmdDecreaseLineWeight\0", StrL("Decrease Line Weight")},
    {CmdFindToggleWildcards, "CmdFindToggleWildcards\0", StrL("Find: Toggle Wildcards")},
    {CmdInkHighlighter, "CmdInkHighlighter\0", StrL("Freehand Highlighter")},
    {CmdToggleInkHighlight, "CmdToggleInkHighlight\0", StrL("Toggle Ink Highlight")},
    {CmdFindSidebar, "CmdFindSidebar\0", StrL("Dock Find to Sidebar")},
    {CmdPdfHeadersFooters, "CmdPdfHeadersFooters\0", StrL("Add Headers and Footers...")},
    {CmdPdfPoster, "CmdPdfPoster\0", StrL("Poster Printing...")},
    {CmdStartSlideshow, "CmdStartSlideshow\0", StrL("Start Slideshow...")},
    {CmdTabOverview, "CmdTabOverview\0", StrL("Open Tabs Overview")},
    {CmdRenameTab, "CmdRenameTab\0", StrL("Rename Tab...")},
    {CmdToggleParagraphFocus, "CmdToggleParagraphFocus\0", StrL("Paragraph Focus")},
    {CmdExportMarkdownArchive, "CmdExportMarkdownArchive\0", StrL("Export as Markdown Archive...")},
    {CmdReadModeOriginal, "CmdReadModeOriginal\0", StrL("Read Mode Original")},
    {CmdReadModeTranslated, "CmdReadModeTranslated\0", StrL("Translate Read Mode")},
    {CmdReadModeBilingual, "CmdReadModeBilingual\0", StrL("Bilingual Read Mode")},
    {CmdReadModeSentenceLines, "CmdReadModeSentenceLines\0", StrL("One Sentence per Line")},
};
const int gCommandsCount = dimofi(gCommands);

const CommandInfo gCommandAltDescs[] = {
    {CmdNavigateFilesInFolder, "CmdNavigateFilesInFolder\0", StrL("Browse Files In Folder...")},
    {CmdAdvancedSettings, "CmdAdvancedSettings\0", StrL("Advanced Options...")},
    {CmdRecognizeTextOnPage, "CmdRecognizeTextOnPage\0", StrL("OCR This Page")},
    {CmdPdfNup, "CmdPdfNup\0", StrL("N-up...")},
    {CmdExportWord, "CmdExportWord\0", StrL("Export DOCX...")},
    {CmdExportExcel, "CmdExportExcel\0", StrL("Export Tables to XLSX...")},
    {CmdToggleReadMode, "CmdToggleReadMode\0", StrL("Reflow PDF Text")},
    {CmdFindInFiles, "CmdFindInFiles\0", StrL("Search Folder or Open Tabs...")},
};
const int gCommandAltDescsCount = dimofi(gCommandAltDescs);
// clang-format on
// @gen-end cmd-c

struct ArgSpec {
    int cmdId;
    Str name;
    CommandArg::Type type;
};

// arguments for the same command should follow each other
// first argument is default and can be specified without a name
static const ArgSpec argSpecs[] = {
    {CmdSelectionHandler, kCmdArgURL, CommandArg::Type::String}, // default
    {CmdSelectionHandler, kCmdArgExe, CommandArg::Type::String},
    {CmdSelectionHandler, kCmdArgMethod, CommandArg::Type::String},
    {CmdSelectionHandler, kCmdArgBody, CommandArg::Type::String},
    {CmdSelectionHandler, kCmdArgContentType, CommandArg::Type::String},
    {CmdSelectionHandler, kCmdArgHeaders, CommandArg::Type::String},
    {CmdSelectionHandler, kCmdArgSelectToolbar, CommandArg::Type::String},
    {CmdSelectionHandler, kCmdArgToolbarText, CommandArg::Type::String},
    {CmdSelectionHandler, kCmdArgToolbarSvgIcon, CommandArg::Type::String},

    {CmdExec, kCmdArgExe, CommandArg::Type::String}, // default
    {CmdExec, kCmdArgFilter, CommandArg::Type::String},

    // and all CmdCreateAnnot* commands
    {CmdCreateAnnotText, kCmdArgColor, CommandArg::Type::Color}, // default
    {CmdCreateAnnotText, kCmdArgBgColor, CommandArg::Type::Color},
    {CmdCreateAnnotText, kCmdArgOpacity, CommandArg::Type::Int},
    {CmdCreateAnnotText, kCmdArgOpenEdit, CommandArg::Type::Bool},
    {CmdCreateAnnotText, kCmdArgCopyToClipboard, CommandArg::Type::Bool},
    {CmdCreateAnnotText, kCmdArgSetContent, CommandArg::Type::Bool},
    {CmdCreateAnnotText, kCmdArgTextSize, CommandArg::Type::Int},
    {CmdCreateAnnotText, kCmdArgBorderWidth, CommandArg::Type::Int},
    {CmdCreateAnnotText, kCmdArgAlignment, CommandArg::Type::String},
    {CmdCreateAnnotText, kCmdArgInteriorColor, CommandArg::Type::Color},
    {CmdCreateAnnotText, kCmdArgFocusEdit, CommandArg::Type::Bool},
    {CmdCreateAnnotText, kCmdArgFocusList, CommandArg::Type::Bool},

    // and CmdScrollDown, CmdScrollLeft, CmdScrollRight, CmdGoToNextPage, CmdGoToPrevPage
    {CmdScrollUp, kCmdArgN, CommandArg::Type::Int}, // default

    {CmdSetTheme, kCmdArgTheme, CommandArg::Type::String}, // default

    {CmdZoomCustom, kCmdArgLevel, CommandArg::Type::String}, // default

    {CmdCommandPalette, kCmdArgMode, CommandArg::Type::String}, // default

    // off, smart, legacy or toggle; without it the dialog opens
    {CmdSetDocumentColorsFollowTheme, kCmdArgMode, CommandArg::Type::String}, // default

    // show, overlay or hide; without it goes to the next mode, like CmdToggleToolbar
    {CmdSetToolbarMode, kCmdArgMode, CommandArg::Type::String}, // default

    // pages side by side: 1 single page, 2 facing, 3..kMaxPageColumns fixed
    // columns, e.g. [CmdSetColumns 4]
    {CmdSetColumns, kCmdArgN, CommandArg::Type::Int}, // default

    {CmdStartSlideshow, StrL("seconds"), CommandArg::Type::Int}, // default
    {CmdStartSlideshow, StrL("reverse"), CommandArg::Type::Bool},
    {CmdStartSlideshow, StrL("repeat"), CommandArg::Type::Bool},
    {CmdStartSlideshow, StrL("corner"), CommandArg::Type::Int},

    {CmdSignDocument, kCmdArgCertify, CommandArg::Type::Bool},

    // toggle commands accept an optional bool to force a state (issue #5067),
    // e.g. [CmdToggleFullscreen on] / [CmdToggleToolbar state=off].
    // From toggleCommands in cmd/gen-commands.ts
    // clang-format off
// @gen-start cmd-toggle-args
    {CmdToggleContinuousView, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleMangaMode, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleBookmarks, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleTableOfContents, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleFullscreen, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdTogglePresentationMode, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleToolbar, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleMenuBar, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdTogglePdfPreviewLogging, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleKeyboardHelp, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleLinks, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleShowAnnotations, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdTogglePageInfo, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleInverseSearch, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleWindowsPreviewer, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleWindowsSearchFilter, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleReadAloud, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleEngineeringDrawingEnhance, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdTogglePreservePdfImages, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleFavoritesSort, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleKeyboardLinkFollowing, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleImages, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleFilePicker, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleLaserPointer, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleHoverPreview, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleDisableLinks, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleHighlightFormFields, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdTogglePageBoxes, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleUniformPageWidth, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleTransparencyGrid, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdTogglePageGrid, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleEditPDF, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleTrimEmptyMargins, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleAutomaticallyScroll, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleReadingBar, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleReadingBarInvert, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleFreePan, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleGrayscale, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleThumbnails, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleAutoRotateWidePages, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleCaption, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleSidebarAutoHide, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleLayers, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleFacingStepOne, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleMirror, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleReadColumns, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleColumnsWholePage, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleLineWeights, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleTextSelecting, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleCropPreview, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleAutoOcr, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleSidebar, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleAIChat, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleNightLight, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleTrimTopBottom, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleTrimHeadersFooters, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleEditContent, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleAutomaticColumns, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleReadMode, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleSplitView, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleStackedSplit, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleVerticalTabs, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleInkHighlight, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdToggleParagraphFocus, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdFavoriteToggle, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdFindToggleMatchCase, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdFindToggleMatchWholeWord, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdFindToggleWildcards, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdInvertColors, kCmdArgState, CommandArg::Type::Bool}, // default
    {CmdSelectTextViaKeyboard, kCmdArgState, CommandArg::Type::Bool}, // default
// @gen-end cmd-toggle-args
    // clang-format on

    // default string is the setting name, e.g. [CmdToggleBoolSetting Fullscreen.ShowMenubar]
    {CmdToggleBoolSetting, kCmdArgName, CommandArg::Type::String}, // default
    {CmdToggleBoolSetting, kCmdArgState, CommandArg::Type::Bool},

    // extension including leading dot, e.g. [CmdFixDefaultApp .pdf]
    {CmdFixDefaultApp, kCmdArgExt, CommandArg::Type::String}, // default

    // a recent file in the File menu, e.g. [CmdFileHistory C:\dir\file.pdf]
    {CmdFileHistory, kCmdArgFilePath, CommandArg::Type::String}, // default

    // a favorite in the Favorites menu, e.g. [CmdFavorite C:\dir\file.pdf page=3]
    {CmdFavorite, kCmdArgFilePath, CommandArg::Type::String}, // default
    {CmdFavorite, kCmdArgPage, CommandArg::Type::String},

    // the PDF whose pages go after the current page; without it, asks for one,
    // e.g. [CmdInsertPdfPages C:\dir\cover.pdf]
    {CmdInsertPdfPages, kCmdArgFilePath, CommandArg::Type::String}, // default

    // 1-based position of the group in the tab strip, e.g. [CmdStripGroupAddTab 2]
    {CmdStripGroupAddTab, kCmdArgN, CommandArg::Type::Int}, // default
    // without a color it moves to the next one, e.g. [CmdStripGroupColor #1a73e8]
    {CmdStripGroupColor, kCmdArgColor, CommandArg::Type::Color}, // default

    {CmdCopyTextFromScannedRegion, kCmdArgOcrLanguage, CommandArg::Type::String}, // default
    {CmdRecognizeTextOnPage, kCmdArgOcrLanguage, CommandArg::Type::String},       // default
    {CmdRecognizeTextRange, kCmdArgOcrPages, CommandArg::Type::String},           // default
    {CmdRecognizeTextRange, kCmdArgOcrLanguage, CommandArg::Type::String},
    {CmdRedoPageOcr, kCmdArgOcrPages, CommandArg::Type::String}, // default
    {CmdRedoPageOcr, kCmdArgOcrLanguage, CommandArg::Type::String},
    {CmdOcrLanguageSetup, kCmdArgOcrLanguage, CommandArg::Type::String}, // default

    {CmdNone, StrL(""), CommandArg::Type::None}, // sentinel
};

CustomCommand* gFirstCustomCommand = nullptr;

// cmdName is "CmdOpenFile" etc.
// returns -1 if not found
int GetCommandIdByName(Str cmdName) {
    for (const CommandInfo& cmd : gCommands) {
        if (SeqStrIndexIS(cmd.name, cmdName) == 0) {
            return cmd.id;
        }
    }
    // backwards compatibility for old names
    if (str::EqI(cmdName, StrL("CmdFindMatch"))) {
        return CmdFindToggleMatchCase;
    }
    if (str::EqI(cmdName, StrL("CmdTogglePdfAnnotationsToolbar"))) {
        return CmdToggleEditPDF;
    }
    if (str::EqI(cmdName, StrL("CmdReadAloud"))) {
        return CmdToggleReadAloud;
    }
    if (str::EqI(cmdName, StrL("CmdAdvancedOptions"))) {
        return CmdAdvancedSettings;
    }
    return -1;
}

static int FindCommandIndex(int commandId) {
    for (int i = 0; i < gCommandsCount; i++) {
        if (gCommands[i].id == commandId) {
            return i;
        }
    }
    return -1;
}

Str GetCommandName(int commandId) {
    int idx = FindCommandIndex(commandId);
    return idx < 0 ? Str{} : Str(gCommands[idx].name);
}

// the tooltip of a link in a notification or a tip: a command link
// ("CmdInstallPreReleaseUpdate", "CmdFixDefaultApp .pdf") says what the command
// does, as the command palette does, not its name; a url shows the url.
// Empty when a command has no description.
TempStr LinkTooltipTemp(Str target) {
    if (!str::StartsWith(target, StrL("Cmd"))) {
        return str::DupTemp(target);
    }
    int n = str::IndexOfChar(target, ' ');
    Str name = n < 0 ? target : Str(target.s, n);
    int cmdId = GetCommandIdByName(name);
    Str desc = cmdId > 0 ? GetCommandDescription(cmdId) : Str{};
    if (len(desc) == 0) {
        return {};
    }
    return str::DupTemp(trans::GetTranslation(desc));
}

Str GetCommandDescription(int commandId) {
#if OS_WASM
    // the folder is the stored documents (/uploads); same names as MenuDefs.cpp
    switch (commandId) {
        case CmdOpenNextFileInFolder:
            return StrL("Open Next Document");
        case CmdOpenPrevFileInFolder:
            return StrL("Open Previous Document");
        case CmdNavigateFilesInFolder:
            return StrL("Browse Documents...");
    }
#endif
    int idx = FindCommandIndex(commandId);
    return idx < 0 ? Str{} : gCommands[idx].description;
}

// Pack the struct and its owned, NUL-terminated strings into one allocation.
template <typename T, size_t N>
static T* AllocCommandData(Str (&strings)[N]) {
    int cb = sizeofi(T);
    for (Str s : strings) {
        cb += std::max(len(s), 0) + 1;
    }
    auto* res = (T*)calloc(1, (size_t)cb);
    if (!res) {
        return nullptr;
    }

    char* dst = (char*)(res + 1);
    for (Str& s : strings) {
        int n = std::max(len(s), 0);
        if (n > 0 && s.s) {
            memcpy(dst, s.s, (size_t)n);
        }
        s = Str(dst, n);
        dst += n + 1;
    }
    return res;
}

CommandArg* AllocCommandArg(Str name, Str strVal) {
    Str strings[] = {name, strVal};
    auto* arg = AllocCommandData<CommandArg>(strings);
    if (arg) {
        arg->name = strings[0];
        arg->strVal = strings[1];
    }
    return arg;
}

void InsertArg(CommandArg** firstPtr, CommandArg* arg) {
    // for ease of use by callers, we shift null check here
    if (!arg) {
        return;
    }
    ListInsertFront(firstPtr, arg);
}

void FreeCommandArgs(CommandArg* first) {
    while (first) {
        CommandArg* next = first->next;
        free(first);
        first = next;
    }
}

static int gNextCustomCommandId = (int)CmdFirstCustom;

// WM_COMMAND treats ids from 0xF000 up as system commands (SC_*), and ids
// travel as 16 bits (LOWORD(wp))
constexpr int kCustomCommandIdLimit = 0xF000;

static bool IsCustomCommandIdUsed(int id) {
    for (auto* cmd = gFirstCustomCommand; cmd; cmd = cmd->next) {
        if (cmd->id == id) {
            return true;
        }
    }
    return false;
}

// Ids only grow (each settings reload and history entry takes new ones) so
// live menus never see an id reused for another command. Once the range is
// used up, take the lowest id no live command has.
static int NewCustomCommandId() {
    if (gNextCustomCommandId < kCustomCommandIdLimit) {
        return gNextCustomCommandId++;
    }
    for (int id = (int)CmdFirstCustom; id < kCustomCommandIdLimit; id++) {
        if (!IsCustomCommandIdUsed(id)) {
            return id;
        }
    }
    ReportIf(true);
    return kCustomCommandIdLimit - 1;
}

CustomCommand* AllocCustomCommand(Str definition, Str name, Str key) {
    Str strings[] = {definition, name, key};
    auto* cmd = AllocCommandData<CustomCommand>(strings);
    if (cmd) {
        cmd->definition = strings[0];
        cmd->name = strings[1];
        cmd->key = strings[2];
    }
    return cmd;
}

void FreeCustomCommand(CustomCommand* cmd) {
    if (!cmd) {
        return;
    }
    FreeCommandArgs(cmd->firstArg);
    str::Free(cmd->nameOwned);
    free(cmd);
}

void SetCustomCommandName(CustomCommand* cmd, Str name) {
    str::ReplaceWithCopy(&cmd->nameOwned, name);
    cmd->name = cmd->nameOwned;
}

// Empty / whitespace name or key becomes empty. Invalid shortcut keys are
// rejected with a warning and stored as empty (same as SetCommandNameAndShortcut).
static void NormalizeCommandNameAndKey(Str definition, Str* name, Str* key) {
    if (str::IsEmptyOrWhiteSpace(*name)) {
        *name = {};
    }
    if (str::IsEmptyOrWhiteSpace(*key)) {
        *key = {};
        return;
    }
    if (!IsValidShortcutString(*key)) {
        logf("CreateCustomCommand: '%s' is not a valid shortcut for '%s'\n", *key, definition);
        MaybeDelayedWarningNotification(fmt("'%s' is not a valid shortcut for '%s'", *key, definition));
        *key = {};
    }
}

CustomCommand* CreateCustomCommand(Str definition, int origCmdId, CommandArg* args, Str name, Str key) {
    // if no args we retain original command id
    // only when we have unique args we have to create a new command id
    int id = origCmdId;
    if (args != nullptr) {
        id = NewCustomCommandId();
    }
    NormalizeCommandNameAndKey(definition, &name, &key);
    auto* cmd = AllocCustomCommand(definition, name, key);
    cmd->id = id;
    cmd->origId = origCmdId;
    cmd->firstArg = args;
    cmd->next = gFirstCustomCommand;
    gFirstCustomCommand = cmd;
    return cmd;
}

static CommandArg* CopyCommandArgs(CommandArg* first) {
    CommandArg* res = nullptr;
    CommandArg** tail = &res;
    for (CommandArg* curr = first; curr; curr = curr->next) {
        auto* arg = AllocCommandArg(curr->name, curr->strVal);
        arg->type = curr->type;
        arg->boolVal = curr->boolVal;
        arg->intVal = curr->intVal;
        arg->floatVal = curr->floatVal;
        arg->colorVal = curr->colorVal;
        *tail = arg;
        tail = &arg->next;
    }
    return res;
}

// Each settings entry needs its own toolbar ID, name and shortcut.
// Copy arguments so entries can be freed independently.
CustomCommand* CloneCustomCommand(CustomCommand* cmd, Str name, Str key) {
    auto* args = CopyCommandArgs(cmd->firstArg);
    auto* res = CreateCustomCommand(cmd->definition, cmd->origId, args, name, key);
    // Argumentless clones still need distinct toolbar IDs.
    if (!args) {
        res->id = NewCustomCommandId();
    }
    return res;
}

CustomCommand* FindCustomCommand(int cmdId) {
    for (auto* cmd = gFirstCustomCommand; cmd; cmd = cmd->next) {
        if (cmd->id == cmdId) {
            return cmd;
        }
    }
    return nullptr;
}

// custom ids must stay below 0xF000 (system commands) once the range is used up
bool Commands_UnitTestIdLimit() {
    CustomCommand* savedFirst = gFirstCustomCommand;
    int savedNext = gNextCustomCommandId;
    gFirstCustomCommand = nullptr;
    gNextCustomCommandId = kCustomCommandIdLimit - 2;

    auto make = [] {
        return CreateCustomCommand(StrL("CmdZoomCustom 50"), CmdZoomCustom, AllocCommandArg({}, StrL("50")), {}, {});
    };
    CustomCommand* a = make();
    CustomCommand* b = make();
    // range used up: the lowest free id is reused, never one at the limit
    CustomCommand* c = make();
    bool ok = a->id == kCustomCommandIdLimit - 2 && b->id == kCustomCommandIdLimit - 1;
    ok = ok && c->id == (int)CmdFirstCustom;
    CustomCommand* d = make();
    ok = ok && d->id == (int)CmdFirstCustom + 1;

    FreeCustomCommands();
    gFirstCustomCommand = savedFirst;
    gNextCustomCommandId = savedNext;
    return ok;
}

void FreeCustomCommands() {
    while (gFirstCustomCommand) {
        auto* cmd = gFirstCustomCommand;
        gFirstCustomCommand = cmd->next;
        FreeCustomCommand(cmd);
    }
}

void GetCommandsWithOrigId(Vec<CustomCommand*>& commands, int origId) {
    for (auto* cmd = gFirstCustomCommand; cmd; cmd = cmd->next) {
        if (cmd->origId == origId) {
            VecAppend(commands, cmd);
        }
    }
    // reverse so that they are returned in the order they were inserted
    VecReverse(commands);
}

static CommandArg* NewArg(CommandArg::Type type, Str name) {
    auto* res = AllocCommandArg(name, {});
    res->type = type;
    return res;
}

CommandArg* NewStringArg(Str name, Str val) {
    auto* res = AllocCommandArg(name, val);
    res->type = CommandArg::Type::String;
    return res;
}

CommandArg* NewFloatArg(Str name, float val) {
    auto* res = NewArg(CommandArg::Type::Float, name);
    res->floatVal = val;
    return res;
}

static CommandArg* ParseArgOfType(Str argName, CommandArg::Type type, Str val) {
    if (type == CommandArg::Type::Color) {
        ParsedColor col;
        ParseColor(col, val);
        if (!col.parsedOk) {
            // invalid value, skip it
            logf("parseArgOfType: invalid color value '%s'\n", val);
            return nullptr;
        }
        auto* arg = NewArg(type, argName);
        arg->colorVal = col;
        return arg;
    }

    if (type == CommandArg::Type::Int) {
        auto* arg = NewArg(type, argName);
        arg->intVal = ParseInt(val);
        return arg;
    }

    if (type == CommandArg::Type::String) {
        return NewStringArg(argName, val);
    }

    ReportIf(true);
    return nullptr;
}

static int ParseBool(Str s);

static CommandArg* TryParseDefaultArg(int defaultArgIdx, Str* argsInOut) {
    // first is default value
    Str rest = *argsInOut;
    str::TrimChar(rest, ' ');
    Str argName = argSpecs[defaultArgIdx].name;
    CommandArg::Type type = argSpecs[defaultArgIdx].type;
    Str val = rest;
    Str after;
    // A positional string consumes the rest, including spaces.
    if (type != CommandArg::Type::String) {
        str::CutChar(rest, ' ', &val, &after);
    }
    str::TrimChar(after, ' ');
    *argsInOut = after;

    if (type == CommandArg::Type::Bool) {
        // a default (positional) bool, e.g. [CmdToggleFullscreen on] (issue #5067)
        auto* arg = NewArg(type, argName);
        arg->boolVal = ParseBool(val) != 0; // 1 -> true, 0 -> false, -1 (unrecognized) -> true
        return arg;
    }
    return ParseArgOfType(argName, type, val);
}

// 1  : true
// 0  : false
// -1 : not a known boolean string
// returns 1 for a true value, 0 for a false value, -1 if not a recognized bool
static int ParseBool(Str s) {
    if (str::EqI(s, StrL("1")) || str::EqI(s, StrL("true")) || str::EqI(s, StrL("yes")) || str::EqI(s, StrL("on"))) {
        return 1;
    }
    if (str::EqI(s, StrL("0")) || str::EqI(s, StrL("false")) || str::EqI(s, StrL("no")) || str::EqI(s, StrL("off"))) {
        return 0;
    }
    return -1;
}

// parse:
//   <name> <value>
//   <name>: <value>
//   <name>=<value>
// for booleans only <name> works as well and represents true
static CommandArg* TryParseNamedArg(int firstArgIdx, Str* argsInOut) {
    Str valStart;
    Str argName;
    CommandArg::Type type = CommandArg::Type::None;
    Str rest = *argsInOut;
    int cmdId = argSpecs[firstArgIdx].cmdId;
    for (int i = firstArgIdx;; i++) {
        if (argSpecs[i].cmdId != cmdId) {
            // not a known argument for this command
            return nullptr;
        }
        argName = argSpecs[i].name;
        if (!str::TrimPrefixI(rest, argName)) {
            continue;
        }
        type = argSpecs[i].type;
        break;
    }
    if (len(rest) == 0 || rest.s[0] == ' ') {
        valStart = rest;
        str::TrimChar(valStart, ' ');
        if (type == CommandArg::Type::Bool) {
            *argsInOut = len(rest) == 0 ? Str{} : valStart;
            auto* arg = NewArg(type, argName);
            arg->boolVal = true;
            return arg;
        }
    } else if (rest.len >= 2 && rest.s[0] == ':' && rest.s[1] == ' ') {
        valStart = Str(rest.s + 1, rest.len - 1);
        str::TrimChar(valStart, ' ');
    } else if (rest.s[0] == '=') {
        valStart = Str(rest.s + 1, rest.len - 1);
    }
    if (len(valStart) == 0) {
        // <args> doesn't start with any of the available commands for this command
        return nullptr;
    }
    Str val = valStart;
    Str afterVal;
    str::CutChar(valStart, ' ', &val, &afterVal);
    if (type == CommandArg::Type::Bool) {
        auto bv = ParseBool(val);
        if (bv < 0) {
            return nullptr;
        }
        *argsInOut = afterVal;
        auto* arg = NewArg(type, argName);
        arg->boolVal = (bv == 1);
        return arg;
    }

    *argsInOut = afterVal;
    return ParseArgOfType(argName, type, val);
}

// create custom command as defined in Shortcuts section in advanced settings
// or DDE commands
// return null if unkown command
CustomCommand* CreateCommandFromDefinition(Str definition) {
    // Ignore empty Shortcuts entries, including stray "[ ]" blocks.
    if (str::IsEmptyOrWhiteSpace(definition)) {
        return nullptr;
    }

    // the same command can be sent via DDE many times
    // we don't want to create duplicate CustomCommand
    for (auto* cmd = gFirstCustomCommand; cmd; cmd = cmd->next) {
        if (str::Eq(definition, cmd->definition)) {
            return cmd;
        }
    }

    Str cmd = definition;
    str::TrimChar(cmd, ' ');
    Str currArg;
    str::CutChar(cmd, ' ', &cmd, &currArg);
    str::TrimChar(currArg, ' ');
    int cmdId = GetCommandIdByName(cmd);
    if (cmdId < 0) {
        MaybeDelayedWarningNotification(
            fmt("Error parsing Shortcuts in advanced settings. Unknown cmd name '%s'\n", definition));
        return nullptr;
    }
    if (len(currArg) == 0) {
        return CreateCustomCommand(definition, cmdId, nullptr);
    }

    // Annotation and navigation commands share argument specifications.
    int argCmdId = cmdId;
    if (cmdId >= CmdCreateAnnotFirst && cmdId <= CmdCreateAnnotLast) {
        argCmdId = CmdCreateAnnotText;
    } else if (cmdId == CmdAddComment) {
        // its highlight takes the CmdCreateAnnot* arguments: [CmdAddComment #00ff00]
        argCmdId = CmdCreateAnnotText;
    } else if (cmdId == CmdScrollUp || cmdId == CmdScrollDown || cmdId == CmdScrollLeft || cmdId == CmdScrollRight ||
               cmdId == CmdGoToNextPage || cmdId == CmdGoToPrevPage) {
        argCmdId = CmdScrollUp;
    }

    int firstArgIdx = 0;
    for (;; firstArgIdx++) {
        int id = argSpecs[firstArgIdx].cmdId;
        if (id == CmdNone) {
            MaybeDelayedWarningNotification(
                fmt("Error parsing Shortcuts: cmd '%s' doesn't accept arguments\n", definition));
            return CreateCustomCommand(definition, cmdId, nullptr);
        }
        if (id == argCmdId) {
            break;
        }
    }

    currArg = str::DupTemp(currArg);

    CommandArg* firstArg = nullptr;
    while (currArg) {
        CommandArg* arg = TryParseNamedArg(firstArgIdx, &currArg);
        if (!arg) {
            arg = TryParseDefaultArg(firstArgIdx, &currArg);
        }
        InsertArg(&firstArg, arg);
    }
    if (!firstArg) {
        MaybeDelayedWarningNotification(
            fmt("Error parsing Shortcuts: failed to parse arguments for '%s'\n", definition));
        return nullptr;
    }

    if (cmdId == CmdCommandPalette) {
        // validate mode
        Str s = firstArg->strVal;
        static SeqStrings validModes = ">\0#\0@\0:\0*\0$\0%\0=\0&\0"; // TODO: "@@\0" ?
        if (SeqStrIndex(validModes, s) < 0) {
            logf("CreateCommandFromDefinition: invalid CmdCommandPalette mode in '%s'\n", definition);
            FreeCommandArgs(firstArg);
            firstArg = nullptr;
        }
    }

    if (cmdId == CmdZoomCustom) {
        // special case: the argument is declared as string but it really is float
        // we convert it in-place here
        float zoomVal = ZoomFromString(firstArg->strVal, 0);
        if (0 == zoomVal) {
            FreeCommandArgs(firstArg);
            MaybeDelayedWarningNotification(
                fmt("CreateCommandFromDefinition: failed to parse arguments in '%s'\n", definition));
            return nullptr;
        }
        firstArg->type = CommandArg::Type::Float;
        firstArg->floatVal = zoomVal;
    }
    if (cmdId == CmdToggleBoolSetting) {
        // validate the named boolean setting exists (case-insensitive leaf or path)
        Str settingName;
        for (CommandArg* a = firstArg; a; a = a->next) {
            if (str::EqI(a->name, kCmdArgName)) {
                settingName = a->strVal;
                break;
            }
        }
        if (len(settingName) == 0 || !FindSettingsBoolSetting(settingName)) {
            MaybeDelayedWarningNotification(
                fmt("Error parsing Shortcuts: unknown boolean setting '%s' in '%s'\n", settingName, definition));
            // still create the command so the shortcut is registered; execute
            // will warn again if the name is still wrong
        }
    }
    return CreateCustomCommand(definition, cmdId, firstArg);
}

CommandArg* GetCommandArg(CustomCommand* cmd, Str name) {
    if (!cmd) {
        return nullptr;
    }
    for (CommandArg* arg = cmd->firstArg; arg; arg = arg->next) {
        if (str::EqI(arg->name, name)) {
            return arg;
        }
    }
    return nullptr;
}

int GetCommandIntArg(CustomCommand* cmd, Str name, int defValue) {
    auto* arg = GetCommandArg(cmd, name);
    return arg ? arg->intVal : defValue;
}

bool GetCommandBoolArg(CustomCommand* cmd, Str name, bool defValue) {
    auto* arg = GetCommandArg(cmd, name);
    return arg ? arg->boolVal : defValue;
}

Str GetCommandStringArg(CustomCommand* cmd, Str name, Str defValue) {
    auto* arg = GetCommandArg(cmd, name);
    return arg ? arg->strVal : defValue;
}

PaletteMode ParsePaletteMode(Str& query) {
    PaletteMode mode = PaletteMode::Commands;
    if (str::TrimPrefix(query, Str(kPalettePrefixEverything))) {
        mode = PaletteMode::Everything;
    } else if (str::TrimPrefix(query, Str(kPalettePrefixTabOverview))) {
        mode = PaletteMode::Thumbnails;
    } else if (str::TrimPrefix(query, Str(kPalettePrefixTabs))) {
        mode = PaletteMode::Tabs;
    } else if (str::TrimPrefix(query, Str(kPalettePrefixFileHistory))) {
        mode = PaletteMode::FileHistory;
    } else if (str::TrimPrefix(query, Str(kPalettePrefixTOC))) {
        mode = PaletteMode::Toc;
    } else if (str::TrimPrefix(query, Str(kPalettePrefixFavorites))) {
        mode = PaletteMode::Favorites;
    } else if (str::TrimPrefix(query, Str(kPalettePrefixAnnotations))) {
        mode = PaletteMode::Annotations;
    } else if (str::TrimPrefix(query, Str(kPalettePrefixBoolSettings))) {
        mode = PaletteMode::Settings;
    } else if (str::TrimPrefix(query, Str(kPalettePrefixThumbnails))) {
        mode = PaletteMode::Thumbnails;
    } else {
        str::TrimPrefix(query, Str(kPalettePrefixCommands));
    }
    return mode;
}
