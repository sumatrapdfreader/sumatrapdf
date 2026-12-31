import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

// Command palette display verbs:
// - Toggle: immediate on/off or cycle, no dialog
// - Change: dialog to pick a new app/document preference or mode
// - Set: dialog to assign an optional per-object value or integration string
//
// A removed command keeps its slot, with an empty name, so that the ids of the
// commands after it don't shift (they are persisted in keyboard shortcuts).
// prettier-ignore
const commandsRaw = [
    "CmdOpenFile", "Open File...",
    "CmdClose", "Close Document",
    "CmdCloseCurrentDocument", "Close Current Document",
    "CmdCloseOtherTabs", "Close Other Tabs",
    "CmdCloseTabsToTheRight", "Close Tabs to the Right",
    "CmdCloseTabsToTheLeft", "Close Tabs to the Left",
    "CmdCloseAllTabs", "Close All Tabs",
    "CmdSaveAs", "Save File As...",
    "CmdPrint", "Print Document...",
    "CmdShowInFolder", "Show File in Folder...",
    "CmdRenameFile", "Rename File...",
    "CmdDeleteFile", "Delete File",
    "CmdExit", "Exit Application",
    "CmdReloadDocument", "Reload Document",
    "CmdCreateShortcutToFile", "Create .lnk Shortcut",
    "CmdSendByEmail", "Send Document by Email...",
    "CmdProperties", "Document Properties...",
    "CmdSinglePageView", "Single Page View",
    "CmdFacingView", "Facing View",
    "CmdBookView", "Book View",
    "CmdToggleContinuousView", "Toggle Continuous View",
    "CmdToggleMangaMode", "Toggle Manga Mode",
    "CmdRotateLeft", "Rotate Left",
    "CmdRotateRight", "Rotate Right",
    "CmdToggleBookmarks", "Toggle Bookmarks",
    "CmdToggleTableOfContents", "Toggle Table of Contents",
    "CmdToggleFullscreen", "Toggle Fullscreen",
    "CmdPresentationWhiteBackground", "Presentation White Background",
    "CmdPresentationBlackBackground", "Presentation Black Background",
    "CmdTogglePresentationMode", "View: Presentation Mode",
    "CmdToggleToolbar", "Toggle Toolbar",
    "CmdChangeScrollbar", "Change Scrollbar...",
    "CmdToggleMenuBar", "Toggle Menu Bar",
    "CmdCopySelection", "Copy Selection",
    "CmdTranslateSelectionWithGoogle", "Translate Selection with Google",
    "CmdTranslateSelectionWithDeepL", "Translate Selection with DeepL",
    "CmdSearchSelectionWithGoogle", "Search Selection with Google",
    "CmdSearchSelectionWithBing", "Search Selection with Bing",
    "CmdSearchSelectionWithWikipedia", "Search Selection with Wikipedia",
    "CmdSearchSelectionWithGoogleScholar", "Search Selection with Google Scholar",
    "CmdSelectAll", "Select All",
    "CmdNewWindow", "New Window",
    "CmdDuplicateInNewWindow", "Open Current Document in New Window",
    "CmdDuplicateInNewTab", "Open Current Document in New Tab",
    "CmdCopyImage", "Copy Image",
    "CmdCopyLinkTarget", "Copy Link Target",
    "CmdCopyComment", "Copy Comment",
    "CmdCopyFilePath", "Copy File Path",
    "CmdScrollUp", "Scroll Up",
    "CmdScrollDown", "Scroll Down",
    "CmdScrollLeft", "Scroll Left",
    "CmdScrollRight", "Scroll Right",
    "CmdScrollLeftPage", "Scroll Left by Page",
    "CmdScrollRightPage", "Scroll Right by Page",
    "CmdScrollUpPage", "Scroll Up by Page",
    "CmdScrollDownPage", "Scroll Down by Page",
    "CmdScrollDownHalfPage", "Scroll Down by Half Page",
    "CmdScrollUpHalfPage", "Scroll Up by Half Page",
    "CmdGoToNextPage", "Next Page",
    "CmdGoToPrevPage", "Previous Page",
    "CmdGoToFirstPage", "First Page",
    "CmdGoToLastPage", "Last Page",
    "CmdGoToPage", "Go to Page...",
    "CmdFindFirst", "Find...",
    "CmdFindNext", "Find Next",
    "CmdFindPrev", "Find Previous",
    "CmdFindNextSel", "Find Next Selection",
    "CmdFindPrevSel", "Find Previous Selection",
    "CmdFindToggleMatchCase", "Find: Toggle Match Case",
    "CmdSaveAnnotations", "Save Annotations to Existing PDF",
    "CmdSaveAnnotationsNewFile", "Save Annotations to a New PDF...",
    "CmdDiscardChanges", "Discard Changes",
    "CmdDeleteAnnotation", "Delete Annotation",
    "CmdZoomFitPage", "Zoom: Fit Page",
    "CmdZoomActualSize", "Zoom: Actual Size",
    "CmdZoomFitWidth", "Zoom: Fit Width",
    "CmdZoomFitByOrientation", "Zoom: Fit Page or Width by Orientation",
    "CmdZoom6400", "Zoom: 6400%",
    "CmdZoom3200", "Zoom: 3200%",
    "CmdZoom1600", "Zoom: 1600%",
    "CmdZoom800", "Zoom: 800%",
    "CmdZoom400", "Zoom: 400%",
    "CmdZoom200", "Zoom: 200%",
    "CmdZoom150", "Zoom: 150%",
    "CmdZoom125", "Zoom: 125%",
    "CmdZoom100", "Zoom: 100%",
    "CmdZoom50", "Zoom: 50%",
    "CmdZoom25", "Zoom: 25%",
    "CmdZoom12_5", "Zoom: 12.5%",
    "CmdZoom8_33", "Zoom: 8.33%",
    "CmdZoomFitContent", "Zoom: Fit Content",
    "CmdZoomShrinkToFit", "Zoom: Shrink to Fit",
    "CmdZoomCustom", "Zoom: Custom...",
    "CmdZoomIn", "Zoom In",
    "CmdZoomOut", "Zoom Out",
    "CmdZoomFitWidthAndContinuous", "Zoom: Fit Width and Continuous",
    "CmdZoomFitPageAndSinglePage", "Zoom: Fit Page and Single Page",
    "CmdContributeTranslation", "Contribute Translation",
    "", "removed: CmdOpenWithKnownExternalViewerFirst",
    "CmdOpenWithExplorer", "Open Directory in Explorer",
    "CmdOpenWithDirectoryOpus", "Open Directory in Directory Opus",
    "CmdOpenWithTotalCommander", "Open Directory in Total Commander",
    "CmdOpenWithDoubleCommander", "Open Directory in Double Commander",
    "CmdOpenWithAcrobat", "Open in Adobe Acrobat",
    "CmdOpenWithFoxit", "Open in Foxit Reader",
    "CmdOpenWithFoxitPhantom", "Open in Foxit PhantomPDF",
    "CmdOpenWithPdfXchange", "Open in PDF-XChange",
    "CmdOpenWithXpsViewer", "Open in Microsoft XPS Viewer",
    "CmdOpenWithHtmlHelp", "Open in Microsoft HTML Help",
    "CmdOpenWithPdfDjvuBookmarker", "Open with Pdf&Djvu Bookmarker",
    "", "removed: CmdOpenWithKnownExternalViewerLast",
    "CmdOpenSelectedDocument", "Open Selected Document",
    "CmdPinSelectedDocument", "Pin Selected Document",
    "CmdForgetSelectedDocument", "Remove Selected Document from History",
    "CmdExpandAll", "Expand All",
    "CmdCollapseAll", "Collapse All",
    "CmdSaveEmbeddedFile", "Save Embedded File...",
    "CmdOpenEmbeddedPDF", "Open Embedded PDF",
    "CmdSaveAttachment", "Save Attachment...",
    "CmdOpenAttachment", "Open Attachment",
    "CmdOptions", "Settings...",
    "", "removed: CmdAdvancedOptions",
    "CmdAdvancedSettings", "Advanced Settings...",
    "CmdChangeLanguage", "Change Language...",
    "CmdCheckUpdate", "Check for Updates",
    "CmdInstallPrereleaseUpdate", "Install Pre-Release Update",
    "CmdTogglePdfPreviewLogging", "Toggle PDF Preview Logging",
    "CmdHelpOpenManual", "Help: Manual",
    "CmdHelpOpenManualOnWebsite", "Help: Manual on Website",
    "CmdHelpOpenKeyboardShortcuts", "Help: Keyboard Shortcuts",
    "CmdToggleKeyboardHelp", "Show Keyboard Shortcuts",
    "CmdHelpVisitWebsite", "Help: SumatraPDF Website",
    "CmdHelpAbout", "Help: About SumatraPDF...",
    "CmdMoveFrameFocus", "Move Frame Focus",
    "CmdFavoriteAdd", "Add Favorite",
    "CmdFavoriteDel", "Delete Favorite",
    "CmdFavoriteToggle", "Toggle Favorites",
    "CmdToggleLinks", "Toggle Show Links",
    "CmdToggleShowAnnotations", "Toggle Show Annotations",
    "CmdShowAnnotations", "Show Annotations",
    "CmdHideAnnotations", "Hide Annotations",
    "CmdCreateAnnotText", "Create Text Annotation",
    "CmdCreateAnnotLink", "Create Link Annotation",
    "CmdCreateAnnotFreeText", "Create Free Text Annotation",
    "CmdCreateAnnotLine", "Create Line Annotation",
    "CmdCreateAnnotSquare", "Create Square Annotation",
    "CmdCreateAnnotCircle", "Create Circle Annotation",
    "CmdCreateAnnotPolygon", "Create Polygon Annotation",
    "CmdCreateAnnotPolyLine", "Create Polyline Annotation",
    "CmdCreateAnnotHighlight", "Create Highlight Annotation",
    "CmdCreateAnnotUnderline", "Create Underline Annotation",
    "CmdCreateAnnotSquiggly", "Create Squiggly Annotation",
    "CmdCreateAnnotStrikeOut", "Create Strike Out Annotation",
    "CmdCreateAnnotRedact", "Create Redact Annotation",
    "CmdCreateAnnotStamp", "Create Stamp Annotation",
    "CmdCreateAnnotCaret", "Create Caret Annotation",
    "CmdCreateAnnotInk", "Create Ink Annotation",
    "CmdCreateAnnotPopup", "Create Popup Annotation",
    "CmdCreateAnnotFileAttachment", "Create File Attachment Annotation",
    "CmdInvertColors", "Invert Colors",
    "CmdTogglePageInfo", "Toggle Page Info",
    "CmdToggleZoom", "Toggle Zoom",
    "CmdNavigateBack", "Navigate Back",
    "CmdNavigateForward", "Navigate Forward",
    "CmdToggleCursorPosition", "Toggle Cursor Position",
    "CmdOpenNextFileInFolder", "Open Next File in Folder",
    "CmdOpenPrevFileInFolder", "Open Previous File in Folder",
    "CmdCommandPalette", "Command Palette",
    "CmdShowLog", "Show Logs",
    "CmdShowErrors", "Show Errors...",
    "CmdClearHistory", "Clear History",
    "CmdReopenLastClosedFile", "Reopen Last Closed",
    "CmdNextTab", "Next Tab",
    "CmdPrevTab", "Previous Tab",
    "CmdNextTabSmart", "Smart Next Tab",
    "CmdPrevTabSmart", "Smart Previous Tab",
    "CmdMoveTabLeft", "Move Tab Left",
    "CmdMoveTabRight", "Move Tab Right",
    "CmdInvokeInverseSearch", "Invoke Inverse Search",
    "CmdExec", "Execute a Program",
    "CmdViewWithExternalViewer", "View with Custom External Viewer",
    "CmdSelectionHandler", "Launch a Browser or Run Command with Selection",
    "CmdSetTheme", "Set Theme",
    "CmdToggleInverseSearch", "Toggle Inverse Search",
    "CmdDebugCorruptMemory", "Debug: Corrupt Memory",
    "CmdDebugCrashMe", "Debug: Crash Me",
    "", "removed: CmdDebugDownloadSymbols",
    "", "removed: CmdDebugTestApp",
    "CmdDebugShowNotif", "Debug: Show Notification",
    "CmdDebugStartStressTest", "Debug: Start Stress Test",
    "CmdDebugTogglePredictiveRender", "Debug: Toggle Predictive Rendering",
    "CmdDebugToggleRtl", "Debug: Toggle RTL",
    // removed: CmdToggleHideScrollbar (replaced by CmdChangeScrollbar)
    "CmdListPrinters", "List Printers...",
    "CmdToggleWindowsPreviewer", "Toggle Windows Previewer",
    "CmdToggleWindowsSearchFilter", "Toggle Windows Search Filter",
    "CmdScreenshot", "Take Screenshot...",
    "CmdCropImage", "Crop Image...",
    "CmdResizeImage", "Resize Image...",
    "CmdSaveImage", "Save Image...",
    "CmdPasteClipboardImage", "Paste Image from Clipboard",
    "CmdTabGroupSave", "Save Tab Group...",
    "CmdTabGroupRestore", "Restore Tab Group...",
    "CmdChangeBackgroundColor", "Change Background Color...",
    "CmdChangeEbookSettings", "Change eBook Settings...",
    "CmdSetTabColor", "Change Tab Color...",
    "CmdPdfCompress", "Compress PDF...",
    "CmdPdfDecompress", "Decompress PDF...",
    "CmdPdfDeletePages", "Delete Pages from PDF...",
    "CmdPdfExtractPages", "Extract Pages...",
    "CmdPdfEncrypt", "Encrypt PDF...",
    "CmdPdfDecrypt", "Decrypt PDF...",
    "CmdPdfBake", "Bake PDF File...",
    "CmdPdfShowInfo", "Show PDF Info...",
    "CmdDocumentExtractText", "Extract Text from Document...",
    "CmdDocumentShowOutline", "Show Document Bookmarks...",
    "CmdSetScreenshotHotkey", "Set Screenshot Hotkey...",
    "CmdToggleReadAloud", "Toggle Read Aloud",
    "CmdPauseReadAloud", "Pause Reading",
    "CmdContinueReadAloud", "Continue Reading",
    "CmdStopReadAloud", "Stop Reading",
    "CmdReadAloudFromTopPage", "Start Reading from Top",
    "CmdReadAloudSelection", "Start Reading Selection",
    "", "removed: CmdToggleToolbarShowReadAloud",
    "CmdRemoveDeletedFilesFromHistory", "Remove Deleted Files from History",
    "CmdNavigateTableOfContents", "Navigate Table of Contents",
    "CmdDebugToggleRenderInfo", "Render Queue Info",
    "CmdConvertImageToPdf", "Convert Image to PDF...",
    "CmdExpandToCurrentPage", "Expand TOC to Current Page",
    "CmdStartAutoScroll", "Start Auto-Scroll",
    "CmdAIChatWithClaudeCode", "Claude Chat...",
    "CmdAIChatWithGrokBuild", "Grok Chat...",
    "CmdAIChatWithOpenAICodex", "Codex Chat...",
    "CmdTranslateSelectionWithGrokBuild", "Translate Selection with Grok Build...",
    "CmdTranslateSelectionWithClaudeCode", "Translate Selection with Claude Code...",
    "CmdTranslateSelectionWithOpenAICodex", "Translate Selection with OpenAI Codex...",
    "CmdFindToggleMatchWholeWord", "Find: Toggle Match Whole Word",
    "CmdGoToNextFavorite", "Go to Next Favorite",
    "CmdGoToPrevFavorite", "Go to Previous Favorite",
    "CmdCreateAnnotImageFromClipboard", "Create Image Annotation from Clipboard",
    "CmdSetInverseSearch", "Set Inverse Search Command Line...",
    "CmdNavigateFavorites", "Navigate Favorites",
    "CmdNavigateFilesInFolder", "Navigate Files in Folder...",
    "CmdDebugToggleCacheInfo", "Cache Info",
    "CmdToggleEngineeringDrawingEnhance", "Toggle Engineering Drawing Enhancement",
    "CmdSetDocumentColorsFollowTheme", "Make Document Colors Follow Theme...",
    "CmdTogglePreservePdfImages", "Toggle Preserve PDF Image Colors in Dark Mode",
    "CmdToggleLightDarkTheme", "Toggle Light/Dark Theme",
    "CmdChangeTheme", "Change Theme...",
    "CmdTranslateSelection", "Translate Selection...",
    "CmdFavoriteShowInTab", "Show Favorites in Tab",
    "CmdTocExpandToLevel1", "Bookmarks: Expand to Level 1",
    "CmdTocExpandToLevel2", "Bookmarks: Expand to Level 2",
    "CmdTocExpandToLevel3", "Bookmarks: Expand to Level 3",
    "CmdTocCollapseSameLevel", "Bookmarks: Collapse Same Level",
    "CmdToggleFavoritesSort", "Sort Favorites by Name",
    "CmdZoomFitHeight", "Zoom: Fit Height",
    "CmdDeleteFileAndOpenNext", "Delete File and Open Next",
    "CmdShowGeneratedHTML", "Show Generated HTML",
    "CmdDeleteCachedFiles", "Delete Cached Files",
    "CmdToggleKeyboardLinkFollowing", "Follow Link with Keyboard",
    "CmdDebugToggleDpiOverride", "Debug: Toggle DPI Override",
    "CmdToggleImages", "Toggle Show Images",
    "CmdSelectTextViaKeyboard", "Select Text with Keyboard",
    "CmdOpenFileWithOSFilePicker", "Open File with Windows File Picker...",
    "CmdToggleFilePicker", "SumatraPDF File Picker",
    "CmdToggleBoolSetting", "Toggle Boolean Setting",
    "CmdFixDefaultApp", "Fix Default App for Extension",
    "CmdAIChatWithAntiGravity", "Antigravity Chat...",
    "CmdTranslateSelectionWithAntiGravity", "Translate Selection with Antigravity...",
    "CmdConvertToPDF", "Convert to PDF...",
    "CmdDebugShowFitContentArea", "Debug: Show Fit Content Area",
    "CmdExtendSelectionCharLeft", "Extend Selection One Character Left",
    "CmdExtendSelectionCharRight", "Extend Selection One Character Right",
    "CmdExtendSelectionWordLeft", "Extend Selection One Word Left",
    "CmdExtendSelectionWordRight", "Extend Selection One Word Right",
    "CmdToggleLaserPointer", "Toggle Laser Pointer",
    "CmdZoomToSelection", "Zoom: To Selection",
    "CmdToggleHoverPreview", "Toggle Citation Hover Preview",
    "CmdToggleDisableLinks", "Toggle Disable Links",
    "CmdSignDocument", "Sign Document...",
    "CmdInsertImage", "Insert Image...",
    "CmdToggleHighlightFormFields", "Toggle Highlight Form Fields",
    "CmdTogglePageBoxes", "Toggle Page Boxes",
    "CmdConvertPdfToImages", "Convert to Images...",
    "CmdToggleUniformPageWidth", "Toggle Uniform Page Width",
    "CmdToggleTransparencyGrid", "Toggle Transparency Grid",
    "CmdTogglePageGrid", "Toggle Page Grid",
    "CmdConfigurePageGrid", "Configure Page Grid...",
    "CmdToggleEditPDF", "Toggle Edit PDF",
    "CmdApplyRedactions", "Apply Redactions",
    "CmdUndo", "Undo",
    "CmdRedo", "Redo",
    "CmdCutAnnotation", "Cut Annotation",
    "CmdCopyAnnotation", "Copy Annotation",
    "CmdPasteAnnotation", "Paste Annotation",
    "CmdSearchGoogleLens", "Search with Google Lens",
    "CmdNavigateThumbnail", "Navigate Thumbnails",
    "CmdShowAnnotationText", "Show Comment",
    "CmdAnnotationHighlightBrush", "Highlighter",
    "CmdFindAnnotation", "Find Annotation",
    "CmdOpenFileNoHistory", "Open File Without History...",
    "CmdCopySelectionAsImage", "Copy Selection as Image",
    "CmdSearchGoogleLensPage", "Search Page with Google Lens",
    "CmdSearchGoogleLensImage", "Search Image with Google Lens",
    "CmdSaveSelectionAsImage", "Save as Image...",
    "CmdToggleTrimEmptyMargins", "Toggle Trim Empty Margins",
    "CmdCopyLocationToClipboard", "Copy Location to Clipboard",
    "CmdToggleAutomaticallyScroll", "Automatically Scroll",
    "CmdAutomaticallyScrollFaster", "Automatically Scroll Faster",
    "CmdAutomaticallyScrollSlower", "Automatically Scroll Slower",
    "CmdToggleReadingBar", "Reading Bar",
    "CmdToggleReadingBarInvert", "Reading Bar Invert",
    "CmdGoToHomePage", "Go to Home Page",
    "CmdToggleFreePan", "Toggle Free Pan",
    "CmdNone", "Do Nothing",
    "CmdFileHistory", "Open Recent File",
    "CmdFavorite", "Go to Favorite",
    "CmdReadAloudFromCursorPosition", "Start Reading from Cursor Position",
    "CmdToggleGrayscale", "Toggle Grayscale",
    "CmdPrintSelection", "Print Selection...",
    "CmdAutoGenerateTOC", "Generate Table of Contents",
    "CmdOpenSettingsFile", "Open Advanced Settings File...",
    "CmdOpenFileWithSumatraFilePicker", "Open File with SumatraPDF File Picker...",
    "CmdSelectCurrentPage", "Select Current Page",
    "CmdZoomFitVisible", "Zoom: Fit Visible",
    "CmdSignWithImage", "Sign with Image",
    "CmdInsertTextSnippet", "Insert Text Snippet",
    "CmdToggleThumbnails", "Toggle Thumbnails",
    "CmdMergePDF", "Merge PDF...",
    "CmdToggleAutoRotateWidePages", "Toggle Auto-Rotate Wide Pages",
    "CmdNavigateTabs", "Navigate Tabs",
    "CmdNavigateHistory", "Navigate History",
    "CmdQuickEditSettings", "Quick Edit Settings",
    "CmdConfigureRestrictedUse", "Configure Restricted Use...",
    "CmdRunPDFScript", "Run PDF Script...",
    "CmdToggleCaption", "Toggle Caption",
    "CmdAdjustBrightness", "Adjust Brightness...",
    "CmdAdjustContrast", "Adjust Contrast...",
    "CmdToggleSidebarAutoHide", "Toggle Sidebar Auto-Hide",
    "CmdDebugShowCrashMiniDumps", "Debug: Show Crash Minidumps",
    "CmdCopyTemporaryFileToNonTemporary", "Copy Temporary File to Permanent Folder",
    "CmdConvertEpubToPdf", "Convert EPUB to PDF...",
    "CmdConvertCajToPDF", "Convert CAJ to PDF...",
    "CmdFindHistory", "Find History",
    "CmdSumatraPDFWeb", "SumatraPDF Web...",
    "CmdDebugSaveSettings", "Debug: Save Settings",
    "CmdNewTab", "New Tab",
    "CmdShowSignatures", "Show Signatures",
    "CmdOpenFromURL", "Open from URL...",
    "CmdGoToPrevChapter", "Previous Chapter",
    "CmdGoToNextChapter", "Next Chapter",
    "CmdToggleLayers", "Toggle Layers",
    "CmdToggleFacingStepOne", "Toggle Facing: Step One Page",
    "CmdCountWords", "Count Words",
    "CmdMinimizeWindow", "Minimize Window",
    "CmdShowSelectedText", "Show Selected Text",
    "CmdToggleMirror", "Mirror Pages",
    "CmdTrimPagesToSelection", "Trim Pages to Selection",
    "CmdShowWholePages", "Show Whole Pages",
    "CmdMeasure", "Measure",
    "CmdReplaceImage", "Replace Image...",
    "CmdEditImageExternally", "Edit Image in Another App",
    "CmdToggleReadColumns", "Read Columns",
    "CmdToggleColumnsWholePage", "Read Columns: Show Whole Page",
    "CmdDebugShowDownloadedFonts", "Debug: Show Downloaded Fonts",
    "CmdTocExpandChapter", "Bookmarks: Expand Chapter",
    "CmdTocCollapseChapter", "Bookmarks: Collapse Chapter",
    "CmdEditFavorites", "Edit Favorites...",
    "CmdCloseMissingTabs", "Close Tabs of Missing Files",
    "CmdViewAsHex", "View as Hex",
    "CmdAIChatWithCustomAPI", "Custom AI Chat...",
    "CmdSaveTrimmedPagesAs", "Save Trimmed Pages As...",
    "CmdCaretUp", "Move Caret Up",
    "CmdCaretDown", "Move Caret Down",
    "CmdCaretLeft", "Move Caret Left",
    "CmdCaretRight", "Move Caret Right",
    "CmdCaretWordLeft", "Move Caret One Word Left",
    "CmdCaretWordRight", "Move Caret One Word Right",
    "CmdCaretLineStart", "Move Caret to Line Start",
    "CmdCaretLineEnd", "Move Caret to Line End",
    "CmdCaretPageUp", "Move Caret Page Up",
    "CmdCaretPageDown", "Move Caret Page Down",
    "CmdCaretDocStart", "Move Caret to Document Start",
    "CmdCaretDocEnd", "Move Caret to Document End",
    "CmdEditAnnotationText", "Edit Annotation Text",
    "CmdStripGroupNew", "Add Tab to New Group",
    "CmdStripGroupAddTab", "Add Tab to Group",
    "CmdStripGroupRemoveTab", "Remove Tab from Group",
    "CmdStripGroupToggle", "Collapse / Expand Group",
    "CmdStripGroupRename", "Rename Group...",
    "CmdStripGroupColor", "Change Group Color",
    "CmdStripGroupUngroup", "Ungroup Tabs",
    "CmdStripGroupClose", "Close Group",
    "CmdToggleLineWeights", "Show Line Weights",
    "CmdToggleTextSelecting", "Start / Stop Selecting Text",
    "CmdPdfWatermark", "Add Watermark to PDF...",
    "CmdPdfAddPageNumbers", "Add Page Numbers to PDF...",
    "CmdCloseWindow", "Close Window",
    "CmdUploadToServer", "Upload to Server",
    "CmdDeleteFromServer", "Delete from Server",
    "CmdExportMarkdown", "Export as Markdown...",
    "CmdImagesToPdf", "Make PDF from Images...",
    "CmdExportAnnotations", "Export Annotations...",
    "CmdLocateFile", "Locate File...",
    "CmdBatchCropPages", "Crop Pages to Selection...",
    "CmdCropCurrentPage", "Crop This Page to Selection",
    "CmdLockSelectionRatio", "Lock Selection Aspect Ratio",
    "CmdAddPdfBookmark", "Add PDF Bookmark...",
    "CmdAddPdfBookmarkChild", "Add Child Bookmark...",
    "CmdRenamePdfBookmark", "Rename Bookmark...",
    "CmdDeletePdfBookmark", "Delete Bookmark",
    "CmdSetPdfBookmarkPage", "Set Bookmark to Current Page",
    "CmdMovePdfBookmarkUp", "Move Bookmark Up",
    "CmdMovePdfBookmarkDown", "Move Bookmark Down",
    "CmdToggleCropPreview", "Preview Crops",
    "CmdAdjustPdfPages", "Adjust PDF Pages...",
    "CmdSaveSearchablePdf", "Save as Searchable PDF...",
    "CmdCopyTextFromScannedRegion", "Copy Text from Scanned Region",
    "CmdRecognizeTextOnPage", "Recognize Text on This Page",
    "CmdRecognizeTextRange", "Recognize Text on Pages...",
    "CmdSearchScannedPages", "Search Scanned Pages",
    "CmdCancelPageOcr", "Cancel Page OCR",
    "CmdChooseOcrLanguage", "Choose OCR Language...",
    "CmdRedoPageOcr", "Redo OCR on This Page",
    "CmdShowOcrResults", "View OCR Results...",
    "CmdOcrLanguageSetup", "OCR Language Setup...",
    "CmdChooseOcrEngine", "Choose OCR Engine...",
    "CmdToggleAutoOcr", "Auto OCR",
    "CmdToggleSidebar", "Toggle Sidebar",
    "CmdReportBug", "Report Bug",
    "CmdRequestFeature", "Request Feature",
    "CmdInstallPortable", "Install...",
    "CmdFileAssociations", "File Associations...",
    "CmdShowScannedRegionText", "View Recognized Region Text",
    "CmdInkEraser", "Ink Eraser",
    "CmdInsertBlankPage", "Insert Blank Page",
    "CmdRotatePdfPageLeft", "Rotate Page Left in PDF",
    "CmdRotatePdfPageRight", "Rotate Page Right in PDF",
    "CmdInsertPdfPages", "Insert Pages from PDF...",
    "CmdIndentPdfBookmark", "Indent Bookmark",
    "CmdOutdentPdfBookmark", "Outdent Bookmark",
    "CmdCustomizeToolbar", "Customize Toolbar...",
    "CmdInsertTextStamp", "Insert Text Stamp",
    "CmdManageStamps", "Manage Stamps...",
    "CmdAddComment", "Add Comment...",
    "CmdToggleAIChat", "Toggle AI Chat",
    "CmdTranslateSelectionTooltip", "Translate Selection in Tooltip",
    "CmdSetMouseMode", "Next Mouse Mode",
    "CmdSetToolbarMode", "Set Toolbar Mode",
    "CmdOpenSelectedDocumentNewCopy", "Open Another Copy",
    "CmdToggleNightLight", "Toggle Night Light",
    "CmdToggleTrimTopBottom", "Toggle Trim Top and Bottom",
    "CmdToggleTrimHeadersFooters", "Toggle Trim Headers and Footers",
    "CmdTrimHeadersFootersDialog", "Trim Headers and Footers...",
    "CmdToggleEditContent", "Edit Page Content",
    "CmdNavigateAnnotations", "Navigate Annotations",
    "CmdDefaultEsc", "Default Esc Action",

    // multi-column page layout (issue #4184)
    "CmdSetColumns", "Set Columns",
    "", "removed: CmdThreeColumns",
    "", "removed: CmdFourColumns",
    "CmdToggleAutomaticColumns", "Automatic Columns",
    "CmdConfigureView", "Configure View...",

    "CmdGoToNextAnnotation", "Next Annotation",
    "CmdGoToPrevAnnotation", "Previous Annotation",
    "CmdPdfRemovePermissions", "Remove PDF Permissions...",
    "CmdConfigureEnforcedSettings", "Configure Enforced Settings...",
    "CmdDeleteSelectedPdfBookmarks", "Delete Selected Bookmarks...",
    "CmdDeleteAllPdfBookmarks", "Delete All Bookmarks...",
    "CmdPdfNup", "Multiple PDF Pages per Sheet...",
    "CmdPdfBooklet", "Create PDF Booklet...",
    "CmdPdfResizePages", "Resize PDF Pages...",
    "CmdPdfAddMargins", "Add PDF Margins...",
    "CmdPdfReplacePages", "Replace Pages from PDF...",
    "CmdExportWord", "Export to Word...",
    "CmdExportExcel", "Export to Excel...",
    "CmdToggleReadMode", "Read Mode",
    "CmdFindInFiles", "Find in Files...",
    "CmdToggleSplitView", "Split View Side by Side",
    "CmdToggleStackedSplit", "Split View Top and Bottom",
    "CmdSplitWithNextTab", "Split with Next Tab",
    "CmdSwitchSplitPane", "Switch Split Pane",
    "CmdCloseSplitView", "Close Split View",
    "CmdComparePdfs", "Compare PDFs",
    "CmdCompareWithFile", "Compare with PDF...",
    "CmdNextPdfChange", "Next Change",
    "CmdPrevPdfChange", "Previous Change",
    "CmdRevisionOverlay", "Revision Overlay",
    "CmdIncreaseOverlayOpacity", "Increase Overlay Opacity",
    "CmdDecreaseOverlayOpacity", "Decrease Overlay Opacity",
    "CmdAlignOverlay", "Align Revisions",
    "CmdResetOverlay", "Reset Alignment",
    "CmdSaveOverlay", "Save Overlay as PDF...",
    "CmdCloseComparison", "Close Comparison",
    "CmdExportJson", "Export as Structured JSON...",
    "CmdPdfEditPageLabels", "Edit Page Labels...",
    "CmdToggleVerticalTabs", "Toggle Vertical Tabs",
    "CmdFindReplace", "Find and Replace...",
    "CmdFindRedact", "Find and Redact...",
    "CmdPdfInterleave", "Interleave Pages...",
    "CmdSaveAnnotationPreset", "Save Annotation Preset...",
    "CmdUseAnnotationPreset", "Use Annotation Preset...",
    "CmdReviewAnnotations", "Review Annotations...",
    "CmdAllTools", "All Tools...",
    "CmdIncreaseLineWeight", "Increase Line Weight",
    "CmdDecreaseLineWeight", "Decrease Line Weight",
    "CmdFindToggleWildcards", "Find: Toggle Wildcards",
    "CmdInkHighlighter", "Freehand Highlighter",
    "CmdToggleInkHighlight", "Toggle Ink Highlight",
    "CmdFindSidebar", "Dock Find to Sidebar",
    "CmdPdfHeadersFooters", "Add Headers and Footers...",
    "CmdPdfPoster", "Poster Printing...",
    "CmdStartSlideshow", "Start Slideshow...",
    "CmdTabOverview", "Open Tabs Overview",
    "CmdRenameTab", "Rename Tab...",
    "CmdToggleParagraphFocus", "Paragraph Focus",
    "CmdExportMarkdownArchive", "Export as Markdown Archive...",
    "CmdReadModeOriginal", "Read Mode Original",
    "CmdReadModeTranslated", "Translate Read Mode",
    "CmdReadModeBilingual", "Bilingual Read Mode",
    "CmdReadModeSentenceLines", "One Sentence per Line",
];

