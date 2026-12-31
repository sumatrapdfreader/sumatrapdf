/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Pixmap.h"
#include "base/File.h"
#include "base/FileWatcher.h"
#include "base/GuessFileType.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "gui/UIModels.h"

#include "Settings.h"
#include "DocController.h"
#include "DocProperties.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "AppSettings.h"
#include "ChmModel.h"
#include "MarkdownModel.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "SumatraConfig.h"
#include "MainWindow.h"
#include "Selection.h"
#include "ReadAloud.h"
#include "Translations.h"
#if !defined(SUMATRA_NG)
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "AnnotEditToolbar.h"
#endif
#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "HexViewCommon.h"
#include "PdfTools.h"
#if OS_WIN && !defined(SUMATRA_NG)
#include "SumatraCrashCommon.h"
#endif
#include "WindowTab.h"
#include "FileThumbnails.h"

TabFindState::~TabFindState() {
    str::Free(text);
    str::Free(pages);
    for (auto& match : matches) {
        str::Free(match.snippet);
        str::Free(match.wildcardHit);
    }
}

WindowTab::WindowTab(MainWindow* win) {
    static u64 nextLifetimeId = 0;
    lifetimeId = ++nextLifetimeId;
    this->win = win;
}

// our open-cache copy goes when its last tab does: a moved or duplicated tab
// shows the same copy (issue #6481)
static void DeleteOpenCacheCopyOf(WindowTab* self, Str path) {
    if (!IsOpenCachePath(path)) {
        return;
    }
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            if (tab != self && path::IsSame(tab->filePath, path)) {
                return;
            }
        }
    }
    DeleteOpenCacheCopy(path);
}

void WindowTab::SetFilePath(Str path) {
#if OS_WIN && !defined(SUMATRA_NG)
    crashOpenFile = TrackCrashOpenFile(crashOpenFile, path);
#endif
    type = Type::Document;
    isExtraHome = false;
    bool changed = filePath && !path::IsSame(filePath, path);
    if (changed) {
#if !defined(SUMATRA_NG)
        ClearPendingFolderLoad();
#endif
        DeleteOpenCacheCopyOf(this, filePath);
        str::FreePtr(&tabName);
        str::FreePtr(&documentTitle);
        temporaryFileNotified = false;
        delete savedFind;
        savedFind = nullptr;
        findHistory.Reset();
        str::FreePtr(&pendingFindText);
        pendingFileMatch = {};
        pendingSplitSource = 0;
        pendingCompareCommand = 0;
    }
    str::ReplaceWithCopy(&filePath, path);
    tooltipFileSize = kTabFileSizeUnknown;
}

void WindowTab::SetDisplayName(Str name) {
    str::ReplaceWithCopy(&displayName, name);
}

bool WindowTab::IsAboutTab() const {
    ReportIf(type == WindowTab::Type::None);
    return type == WindowTab::Type::About;
}

#if !defined(SUMATRA_NG)
// the SidebarView / SidebarBottomView settings
static const char* kSidebarViewNames[] = {"bookmarks", "thumbnails", "favorites", "signatures", "layers"};

static_assert(dimof(kSidebarViewNames) == kSidebarViewCount);

SidebarView SidebarViewFromStr(Str s, SidebarView def) {
    for (int i = 0; i < kSidebarViewCount; i++) {
        if (str::EqI(s, Str(kSidebarViewNames[i]))) {
            return (SidebarView)i;
        }
    }
    return def;
}

Str SidebarViewToStr(SidebarView v) {
    if (ReportIf((int)v < 0 || (int)v >= kSidebarViewCount)) {
        return {};
    }
    return Str(kSidebarViewNames[(int)v]);
}

#endif

// the first Home tab: compact and fixed in place. IsAboutTab() is any Home tab
bool WindowTab::IsPinnedHomeTab() const {
    return IsAboutTab() && !isExtraHome;
}

bool WindowTab::IsFavoritesTab() const {
    ReportIf(type == WindowTab::Type::None);
    return type == WindowTab::Type::Favorites;
}

bool WindowTab::IsHexTab() const {
    return type == WindowTab::Type::HexView;
}

