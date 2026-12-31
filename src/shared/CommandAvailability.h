/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct WindowTab;
struct Annotation;

enum class CommandVisibility {
    Show,
    Disable,
    Hide,
};

enum class CommandSurface {
    Menu,
    Palette,
    Toolbar,
};

struct AppCommandCtx {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;

    bool isDocLoaded = false;
    bool isHexTab = false;
    Str filePath;
    Kind engineKind = nullptr;
    int pageCount = 0;
    bool isPdf = false;
    bool isPdfEncrypted = false;
    bool isPdfRestricted = false;
    bool isChm = false;
    bool isMarkdown = false;
    bool isCbx = false;
    bool isImageCollection = false;
    bool canExportOffice = false;
    bool canToggleReadMode = false;
    bool isReadMode = false;
    bool hasRecognizedImageText = false;
    bool isEpub = false;
    bool isOfd = false;
    // reflowable document (epub, mobi, fb2, ...): the ebook settings apply
    bool isReflowable = false;
    bool isFixedPage = false;
    bool isSinglePage = false;
    bool hasToc = false;
    bool hasSidebarToc = false;

    Point cursorPos;
    bool isPageContextMenu = false;
    bool hasSelection = false;
    // selection is text (as opposed to rectangular block selection)
    bool hasTextSelection = false;
    // rectangle drawn with Ctrl+drag, which Highlight can fill
    bool hasDrawnRectSelection = false;
    bool isCursorOnPage = false;
    Annotation* annotationUnderCursor = nullptr;
    Annotation* selectedAnnotation = nullptr;
    bool cursorOnLinkTarget = false;
    bool cursorOnComment = false;
    bool cursorOnImage = false;

    bool supportsAnnots = false;
    bool hideAnnotations = false;
    bool hasUnsavedAnnotations = false;
    // Trim Pages to Selection or Trim Empty Margins is on
    bool hasTrimmedPages = false;
    bool hasManualCrop = false;
    // any redaction mark in the loaded pages, including marks that came with
    // the file
    bool hasRedactMarks = false;
    // redaction marks made in this session (see EngineHasUserRedactMarks)
    bool hasUserRedactMarks = false;
    bool canUndo = false;
    bool canRedo = false;
    // A clipboard query can involve a round trip to another process.
    bool (*clipboardHasImage)(MainWindow*) = nullptr;
    bool clipboardReadAsync = false;
    // checked and found signatures; only the Windows app checks
    bool hasSignatures = false;
    bool hasLayers = false;

    int nTabs = 0;
    bool hasDocTabs = false;
    bool hasOpenDocuments = false;
    bool engineHasErrors = false;
    bool canCloseOtherTabs = false;
    bool canCloseTabsToRight = false;
    bool canCloseTabsToLeft = false;
    // ctx.tab can be in a strip group / is in one / groups it could join
    bool tabCanGroup = false;
    bool tabInGroup = false;
    int nOtherStripGroups = 0;

    // the document's own permission (orig's MenuUpdatePrintItem)
    bool allowsPrinting = true;
    bool allowToggleMenuBar = true;
    bool isSpeaking = false;
    bool canContinueReadAloud = false;
    bool ttsAvailable = false;
    bool canRecognizePages = false;
    bool ocrSearchEnabled = false;
    bool pageOcrRunning = false;
    bool hasOcrReport = false;
    bool hasScannedRegionText = false;
    bool aiChatAvailable = false;
    bool aiChatSupported = false;
    bool grokInstalled = false;
    bool claudeInstalled = false;
    bool codexInstalled = false;
    bool antiGravityInstalled = false;
    bool autoScrollOn = false;
    bool readingBarOn = false;
    bool shellIntegrationInstalled = false;
    bool debugDpiOverrideAvailable = false;
};

using BuildMenuCtx = AppCommandCtx;

AppCommandCtx NewAppCommandCtx(MainWindow* win, Point cursorPos = {});

bool CommandChangesEnforcedSetting(int cmdId);
CommandVisibility GetCommandVisibility(int cmdId, const AppCommandCtx& ctx, CommandSurface surface);

bool CmdWorksWithoutDocument(int cmdId);

void GetCommandIdState(AppCommandCtx* ctx, int cmdId, bool* removeOut, bool* disableOut);

BuildMenuCtx* NewBuildMenuCtx(WindowTab* tab, Point pt);
void DeleteBuildMenuCtx(BuildMenuCtx* ctx);

inline bool CommandShouldRemove(CommandVisibility v) {
    return v == CommandVisibility::Hide;
}

inline bool CommandShouldDisable(CommandVisibility v) {
    return v == CommandVisibility::Disable;
}

inline bool CommandShouldShow(CommandVisibility v) {
    return v != CommandVisibility::Hide;
}

// used by Menu.cpp for live menu updates (not visibility policy)
extern uintptr_t disableIfNoSelection[];