// removed slots are dropped: nothing outside the generators should see them
export const commands: string[] = commandsRaw.filter((_, i) => commandsRaw[i - (i % 2)] !== "");

// Extra command palette texts for a command, so a different wording finds it
// too. [command name, text]; a command may appear more than once.
// prettier-ignore
export const commandAltDescs: [string, string][] = [
    ["CmdNavigateFilesInFolder", "Browse Files In Folder..."],
    ["CmdAdvancedSettings", "Advanced Options..."],
    ["CmdRecognizeTextOnPage", "OCR This Page"],
    ["CmdPdfNup", "N-up..."],
    ["CmdExportWord", "Export DOCX..."],
    ["CmdExportExcel", "Export Tables to XLSX..."],
    ["CmdToggleReadMode", "Reflow PDF Text"],
    ["CmdFindInFiles", "Search Folder or Open Tabs..."],
];

// Commands that switch something on and off. They take an optional bool
// `state` argument: [CmdToggleToolbar off] turns it off, and does nothing when
// it is already off; without it they toggle. Each app's ToggleCmdState() must
// know their current state.
const notToggles = new Set([
  "CmdToggleZoom", // cycles zoom levels
  "CmdToggleCursorPosition", // cycles units, then off
  "CmdToggleLightDarkTheme", // picks a theme
]);
// prettier-ignore
const extraToggles = [
    "CmdFavoriteToggle", "CmdFindToggleMatchCase", "CmdFindToggleMatchWholeWord", "CmdFindToggleWildcards",
    "CmdInvertColors", "CmdSelectTextViaKeyboard",
];
export const toggleCommands: string[] = [
  ...commands.filter((c, i) => i % 2 === 0 && c.startsWith("CmdToggle") && !notToggles.has(c)),
  ...extraToggles,
];

