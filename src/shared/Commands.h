/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// @gen-start cmd-enum
// clang-format off
enum {
    // commands are integers sent with WM_COMMAND so start them
    // at some number higher than 0
    CmdFirst = 200,
    CmdSeparator = CmdFirst,

    CmdOpenFile = 201,
    CmdClose = 202,
    CmdCloseCurrentDocument = 203,
    CmdCloseOtherTabs = 204,
    CmdCloseTabsToTheRight = 205,
    CmdCloseTabsToTheLeft = 206,
    CmdCloseAllTabs = 207,
    CmdSaveAs = 208,
    CmdPrint = 209,
    CmdShowInFolder = 210,
    CmdRenameFile = 211,
    CmdDeleteFile = 212,
    CmdExit = 213,
    CmdReloadDocument = 214,
    CmdCreateShortcutToFile = 215,
    CmdSendByEmail = 216,
    CmdProperties = 217,
    CmdSinglePageView = 218,
    CmdFacingView = 219,
    CmdBookView = 220,
    CmdToggleContinuousView = 221,
    CmdToggleMangaMode = 222,
    CmdRotateLeft = 223,
    CmdRotateRight = 224,
    CmdToggleBookmarks = 225,
    CmdToggleTableOfContents = 226,
    CmdToggleFullscreen = 227,
    CmdPresentationWhiteBackground = 228,
    CmdPresentationBlackBackground = 229,
    CmdTogglePresentationMode = 230,
    CmdToggleToolbar = 231,
    CmdChangeScrollbar = 232,
    CmdToggleMenuBar = 233,
    CmdCopySelection = 234,
    CmdTranslateSelectionWithGoogle = 235,
    CmdTranslateSelectionWithDeepL = 236,
    CmdSearchSelectionWithGoogle = 237,
    CmdSearchSelectionWithBing = 238,
    CmdSearchSelectionWithWikipedia = 239,
    CmdSearchSelectionWithGoogleScholar = 240,
    CmdSelectAll = 241,
    CmdNewWindow = 242,
    CmdDuplicateInNewWindow = 243,
    CmdDuplicateInNewTab = 244,
    CmdCopyImage = 245,
    CmdCopyLinkTarget = 246,
    CmdCopyComment = 247,
    CmdCopyFilePath = 248,
    CmdScrollUp = 249,
    CmdScrollDown = 250,
    CmdScrollLeft = 251,
    CmdScrollRight = 252,
    CmdScrollLeftPage = 253,
    CmdScrollRightPage = 254,
    CmdScrollUpPage = 255,
    CmdScrollDownPage = 256,
    CmdScrollDownHalfPage = 257,
    CmdScrollUpHalfPage = 258,
    CmdGoToNextPage = 259,
    CmdGoToPrevPage = 260,
    CmdGoToFirstPage = 261,
    CmdGoToLastPage = 262,
    CmdGoToPage = 263,
    CmdFindFirst = 264,
    CmdFindNext = 265,
    CmdFindPrev = 266,
    CmdFindNextSel = 267,
    CmdFindPrevSel = 268,
    CmdFindToggleMatchCase = 269,
    CmdSaveAnnotations = 270,
    CmdSaveAnnotationsNewFile = 271,
    CmdDiscardChanges = 272,
    CmdDeleteAnnotation = 273,
    CmdZoomFitPage = 274,
    CmdZoomActualSize = 275,
    CmdZoomFitWidth = 276,
    CmdZoomFitByOrientation = 277,
    CmdZoom6400 = 278,
    CmdZoom3200 = 279,
    CmdZoom1600 = 280,
    CmdZoom800 = 281,
    CmdZoom400 = 282,
    CmdZoom200 = 283,
    CmdZoom150 = 284,
    CmdZoom125 = 285,
    CmdZoom100 = 286,
    CmdZoom50 = 287,
    CmdZoom25 = 288,
    CmdZoom12_5 = 289,
    CmdZoom8_33 = 290,
    CmdZoomFitContent = 291,
    CmdZoomShrinkToFit = 292,
    CmdZoomCustom = 293,
    CmdZoomIn = 294,
    CmdZoomOut = 295,
    CmdZoomFitWidthAndContinuous = 296,
    CmdZoomFitPageAndSinglePage = 297,
    CmdContributeTranslation = 298,
    CmdOpenWithExplorer = 300,
    CmdOpenWithDirectoryOpus = 301,
    CmdOpenWithTotalCommander = 302,
    CmdOpenWithDoubleCommander = 303,
    CmdOpenWithAcrobat = 304,
    CmdOpenWithFoxit = 305,
    CmdOpenWithFoxitPhantom = 306,
    CmdOpenWithPdfXchange = 307,
    CmdOpenWithXpsViewer = 308,
    CmdOpenWithHtmlHelp = 309,
    CmdOpenWithPdfDjvuBookmarker = 310,
    CmdOpenSelectedDocument = 312,
    CmdPinSelectedDocument = 313,
    CmdForgetSelectedDocument = 314,
    CmdExpandAll = 315,
    CmdCollapseAll = 316,
    CmdSaveEmbeddedFile = 317,
    CmdOpenEmbeddedPDF = 318,
    CmdSaveAttachment = 319,
    CmdOpenAttachment = 320,
    CmdOptions = 321,
    CmdAdvancedSettings = 323,
    CmdChangeLanguage = 324,
    CmdCheckUpdate = 325,
    CmdInstallPrereleaseUpdate = 326,
    CmdTogglePdfPreviewLogging = 327,
    CmdHelpOpenManual = 328,
    CmdHelpOpenManualOnWebsite = 329,
    CmdHelpOpenKeyboardShortcuts = 330,
    CmdToggleKeyboardHelp = 331,
    CmdHelpVisitWebsite = 332,
    CmdHelpAbout = 333,
    CmdMoveFrameFocus = 334,
    CmdFavoriteAdd = 335,
    CmdFavoriteDel = 336,
    CmdFavoriteToggle = 337,
    CmdToggleLinks = 338,
    CmdToggleShowAnnotations = 339,
    CmdShowAnnotations = 340,
    CmdHideAnnotations = 341,
    CmdCreateAnnotText = 342,
    CmdCreateAnnotLink = 343,
    CmdCreateAnnotFreeText = 344,
    CmdCreateAnnotLine = 345,
    CmdCreateAnnotSquare = 346,
    CmdCreateAnnotCircle = 347,
    CmdCreateAnnotPolygon = 348,
    CmdCreateAnnotPolyLine = 349,
    CmdCreateAnnotHighlight = 350,
    CmdCreateAnnotUnderline = 351,
    CmdCreateAnnotSquiggly = 352,
    CmdCreateAnnotStrikeOut = 353,
    CmdCreateAnnotRedact = 354,
    CmdCreateAnnotStamp = 355,
    CmdCreateAnnotCaret = 356,
    CmdCreateAnnotInk = 357,
    CmdCreateAnnotPopup = 358,
    CmdCreateAnnotFileAttachment = 359,
    CmdInvertColors = 360,
    CmdTogglePageInfo = 361,
    CmdToggleZoom = 362,
    CmdNavigateBack = 363,
    CmdNavigateForward = 364,
    CmdToggleCursorPosition = 365,
    CmdOpenNextFileInFolder = 366,
    CmdOpenPrevFileInFolder = 367,
    CmdCommandPalette = 368,
    CmdShowLog = 369,
    CmdShowErrors = 370,
    CmdClearHistory = 371,
    CmdReopenLastClosedFile = 372,
    CmdNextTab = 373,
    CmdPrevTab = 374,
    CmdNextTabSmart = 375,
    CmdPrevTabSmart = 376,
    CmdMoveTabLeft = 377,
    CmdMoveTabRight = 378,
    CmdInvokeInverseSearch = 379,
    CmdExec = 380,
    CmdViewWithExternalViewer = 381,
    CmdSelectionHandler = 382,
    CmdSetTheme = 383,
    CmdToggleInverseSearch = 384,
    CmdDebugCorruptMemory = 385,
    CmdDebugCrashMe = 386,
    CmdDebugShowNotif = 389,
    CmdDebugStartStressTest = 390,
    CmdDebugTogglePredictiveRender = 391,
    CmdDebugToggleRtl = 392,
    CmdListPrinters = 393,
    CmdToggleWindowsPreviewer = 394,
    CmdToggleWindowsSearchFilter = 395,
    CmdScreenshot = 396,
    CmdCropImage = 397,
    CmdResizeImage = 398,
    CmdSaveImage = 399,
    CmdPasteClipboardImage = 400,
    CmdTabGroupSave = 401,
    CmdTabGroupRestore = 402,
    CmdChangeBackgroundColor = 403,
    CmdChangeEbookSettings = 404,
    CmdSetTabColor = 405,
    CmdPdfCompress = 406,
    CmdPdfDecompress = 407,
    CmdPdfDeletePages = 408,
    CmdPdfExtractPages = 409,
    CmdPdfEncrypt = 410,
    CmdPdfDecrypt = 411,
    CmdPdfBake = 412,
    CmdPdfShowInfo = 413,
    CmdDocumentExtractText = 414,
    CmdDocumentShowOutline = 415,
    CmdSetScreenshotHotkey = 416,
    CmdToggleReadAloud = 417,
    CmdPauseReadAloud = 418,
    CmdContinueReadAloud = 419,
    CmdStopReadAloud = 420,
    CmdReadAloudFromTopPage = 421,
    CmdReadAloudSelection = 422,
    CmdRemoveDeletedFilesFromHistory = 424,
    CmdNavigateTableOfContents = 425,
    CmdDebugToggleRenderInfo = 426,
    CmdConvertImageToPdf = 427,
    CmdExpandToCurrentPage = 428,
    CmdStartAutoScroll = 429,
    CmdAIChatWithClaudeCode = 430,
    CmdAIChatWithGrokBuild = 431,
    CmdAIChatWithOpenAICodex = 432,
    CmdTranslateSelectionWithGrokBuild = 433,
    CmdTranslateSelectionWithClaudeCode = 434,
    CmdTranslateSelectionWithOpenAICodex = 435,
    CmdFindToggleMatchWholeWord = 436,
    CmdGoToNextFavorite = 437,
    CmdGoToPrevFavorite = 438,
    CmdCreateAnnotImageFromClipboard = 439,
    CmdSetInverseSearch = 440,
    CmdNavigateFavorites = 441,
    CmdNavigateFilesInFolder = 442,
    CmdDebugToggleCacheInfo = 443,
    CmdToggleEngineeringDrawingEnhance = 444,
    CmdSetDocumentColorsFollowTheme = 445,
    CmdTogglePreservePdfImages = 446,
    CmdToggleLightDarkTheme = 447,
    CmdChangeTheme = 448,
    CmdTranslateSelection = 449,
    CmdFavoriteShowInTab = 450,
    CmdTocExpandToLevel1 = 451,
    CmdTocExpandToLevel2 = 452,
    CmdTocExpandToLevel3 = 453,
    CmdTocCollapseSameLevel = 454,
    CmdToggleFavoritesSort = 455,
    CmdZoomFitHeight = 456,
    CmdDeleteFileAndOpenNext = 457,
    CmdShowGeneratedHTML = 458,
    CmdDeleteCachedFiles = 459,
    CmdToggleKeyboardLinkFollowing = 460,
    CmdDebugToggleDpiOverride = 461,
    CmdToggleImages = 462,
    CmdSelectTextViaKeyboard = 463,
    CmdOpenFileWithOSFilePicker = 464,
    CmdToggleFilePicker = 465,
    CmdToggleBoolSetting = 466,
    CmdFixDefaultApp = 467,
    CmdAIChatWithAntiGravity = 468,
    CmdTranslateSelectionWithAntiGravity = 469,
    CmdConvertToPDF = 470,
    CmdDebugShowFitContentArea = 471,
    CmdExtendSelectionCharLeft = 472,
    CmdExtendSelectionCharRight = 473,
    CmdExtendSelectionWordLeft = 474,
    CmdExtendSelectionWordRight = 475,
    CmdToggleLaserPointer = 476,
    CmdZoomToSelection = 477,
    CmdToggleHoverPreview = 478,
    CmdToggleDisableLinks = 479,
    CmdSignDocument = 480,
    CmdInsertImage = 481,
    CmdToggleHighlightFormFields = 482,
    CmdTogglePageBoxes = 483,
    CmdConvertPdfToImages = 484,
    CmdToggleUniformPageWidth = 485,
    CmdToggleTransparencyGrid = 486,
    CmdTogglePageGrid = 487,
    CmdConfigurePageGrid = 488,
    CmdToggleEditPDF = 489,
    CmdApplyRedactions = 490,
    CmdUndo = 491,
    CmdRedo = 492,
    CmdCutAnnotation = 493,
    CmdCopyAnnotation = 494,
    CmdPasteAnnotation = 495,
    CmdSearchGoogleLens = 496,
    CmdNavigateThumbnail = 497,
    CmdShowAnnotationText = 498,
    CmdAnnotationHighlightBrush = 499,
    CmdFindAnnotation = 500,
    CmdOpenFileNoHistory = 501,
    CmdCopySelectionAsImage = 502,
    CmdSearchGoogleLensPage = 503,
    CmdSearchGoogleLensImage = 504,
    CmdSaveSelectionAsImage = 505,
    CmdToggleTrimEmptyMargins = 506,
    CmdCopyLocationToClipboard = 507,
    CmdToggleAutomaticallyScroll = 508,
    CmdAutomaticallyScrollFaster = 509,
    CmdAutomaticallyScrollSlower = 510,
    CmdToggleReadingBar = 511,
    CmdToggleReadingBarInvert = 512,
    CmdGoToHomePage = 513,
    CmdToggleFreePan = 514,
    CmdNone = 515,
    CmdFileHistory = 516,
    CmdFavorite = 517,
    CmdReadAloudFromCursorPosition = 518,
    CmdToggleGrayscale = 519,
    CmdPrintSelection = 520,
    CmdAutoGenerateTOC = 521,
    CmdOpenSettingsFile = 522,
    CmdOpenFileWithSumatraFilePicker = 523,
    CmdSelectCurrentPage = 524,
    CmdZoomFitVisible = 525,
    CmdSignWithImage = 526,
    CmdInsertTextSnippet = 527,
    CmdToggleThumbnails = 528,
    CmdMergePDF = 529,
    CmdToggleAutoRotateWidePages = 530,
    CmdNavigateTabs = 531,
    CmdNavigateHistory = 532,
    CmdQuickEditSettings = 533,
    CmdConfigureRestrictedUse = 534,
    CmdRunPDFScript = 535,
    CmdToggleCaption = 536,
    CmdAdjustBrightness = 537,
    CmdAdjustContrast = 538,
    CmdToggleSidebarAutoHide = 539,
    CmdDebugShowCrashMiniDumps = 540,
    CmdCopyTemporaryFileToNonTemporary = 541,
    CmdConvertEpubToPdf = 542,
    CmdConvertCajToPDF = 543,
    CmdFindHistory = 544,
    CmdSumatraPDFWeb = 545,
    CmdDebugSaveSettings = 546,
    CmdNewTab = 547,
    CmdShowSignatures = 548,
    CmdOpenFromURL = 549,
    CmdGoToPrevChapter = 550,
    CmdGoToNextChapter = 551,
    CmdToggleLayers = 552,
    CmdToggleFacingStepOne = 553,
    CmdCountWords = 554,
    CmdMinimizeWindow = 555,
    CmdShowSelectedText = 556,
    CmdToggleMirror = 557,
    CmdTrimPagesToSelection = 558,
    CmdShowWholePages = 559,
    CmdMeasure = 560,
    CmdReplaceImage = 561,
    CmdEditImageExternally = 562,
    CmdToggleReadColumns = 563,
    CmdToggleColumnsWholePage = 564,
    CmdDebugShowDownloadedFonts = 565,
    CmdTocExpandChapter = 566,
    CmdTocCollapseChapter = 567,
    CmdEditFavorites = 568,
    CmdCloseMissingTabs = 569,
    CmdViewAsHex = 570,
    CmdAIChatWithCustomAPI = 571,
    CmdSaveTrimmedPagesAs = 572,
    CmdCaretUp = 573,
    CmdCaretDown = 574,
    CmdCaretLeft = 575,
    CmdCaretRight = 576,
    CmdCaretWordLeft = 577,
    CmdCaretWordRight = 578,
    CmdCaretLineStart = 579,
    CmdCaretLineEnd = 580,
    CmdCaretPageUp = 581,
    CmdCaretPageDown = 582,
    CmdCaretDocStart = 583,
    CmdCaretDocEnd = 584,
    CmdEditAnnotationText = 585,
    CmdStripGroupNew = 586,
    CmdStripGroupAddTab = 587,
    CmdStripGroupRemoveTab = 588,
    CmdStripGroupToggle = 589,
    CmdStripGroupRename = 590,
    CmdStripGroupColor = 591,
    CmdStripGroupUngroup = 592,
    CmdStripGroupClose = 593,
    CmdToggleLineWeights = 594,
    CmdToggleTextSelecting = 595,
    CmdPdfWatermark = 596,
    CmdPdfAddPageNumbers = 597,
    CmdCloseWindow = 598,
    CmdUploadToServer = 599,
    CmdDeleteFromServer = 600,
    CmdExportMarkdown = 601,
    CmdImagesToPdf = 602,
    CmdExportAnnotations = 603,
    CmdLocateFile = 604,
    CmdBatchCropPages = 605,
    CmdCropCurrentPage = 606,
    CmdLockSelectionRatio = 607,
    CmdAddPdfBookmark = 608,
    CmdAddPdfBookmarkChild = 609,
    CmdRenamePdfBookmark = 610,
    CmdDeletePdfBookmark = 611,
    CmdSetPdfBookmarkPage = 612,
    CmdMovePdfBookmarkUp = 613,
    CmdMovePdfBookmarkDown = 614,
    CmdToggleCropPreview = 615,
    CmdAdjustPdfPages = 616,
    CmdSaveSearchablePdf = 617,
    CmdCopyTextFromScannedRegion = 618,
    CmdRecognizeTextOnPage = 619,
    CmdRecognizeTextRange = 620,
    CmdSearchScannedPages = 621,
    CmdCancelPageOcr = 622,
    CmdChooseOcrLanguage = 623,
    CmdRedoPageOcr = 624,
    CmdShowOcrResults = 625,
    CmdOcrLanguageSetup = 626,
    CmdChooseOcrEngine = 627,
    CmdToggleAutoOcr = 628,
    CmdToggleSidebar = 629,
    CmdReportBug = 630,
    CmdRequestFeature = 631,
    CmdInstallPortable = 632,
    CmdFileAssociations = 633,
    CmdShowScannedRegionText = 634,
    CmdInkEraser = 635,
    CmdInsertBlankPage = 636,
    CmdRotatePdfPageLeft = 637,
    CmdRotatePdfPageRight = 638,
    CmdInsertPdfPages = 639,
    CmdIndentPdfBookmark = 640,
    CmdOutdentPdfBookmark = 641,
    CmdCustomizeToolbar = 642,
    CmdInsertTextStamp = 643,
    CmdManageStamps = 644,
    CmdAddComment = 645,
    CmdToggleAIChat = 646,
    CmdTranslateSelectionTooltip = 647,
    CmdSetMouseMode = 648,
    CmdSetToolbarMode = 649,
    CmdOpenSelectedDocumentNewCopy = 650,
    CmdToggleNightLight = 651,
    CmdToggleTrimTopBottom = 652,
    CmdToggleTrimHeadersFooters = 653,
    CmdTrimHeadersFootersDialog = 654,
    CmdToggleEditContent = 655,
    CmdNavigateAnnotations = 656,
    CmdDefaultEsc = 657,
    CmdSetColumns = 658,
    CmdToggleAutomaticColumns = 661,
    CmdConfigureView = 662,
    CmdGoToNextAnnotation = 663,
    CmdGoToPrevAnnotation = 664,
    CmdPdfRemovePermissions = 665,
    CmdConfigureEnforcedSettings = 666,
    CmdDeleteSelectedPdfBookmarks = 667,
    CmdDeleteAllPdfBookmarks = 668,
    CmdPdfNup = 669,
    CmdPdfBooklet = 670,
    CmdPdfResizePages = 671,
    CmdPdfAddMargins = 672,
    CmdPdfReplacePages = 673,
    CmdExportWord = 674,
    CmdExportExcel = 675,
    CmdToggleReadMode = 676,
    CmdFindInFiles = 677,
    CmdToggleSplitView = 678,
    CmdToggleStackedSplit = 679,
    CmdSplitWithNextTab = 680,
    CmdSwitchSplitPane = 681,
    CmdCloseSplitView = 682,
    CmdComparePdfs = 683,
    CmdCompareWithFile = 684,
    CmdNextPdfChange = 685,
    CmdPrevPdfChange = 686,
    CmdRevisionOverlay = 687,
    CmdIncreaseOverlayOpacity = 688,
    CmdDecreaseOverlayOpacity = 689,
    CmdAlignOverlay = 690,
    CmdResetOverlay = 691,
    CmdSaveOverlay = 692,
    CmdCloseComparison = 693,
    CmdExportJson = 694,
    CmdPdfEditPageLabels = 695,
    CmdToggleVerticalTabs = 696,
    CmdFindReplace = 697,
    CmdFindRedact = 698,
    CmdPdfInterleave = 699,
    CmdSaveAnnotationPreset = 700,
    CmdUseAnnotationPreset = 701,
    CmdReviewAnnotations = 702,
    CmdAllTools = 703,
    CmdIncreaseLineWeight = 704,
    CmdDecreaseLineWeight = 705,
    CmdFindToggleWildcards = 706,
    CmdInkHighlighter = 707,
    CmdToggleInkHighlight = 708,
    CmdFindSidebar = 709,
    CmdPdfHeadersFooters = 710,
    CmdPdfPoster = 711,
    CmdStartSlideshow = 712,
    CmdTabOverview = 713,
    CmdRenameTab = 714,
    CmdToggleParagraphFocus = 715,
    CmdExportMarkdownArchive = 716,
    CmdReadModeOriginal = 717,
    CmdReadModeTranslated = 718,
    CmdReadModeBilingual = 719,
    CmdReadModeSentenceLines = 720,