// About, Favorites or hex view: no document controller
bool WindowTab::IsNonDocumentTab() const {
    return IsAboutTab() || IsFavoritesTab() || IsHexTab();
}

#if !defined(SUMATRA_NG)
void WindowTab::ClearPendingFolderLoad() {
    if (!pendingFolderLoad) {
        return;
    }
    pendingFolderLoad = nullptr;
    loadStartedAt = 0;
    loadCopyBytesCopied = -1;
    loadCopyBytesTotal = 0;
}

// frees a finished background load that was never attached
void WindowTab::DropPendingLoad() {
    if (!pendingLoadArgs) {
        return;
    }
    if (pendingFolderLoad == pendingLoadArgs) {
        ClearPendingFolderLoad();
    }
    // LoadArgs dtor releases any leftover engine; drop ctrl first so we do
    // not double-delete through both paths if both were set
    delete pendingLoadArgs->ctrl;
    pendingLoadArgs->ctrl = nullptr;
    SafeEngineRelease(&pendingLoadArgs->engine);
    delete pendingLoadArgs;
    pendingLoadArgs = nullptr;
}
#endif

WindowTab::~WindowTab() {
    FreePixmap(preview.image);
#if OS_WIN && !defined(SUMATRA_NG)
    TrackCrashOpenFile(crashOpenFile, {});
#endif
    logf("~WindowTab: 0x%p, dm: 0x%p\n", this, AsFixed());
#if OS_WIN
    delete signatures;
#endif
    // Nothing may point at a tab that is going away.
    ReadAloudForgetTab(this);
#if !defined(SUMATRA_NG)
    ReadingAutoScrollForgetTab(this);
    ReadingBarForgetTab(this);
#endif
    // DestroyWindow can re-enter code that reads these pointers.
    if (win) {
        if (win->ctrl == ctrl) {
            win->ctrl = nullptr;
        }
        if (win->currentTabTemp == this) {
            win->currentTabTemp = nullptr;
        }
    }
#if !defined(SUMATRA_NG)
    // Full browser teardown next (not mere hide). DestroyWindow pumps; with
    // win->ctrl already nulled (and isBeingClosed on window close), canvas
    // re-entry must not touch a freed DisplayModel.
    if (AsBrowser()) {
        AsBrowser()->DestroyParentWindow();
    }
    if (hwndPDFInfo) {
        DestroyWindow(hwndPDFInfo);
        hwndPDFInfo = nullptr;
    }
    if (hwndPDFOutline) {
        DestroyWindow(hwndPDFOutline);
        hwndPDFOutline = nullptr;
    }
    CloseAnnotationUiForTab(this);
#endif
    FileWatcherUnsubscribe(watcher);
    watcher = nullptr;
    delete selectionOnPage;
    delete ocrBatchReport;
    delete sidebarToc;
    HexViewFree(hex);
    hex = nullptr;
#if !defined(SUMATRA_NG)
    // technically we only need to clear ctrl == gMostRecentlyOpenedDoc
    // but gMostRecentlyOpenedDoc is only for dde commands
    // so doesn't need to be kept for long
    gMostRecentlyOpenedDoc = nullptr;
#endif
    // ThumbnailsType lastread: the thumbnail of the page it was left at
    RefreshThumbnailOnClose(ctrl, skipHistory);
    // waits for in-flight renders off the UI thread; deletes on the UI thread
    DeleteControllerAsync(ctrl);
    ctrl = nullptr;
#if !defined(SUMATRA_NG)
    DropPendingLoad();
#endif
    DeleteOpenCacheCopyOf(this, filePath);
    str::Free(filePath);
    filePath = {};
    str::Free(displayName);
    displayName = {};
    str::Free(tabName);
    str::Free(documentTitle);
    str::Free(frameTitle);
    frameTitle = {};
    str::Free(loadErrorReason);
    loadErrorReason = {};
    delete savedFind;
    str::Free(pendingFindText);
    pendingFindText = {};
    str::Free(readAloudText);
    readAloudText = {};
    if (readAloudHighlight) {
        ReadAloudHighlightFree(readAloudHighlight);
        delete readAloudHighlight;
        readAloudHighlight = nullptr;
    }
    // ng too: a running chat's process outlived its closed tab
    for (AIChatTabState& st : aiChat) {
        str::Free(st.sessionId);
        st.sessionId = {};
        st.CloseProcess(true);
    }
}