// [CmdToggleBoolSetting <name>] takes `state` after its name: Commands.cpp lists it by hand
const toggleOwnArgs = new Set(["CmdToggleBoolSetting"]);

function generateToggleArgs(): string {
  const lines: string[] = [];
  for (const c of toggleCommands) {
    if (!commands.includes(c)) {
      console.error(`toggleCommands: unknown command '${c}'`);
      process.exit(1);
    }
    if (!toggleOwnArgs.has(c)) {
      lines.push(`    {${c}, kCmdArgState, CommandArg::Type::Bool}, // default`);
    }
  }
  return lines.join("\n");
}

function getNames(): string[] {
  const names: string[] = [];
  for (let i = 0; i < commandsRaw.length; i += 2) {
    names.push(commandsRaw[i]);
  }
  return names;
}

function getDescs(): string[] {
  const descs: string[] = [];
  for (let i = 0; i < commandsRaw.length; i += 2) {
    descs.push(commandsRaw[i + 1]);
  }
  return descs;
}

function generateEnum(): string {
  const names = getNames();
  const lines: string[] = [];

  lines.push("// clang-format off");
  lines.push("enum {");
  lines.push("    // commands are integers sent with WM_COMMAND so start them");
  lines.push("    // at some number higher than 0");
  lines.push("    CmdFirst = 200,");
  lines.push("    CmdSeparator = CmdFirst,");
  lines.push("");

  let firstCmdId = 201;
  for (let i = 0; i < names.length; i++) {
    let cmd = names[i];
    let id = firstCmdId + i;
    if (cmd === "") {
      continue; // removed command, its id stays unused
    }
    lines.push(`    ${cmd} = ${id},`);
  }

  lines.push("");
  lines.push(`    CmdLast = ${firstCmdId + names.length - 1},`);
  lines.push("    CmdFirstCustom = CmdLast + 100,");
  lines.push("");
  lines.push("    // aliases, at the end to not mess ordering");
  lines.push("    CmdViewLayoutFirst = CmdSinglePageView,");
  lines.push("    CmdViewLayoutLast = CmdToggleMangaMode,");
  lines.push("");
  lines.push("    CmdZoomFirst = CmdZoomFitPage,");
  lines.push("    CmdZoomLast = CmdZoomCustom,");
  lines.push("");
  lines.push("    CmdCreateAnnotFirst = CmdCreateAnnotText,");
  lines.push("    CmdCreateAnnotLast = CmdCreateAnnotFileAttachment,");
  lines.push("    CmdTrimEmptyMargins = CmdToggleTrimEmptyMargins,");
  lines.push("};");
  lines.push("// clang-format on");

  return lines.join("\n");
}