    CmdLast = 720,
    CmdFirstCustom = CmdLast + 100,

    // aliases, at the end to not mess ordering
    CmdViewLayoutFirst = CmdSinglePageView,
    CmdViewLayoutLast = CmdToggleMangaMode,

    CmdZoomFirst = CmdZoomFitPage,
    CmdZoomLast = CmdZoomCustom,

    CmdCreateAnnotFirst = CmdCreateAnnotText,
    CmdCreateAnnotLast = CmdCreateAnnotFileAttachment,
    CmdTrimEmptyMargins = CmdToggleTrimEmptyMargins,
};
// clang-format on
// @gen-end cmd-enum

struct MainWindow;

struct CommandArg {
    enum class Type : u16 {
        None,
        Bool,
        Int,
        Float,
        String,
        Color,
    };

    // arguments are a linked list for simplicity
    struct CommandArg* next = nullptr;

    Type type = Type::None;

    // TODO: we have a fixed number of argument names
    // we could use SeqStrings and use u16 for arg name id
    Str name;

    // TODO: could be a union
    Str strVal;
    bool boolVal = false;
    int intVal = 0;
    float floatVal = 0.0;
    ParsedColor colorVal;
};

CommandArg* AllocCommandArg(Str name, Str strVal);
void FreeCommandArgs(CommandArg* first);