bool WindowTab::IsDocLoaded() const {
    return ctrl != nullptr;
}

DisplayModel* WindowTab::AsFixed() const {
    return ctrl ? ctrl->AsFixed() : nullptr;
}

ChmModel* WindowTab::AsChm() const {
    return ctrl ? ctrl->AsChm() : nullptr;
}

MarkdownModel* WindowTab::AsMarkdown() const {
    return ctrl ? ctrl->AsMarkdown() : nullptr;
}

bool WindowTab::IsReadMode() const {
    MarkdownModel* md = AsMarkdown();
    return md && md->readSource;
}

void WindowTab::ResumeReadTranslation() {
    auto* md = AsMarkdown();
    if (md && md->translationPaused) {
        QueueReadTranslation(lifetimeId);
    }
}

bool WindowTab::CanToggleReadMode() const {
    if (IsReadMode()) {
        return true;
    }
    EngineBase* engine = GetEngine();
    return !OS_WASM && engine && EngineMupdfIsPdf(engine) && HasPermission(Perm::CopySelection) &&
           (gDisableDocumentRestrictions || engine->allowsCopyingText);
}

BrowserDocController* WindowTab::AsBrowser() const {
    return ctrl ? ctrl->AsBrowser() : nullptr;
}

Kind WindowTab::GetEngineType() const {
    if (ctrl && ctrl->AsFixed()) {
        return ctrl->AsFixed()->GetEngine()->kind;
    }
    return nullptr;
}

// only if AsFixed()
EngineBase* WindowTab::GetEngine() const {
    if (ctrl && ctrl->AsFixed()) {
        return ctrl->AsFixed()->GetEngine();
    }
    return nullptr;
}

void WindowTab::UpdateDocumentTitle() {
    // GetPropertyTemp can return document-owned text. Normalize a copy.
    TempStr title = ctrl ? str::NormalizeWSTemp(ctrl->GetPropertyTemp(DocProp::Title)) : TempStr{};
    if (!str::Eq(documentTitle, title)) {
        str::ReplaceWithCopy(&documentTitle, title);
    }
}

TempStr WindowTab::BuildFrameTitleTemp() const {
    Str label = GetTabTitle();
    if (len(label) == 0) {
        return str::DupTemp(Str(kSumatraWindowTitle));
    }
    TempStr suffix = StrL("");
    if (len(tabName) == 0 && !gSettings->useDocumentTitle && documentTitle) {
        suffix = fmt("- [%s] ", documentTitle);
    }
    if (IsUIRtl()) {
        // Reverse the title so filenames aren't garbled.
        return fmt("%s %s- %s", Str(kSumatraWindowTitle), suffix, label);
    }
    return fmt("%s %s- %s", label, suffix, Str(kSumatraWindowTitle));
}

Str WindowTab::GetTabTitle() const {
    if (tabName) {
        return tabName;
    }
    if (gSettings->useDocumentTitle && documentTitle) {
        return documentTitle;
    }
    if (displayName) {
        return displayName;
    }
    if (len(filePath) == 0) {
        if (IsAboutTab()) {
            return Tr("Home");
        }
        if (IsFavoritesTab()) {
            // same label as Favorites menu / sidebar header
            return Tr("Favorites");
        }
        return StrL("");
    }
    if (IsHexTab()) {
        Str name = gSettings->fullPathInTitle ? filePath : path::GetBaseNameTemp(filePath);
        return fmt("%s (hex)", name);
    }
    TempStr embeddedFileName = ParseEmbeddedPdfName(filePath).fileName;
    if (embeddedFileName) {
        return embeddedFileName;
    }
    if (gSettings->fullPathInTitle) {
        return filePath;
    }
    return path::GetBaseNameTemp(filePath);
}