function generateArrays(): string {
  const names = getNames();
  const descs = getDescs();
  const liveNames = names.filter((n) => n !== "");
  const liveDescs = descs.filter((_, i) => names[i] !== "");
  const lines: string[] = [];

  lines.push("// clang-format off");

  lines.push("const CommandInfo gCommands[] = {");
  for (let i = 0; i < liveNames.length; i++) {
    lines.push(`    {${liveNames[i]}, "${liveNames[i]}\\0", StrL("${liveDescs[i]}")},`);
  }
  lines.push("};");
  lines.push("const int gCommandsCount = dimofi(gCommands);");
  lines.push("");

  for (const [name] of commandAltDescs) {
    if (!liveNames.includes(name)) {
      console.error(`commandAltDescs: unknown command '${name}'`);
      process.exit(1);
    }
  }
  lines.push("const CommandInfo gCommandAltDescs[] = {");
  for (const [name, desc] of commandAltDescs) {
    lines.push(`    {${name}, "${name}\\0", StrL("${desc}")},`);
  }
  lines.push("};");
  lines.push("const int gCommandAltDescsCount = dimofi(gCommandAltDescs);");
  lines.push("// clang-format on");

  return lines.join("\n");
}

function replaceBetweenMarkers(content: string, startMarker: string, endMarker: string, generated: string): string {
  const startIdx = content.indexOf(startMarker);
  const endIdx = content.indexOf(endMarker);
  if (startIdx < 0 || endIdx < 0) {
    console.error(`Could not find markers '${startMarker}' and '${endMarker}'`);
    process.exit(1);
  }
  const before = content.substring(0, startIdx + startMarker.length);
  const after = content.substring(endIdx);
  return before + "\n" + generated + "\n" + after;
}

export function main() {
  const rootDir = join(import.meta.dir, "..");
  const headerPath = join(rootDir, "src", "shared", "Commands.h");
  const cppPath = join(rootDir, "src", "shared", "Commands.cpp");

  let headerContent = readFileSync(headerPath, "utf-8");
  let cppContent = readFileSync(cppPath, "utf-8");

  const enumCode = generateEnum();
  headerContent = replaceBetweenMarkers(headerContent, "// @gen-start cmd-enum", "// @gen-end cmd-enum", enumCode);
  writeFileSync(headerPath, headerContent, "utf-8");
  console.log("Generated enum in src/shared/Commands.h");

  const arraysCode = generateArrays();
  cppContent = replaceBetweenMarkers(cppContent, "// @gen-start cmd-c", "// @gen-end cmd-c", arraysCode);
  cppContent = replaceBetweenMarkers(
    cppContent,
    "// @gen-start cmd-toggle-args",
    "// @gen-end cmd-toggle-args",
    generateToggleArgs(),
  );
  writeFileSync(cppPath, cppContent, "utf-8");
  console.log("Generated arrays in src/shared/Commands.cpp");
}

if (import.meta.main) {
  main();
}