struct CustomCommand {
    // all commands are stored as linked list
    struct CustomCommand* next = nullptr;

    // the command id like CmdOpenFile
    int origId = 0;

    // for debugging, the full definition of the command
    // as given by the user
    Str definition;

    // optional name, if given this shows up in command palette
    Str name;
    // what name points to after SetCustomCommandName()
    Str nameOwned;

    // optional keyboard shortcut
    Str key;

    // a unique command id generated by us, starting with CmdFirstCustom
    // it identifies a command with their fixed set of arguments
    int id = 0;

    CommandArg* firstArg = nullptr;
};

CustomCommand* AllocCustomCommand(Str definition, Str name, Str key);
void FreeCustomCommand(CustomCommand* cmd);

extern CustomCommand* gFirstCustomCommand;
struct CommandInfo {
    int id;
    SeqStrings name; // One-entry sequence for case/whitespace-insensitive lookup.
    Str description;
};

extern const CommandInfo gCommands[];
extern const int gCommandsCount;
extern const CommandInfo gCommandAltDescs[];
extern const int gCommandAltDescsCount;

int GetCommandIdByName(Str);
Str GetCommandName(int commandId);
Str GetCommandDescription(int commandId);
TempStr LinkTooltipTemp(Str target);

CustomCommand* CreateCustomCommand(Str definition, int origCmdId, CommandArg* args, Str name = {}, Str key = {});
CustomCommand* CloneCustomCommand(CustomCommand* cmd, Str name = {}, Str key = {});
CustomCommand* FindCustomCommand(int cmdId);
void FreeCustomCommands();
void SetCustomCommandName(CustomCommand* cmd, Str name);
CommandArg* NewStringArg(Str name, Str val);
CommandArg* NewFloatArg(Str name, float val);
void InsertArg(CommandArg** firstPtr, CommandArg* arg);