void WindowTab::MoveDocBy(int dx, int dy) const {
    if (!ctrl) {
        return;
    }
    DisplayModel* dm = ctrl->AsFixed();
    ReportIf(!dm);
    if (!dm) {
        return;
    }
#if !defined(SUMATRA_NG)
    ReportIf(win->linkOnLastButtonDown);
    if (win->linkOnLastButtonDown) {
        return;
    }
#endif
    if (0 != dx) {
        dm->ScrollXBy(dx);
    }
    if (0 != dy) {
        dm->ScrollYBy(dy, false);
    }

    if (win && !win->readAloudScrollFromCode) {
        ReadAloudOnUserViewChanged(win);
    }
}

// the zoom ToggleZoom() would switch to. Split out so the command palette can
// name it without repeating (and drifting from) the cycle
float WindowTab::NextToggleZoom() const {
    static const float levels[] = {kZoomFitPage,    kZoomFitWidth,   kZoomFitHeight,
                                   kZoomFitContent, kZoomFitVisible, kZoomShrinkToFit};
    float currZoom = ctrl ? ctrl->GetZoomVirtual() : kInvalidZoom;
    for (int i = 0; i < dimof(levels); i++) {
        if (currZoom == levels[i]) {
            return levels[(i + 1) % dimof(levels)];
        }
    }
    return levels[0];
}

void WindowTab::ToggleZoom() const {
    if (!IsDocLoaded()) {
        return;
    }
    ctrl->SetZoomVirtual(NextToggleZoom(), nullptr);
}
#if !defined(SUMATRA_NG)

bool SaveDataToFile(HWND hwndParent, Str fileName, Str data) {
    if (!CanAccessDisk()) {
        return false;
    }

    OPENFILENAME ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwndParent;

    WCHAR dstFileName[MAX_PATH] = {};
    if (fileName) {
        str::BufSet(dstFileName, dimof(dstFileName), fileName);
    }
    ofn.lpstrFile = dstFileName;
    ofn.nMaxFile = dimof(dstFileName);

    // Prepare the file filters (use \1 instead of \0 so that the
    // double-zero terminated string isn't cut by the string handling
    // methods too early on)
    TempStr fileFilterA = fmt("%s\1*.*\1", Tr("All files"));
    TempWStr fileFilter = ToWStrTemp(fileFilterA);
    wstr::TransCharsInPlace(fileFilter, WStrL(L"\1"), WStrL(L"\0"));
    ofn.lpstrFilter = fileFilter.s;

    ofn.nFilterIndex = 1;

    if (!ShowSaveFileDialog(&ofn)) {
        return false;
    }
    return file::WriteFile(ToUtf8Temp(dstFileName), data);
}
#endif

// the loading tab's message: "Loading foo.pdf ... 3s" or, while a network-drive
// comic is copied to the local cache, "Copying foo.cbz: 1 MB / 40 MB 3s"
TempStr LoadingMessageTemp(WindowTab* tab, Str filePath) {
    TempStr basename = path::GetBaseNameTemp(filePath ? filePath : tab->filePath);
    TempStr msg;
    if (tab->loadCopyBytesCopied >= 0) {
        TempStr copied = str::FormatSizeShortTemp(tab->loadCopyBytesCopied, nullptr);
        if (tab->loadCopyBytesTotal > 0) {
            TempStr total = str::FormatSizeShortTemp(tab->loadCopyBytesTotal, nullptr);
            msg = fmt(Tr("Copying %s: %s / %s").s, basename, copied, total);
        } else {
            msg = fmt(Tr("Copying %s: %s").s, basename, copied);
        }
    } else {
        msg = fmt(Tr("Loading %s ...").s, basename);
    }
    if (tab->loadStartedAt == 0) {
        return msg;
    }
    u64 elapsedSecs = (GetTickCount64() - tab->loadStartedAt) / 1000;
    if (elapsedSecs == 0) {
        return msg;
    }
    u64 hours = elapsedSecs / 3600;
    u64 minutes = (elapsedSecs % 3600) / 60;
    u64 seconds = elapsedSecs % 60;
    if (hours > 0) {
        return fmt("%s %dh %dm %ds", msg, hours, minutes, seconds);
    }
    if (minutes > 0) {
        return fmt("%s %dm %ds", msg, minutes, seconds);
    }
    return fmt("%s %ds", msg, seconds);
}