CustomCommand* CreateCommandFromDefinition(Str definition);
CommandArg* GetCommandArg(CustomCommand*, Str argName);
int GetCommandIntArg(CustomCommand* cmd, Str name, int defValue);
bool GetCommandBoolArg(CustomCommand* cmd, Str name, bool defValue);
bool ToggleCmdState(MainWindow* win, CustomCommand* cmd, int cmdId, bool& on);
Str GetCommandStringArg(CustomCommand* cmd, Str name, Str defValue);
void GetCommandsWithOrigId(Vec<CustomCommand*>& commands, int origId);

#define kCmdArgColor StrL("color")
#define kCmdArgBgColor StrL("bgcolor")
#define kCmdArgOpacity StrL("opacity")
#define kCmdArgOpenEdit StrL("openedit")
#define kCmdArgTextSize StrL("textsize")
// TextSnippets: the text a CmdInsertTextSnippet inserts
#define kCmdArgText StrL("text")
#define kCmdArgBorderWidth StrL("borderwidth")
#define kCmdArgAlignment StrL("alignment")
#define kCmdArgInteriorColor StrL("interiorcolor")

#define kCmdArgCopyToClipboard StrL("copytoclipboard")
#define kCmdArgSetContent StrL("setcontent")
#define kCmdArgExe StrL("exe")
#define kCmdArgURL StrL("url")
// SelectionHandlers: how and what to send (see Customize-search-translation-services.md)
#define kCmdArgMethod StrL("method")
#define kCmdArgBody StrL("body")
#define kCmdArgContentType StrL("contenttype")
#define kCmdArgHeaders StrL("headers")
#define kCmdArgLevel StrL("level")
#define kCmdArgFilter StrL("filter")
#define kCmdArgN StrL("n")
#define kCmdArgMode StrL("mode")
// [CmdSignDocument certify]: open Sign Document set to certify (no changes allowed)
#define kCmdArgCertify StrL("certify")
#define kCmdArgTheme StrL("theme")
#define kCmdArgCommandLine StrL("cmdline")
#define kCmdArgToolbarText StrL("toolbartext")
#define kCmdArgToolbarSvgIcon StrL("toolbarsvgicon")
// text (or, when it starts with "<svg", an icon) for a button on the toolbar
// that pops up over a text selection
#define kCmdArgSelectToolbar StrL("selecttoolbar")
#define kCmdArgFocusEdit StrL("focusedit")
#define kCmdArgFocusList StrL("focuslist")
// optional bool to force a state on a toggle command instead of flipping it (#5067)
#define kCmdArgState StrL("state")
#define kCmdArgName StrL("name")
#define kCmdArgOcrLanguage StrL("language")
#define kCmdArgOcrPages StrL("pages")
#define kCmdArgExt StrL("ext")
// path of the file to open, e.g. [CmdFileHistory C:\dir\file.pdf]
#define kCmdArgFilePath StrL("filepath")

// page of the favorite to go to, as stored in settings (a page number or `bm:<bookmark>`)
#define kCmdArgPage StrL("page")

constexpr const char* kPalettePrefixCommands = ">";
constexpr const char* kPalettePrefixFileHistory = "#";
constexpr const char* kPalettePrefixTabs = "@";
constexpr const char* kPalettePrefixTabOverview = "@@";
constexpr const char* kPalettePrefixEverything = ":";
constexpr const char* kPalettePrefixTOC = "%";
constexpr const char* kPalettePrefixFavorites = "$";
constexpr const char* kPalettePrefixAnnotations = "*";
constexpr const char* kPalettePrefixBoolSettings = "=";
constexpr const char* kPalettePrefixThumbnails = "&";

enum class PaletteMode {
    Commands,
    Tabs,
    FileHistory,
    Everything,
    Toc,
    Favorites,
    Annotations,
    Settings,
    Thumbnails,
};

PaletteMode ParsePaletteMode(Str& query);
